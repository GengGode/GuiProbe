#pragma once

#include <meojson/json.hpp>

#include <algorithm>
#include <chrono>
#include <ctime>
#include <fstream>
#include <mutex>
#include <random>
#include <stdexcept>
#include <system_error>

namespace guiprobe::registry
{
namespace detail
{
inline std::string utc_now()
{
    const auto now = std::chrono::system_clock::now();
    const std::time_t seconds = std::chrono::system_clock::to_time_t(now);
    std::tm tm{};
    gmtime_s(&tm, &seconds);
    char buffer[24]{};
    std::strftime(buffer, sizeof(buffer), "%Y-%m-%dT%H:%M:%SZ", &tm);
    return buffer;
}

inline std::uint64_t process_start_time(std::uint32_t pid)
{
    handle process(OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid));
    if (!process)
        return 0;
    FILETIME creation{}, exit{}, kernel{}, user{};
    if (!GetProcessTimes(process.get(), &creation, &exit, &kernel, &user))
        return 0;
    ULARGE_INTEGER value{};
    value.LowPart = creation.dwLowDateTime;
    value.HighPart = creation.dwHighDateTime;
    return value.QuadPart;
}

inline bool process_alive(const instance& info)
{
    handle process(OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, info.pid));
    if (!process)
        return false;
    DWORD exit_code = 0;
    if (!GetExitCodeProcess(process.get(), &exit_code) || exit_code != STILL_ACTIVE)
        return false;
    if (info.process_start != 0 && process_start_time(info.pid) != info.process_start)
        return false;
    return true;
}

inline bool read_instance(const std::filesystem::path& file, instance& out)
{
    std::ifstream stream(file, std::ios::binary);
    if (!stream)
        return false;
    std::string content((std::istreambuf_iterator<char>(stream)), std::istreambuf_iterator<char>());
    const auto parsed = json::parse(content);
    if (!parsed || !parsed->is_object())
        return false;
    try
    {
        const auto& object = parsed->as_object();
        if (!object.contains("session_id") || !object.contains("application") || !object.contains("pid"))
            return false;
        out.session_id = object.at("session_id").as_string();
        out.application = object.at("application").as_string();
        const auto pid = object.at("pid").as_unsigned_long_long();
        if (pid == 0 || pid > 0xffffffffULL)
            return false;
        out.pid = static_cast<std::uint32_t>(pid);
        out.process_start = object.contains("process_start") ? object.at("process_start").as_unsigned_long_long() : 0;
        out.started_at = object.contains("started_at") ? object.at("started_at").as_string() : std::string{};
    }
    catch (const std::exception&)
    {
        return false;
    }
    return !out.session_id.empty() && !out.application.empty();
}
}

inline std::wstring pipe_name(const std::string& session_id)
{
    std::wstring name = L"\\\\.\\pipe\\guiprobe-";
    name.append(session_id.begin(), session_id.end());
    return name;
}

inline std::filesystem::path instance_directory()
{
    wchar_t buffer[MAX_PATH]{};
    const DWORD override_length = GetEnvironmentVariableW(L"GUIPROBE_REGISTRY_DIR", buffer, MAX_PATH);
    if (override_length > 0 && override_length < MAX_PATH)
        return std::filesystem::path(buffer);

    const DWORD local_length = GetEnvironmentVariableW(L"LOCALAPPDATA", buffer, MAX_PATH);
    if (local_length == 0 || local_length >= MAX_PATH)
    {
        const DWORD length = GetTempPathW(MAX_PATH, buffer);
        if (length == 0 || length >= MAX_PATH)
            throw std::runtime_error("cannot locate a directory for GuiProbe instances");
    }
    return std::filesystem::path(buffer) / L"GuiProbe" / L"sessions";
}

inline std::string new_session_id()
{
    std::random_device random;
    const auto now = static_cast<std::uint64_t>(std::chrono::steady_clock::now().time_since_epoch().count());
    const auto mix = now ^ (static_cast<std::uint64_t>(GetCurrentProcessId()) << 32) ^
                     (static_cast<std::uint64_t>(random()) << 16) ^ random();
    static constexpr char digits[] = "0123456789abcdef";
    std::string result = "s_";
    std::uint64_t state = mix;
    for (int i = 0; i < 16; ++i)
    {
        state = state * 6364136223846793005ULL + 1442695040888963407ULL;
        result.push_back(digits[(state >> 60) & 0xfu]);
    }
    return result;
}

inline std::vector<instance> list_instances()
{
    std::vector<instance> result;
    std::error_code error;
    const auto directory = instance_directory();
    if (!std::filesystem::exists(directory, error))
        return result;
    for (const auto& entry : std::filesystem::directory_iterator(directory, error))
    {
        if (error)
            break;
        if (!entry.is_regular_file(error) || entry.path().extension() != L".json")
            continue;
        instance info;
        if (!detail::read_instance(entry.path(), info))
        {
            std::error_code ignored;
            std::filesystem::remove(entry.path(), ignored);
            continue;
        }
        if (!detail::process_alive(info))
        {
            std::error_code ignored;
            std::filesystem::remove(entry.path(), ignored);
            continue;
        }
        result.push_back(std::move(info));
    }
    std::sort(result.begin(), result.end(), [](const instance& left, const instance& right)
    {
        if (left.pid != right.pid)
            return left.pid < right.pid;
        return left.session_id < right.session_id;
    });
    return result;
}

inline registration::registration(std::string application)
    : info_{}
{
    if (application.empty())
        throw std::invalid_argument("application name must not be empty");
    const auto directory = instance_directory();
    std::error_code error;
    std::filesystem::create_directories(directory, error);
    if (error)
        throw std::runtime_error("cannot create the instance directory: " + error.message());

    info_.session_id = new_session_id();
    info_.application = std::move(application);
    info_.pid = GetCurrentProcessId();
    info_.process_start = detail::process_start_time(info_.pid);
    info_.started_at = detail::utc_now();

    json::value value;
    value["session_id"] = info_.session_id;
    value["application"] = info_.application;
    value["pid"] = static_cast<unsigned long long>(info_.pid);
    value["process_start"] = static_cast<unsigned long long>(info_.process_start);
    value["started_at"] = info_.started_at;

    file_ = directory / (info_.session_id + ".json");
    const auto temporary = directory / (info_.session_id + ".tmp");
    {
        std::ofstream stream(temporary, std::ios::binary | std::ios::trunc);
        if (!stream)
            throw std::runtime_error("cannot write the instance file");
        stream << value.to_string();
        if (!stream)
            throw std::runtime_error("cannot write the instance file");
    }
    if (!MoveFileExW(temporary.c_str(), file_.c_str(), MOVEFILE_REPLACE_EXISTING))
    {
        std::error_code ignored;
        std::filesystem::remove(temporary, ignored);
        throw std::system_error(static_cast<int>(GetLastError()), std::system_category(), "MoveFileExW");
    }
    active_ = true;
}

inline registration::~registration()
{
    if (!active_)
        return;
    std::error_code error;
    std::filesystem::remove(file_, error);
}
}
