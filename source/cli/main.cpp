#include <guiprobe/client.h>
#include <guiprobe/transport/registry.h>
#include <guiprobe_version.h>

#include <charconv>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace
{
using guiprobe::client;

struct command_error : std::runtime_error
{
    using std::runtime_error::runtime_error;
};

int usage()
{
    std::cerr
        << "usage:\n"
        << "  guiprobe list [--json]\n"
        << "  guiprobe --session <id> hello [--json]\n"
        << "  guiprobe --session <id> resize <width> <height> [--json]\n"
        << "  guiprobe --session <id> click <x> <y> [--json]\n"
        << "  guiprobe --session <id> capture [--after-command <id>] [--until-size <width> <height>]\n"
        << "                           [--until-layout-ready] [--timeout <ms>] [--json]\n"
        << "  guiprobe --session <id> shutdown [--json]\n"
        << "  guiprobe --version\n";
    return 2;
}

bool parse_integer(const std::string& text, long long& value)
{
    if (text.empty())
        return false;
    const char* first = text.data();
    const char* last = first + text.size();
    const auto [end, error] = std::from_chars(first, last, value);
    return error == std::errc{} && end == last;
}

bool response_ok(const json::value& response)
{
    return response.is_object() && response.contains("ok") && response.at("ok").is_boolean() && response.at("ok").as_boolean();
}

std::string error_code(const json::value& response)
{
    if (response.is_object() && response.contains("error") && response.at("error").is_object()
        && response.at("error").contains("code") && response.at("error").at("code").is_string())
        return response.at("error").at("code").as_string();
    return "unknown_error";
}

std::string error_message(const json::value& response)
{
    if (response.is_object() && response.contains("error") && response.at("error").is_object()
        && response.at("error").contains("message") && response.at("error").at("message").is_string())
        return response.at("error").at("message").as_string();
    return "the server returned an error";
}

int report(const json::value& response, bool json_output, const std::string& human_text = {})
{
    if (json_output)
    {
        std::cout << response.to_string() << '\n';
        return response_ok(response) ? 0 : 1;
    }
    if (!response_ok(response))
    {
        std::cerr << "error: " << error_code(response) << ": " << error_message(response) << '\n';
        return 1;
    }
    if (!human_text.empty())
        std::cout << human_text << '\n';
    return 0;
}

std::filesystem::path artifact_root()
{
    wchar_t buffer[32768]{};
    const DWORD length = GetEnvironmentVariableW(L"GUIPROBE_ARTIFACT_ROOT", buffer, static_cast<DWORD>(std::size(buffer)));
    if (length > 0 && length < std::size(buffer))
        return std::filesystem::path(std::wstring(buffer, length));
    return std::filesystem::path(L"artifacts");
}

bool safe_component(const std::string& text)
{
    if (text.empty())
        return false;
    for (const char ch : text)
    {
        const bool allowed = (ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z') || (ch >= '0' && ch <= '9')
                             || ch == '_' || ch == '-';
        if (!allowed)
            return false;
    }
    return true;
}

int save_capture(client::reply& result, const std::string& session_id, bool json_output)
{
    auto& response = result.json;
    if (!response_ok(response))
        return report(response, json_output);
    if (!response.contains("snapshot_id") || !response.at("snapshot_id").is_string())
        throw std::runtime_error("the capture response has no snapshot_id");
    const std::string snapshot_id = response.at("snapshot_id").as_string();
    if (!safe_component(session_id) || !safe_component(snapshot_id))
        throw std::runtime_error("the capture response has an unsafe snapshot id");

    const auto root = artifact_root();
    std::error_code error;
    std::filesystem::create_directories(root, error);
    if (error)
        throw std::runtime_error("cannot create the artifact root: " + error.message());

    const std::filesystem::path relative = std::filesystem::path(session_id) / snapshot_id;
    const std::filesystem::path directory = root / relative;
    if (std::filesystem::exists(directory, error))
        throw std::runtime_error("the artifact directory already exists: " + relative.generic_string());
    std::filesystem::create_directories(directory, error);
    if (error)
        throw std::runtime_error("cannot create the artifact directory: " + error.message());

    const std::filesystem::path frame_path = directory / "frame.png";
    {
        std::ofstream stream(frame_path, std::ios::binary | std::ios::trunc);
        if (!stream)
            throw std::runtime_error("cannot create the frame file");
        stream.write(reinterpret_cast<const char*>(result.binary.data()), static_cast<std::streamsize>(result.binary.size()));
        if (!stream)
            throw std::runtime_error("cannot write the frame file");
    }

    const std::string image_relative = (relative / "frame.png").generic_string();
    const std::string metadata_relative = (relative / "snapshot.json").generic_string();
    response["image"]["path"] = image_relative;
    response["metadata"] = json::object{};
    response["metadata"]["path"] = metadata_relative;

    const std::filesystem::path metadata_path = directory / "snapshot.json";
    {
        std::ofstream stream(metadata_path, std::ios::binary | std::ios::trunc);
        if (!stream)
            throw std::runtime_error("cannot create the metadata file");
        stream << response.format(2);
        if (!stream)
            throw std::runtime_error("cannot write the metadata file");
    }

    if (json_output)
    {
        std::cout << response.to_string() << '\n';
        return 0;
    }
    std::cout << "frame: " << (root / relative / "frame.png").string() << '\n'
              << "snapshot: " << (root / relative / "snapshot.json").string() << '\n'
              << "frame_id: " << response.at("frame_id").as_long_long() << '\n'
              << "last_applied_command_id: " << response.at("last_applied_command_id").as_long_long() << '\n'
              << "state: " << response.at("state").to_string() << '\n';
    return 0;
}

json::value instance_list()
{
    json::array items;
    for (const auto& item : guiprobe::registry::list_instances())
    {
        json::value entry;
        entry["session_id"] = item.session_id;
        entry["application"] = item.application;
        entry["pid"] = static_cast<unsigned long long>(item.pid);
        entry["started_at"] = item.started_at;
        items.push_back(std::move(entry));
    }
    json::value result;
    result["ok"] = true;
    result["instances"] = std::move(items);
    return result;
}

int run_list(bool json_output)
{
    const auto instances = guiprobe::registry::list_instances();
    if (json_output)
    {
        std::cout << instance_list().to_string() << '\n';
        return 0;
    }
    if (instances.empty())
    {
        std::cout << "no running instances\n";
        return 0;
    }
    std::cout << "SESSION_ID\tAPPLICATION\tPID\n";
    for (const auto& item : instances)
        std::cout << item.session_id << '\t' << item.application << '\t' << item.pid << '\n';
    return 0;
}
}

int main(int argc, char** argv)
{
    SetConsoleOutputCP(CP_UTF8);
    bool json_output = false;
    std::string session_id;
    std::vector<std::string> rest;
    for (int i = 1; i < argc; ++i)
    {
        const std::string_view argument = argv[i];
        if (argument == "--json")
        {
            json_output = true;
        }
        else if (argument == "--session")
        {
            if (i + 1 >= argc)
                return usage();
            session_id = argv[++i];
        }
        else
        {
            rest.emplace_back(argument);
        }
    }
    if (rest.empty())
        return usage();
    const std::string& command = rest[0];

    try
    {
        if (command == "--version" || command == "version")
        {
            std::cout << "guiprobe " << GUIPROBE_VERSION << '\n';
            return 0;
        }
        if (command == "list")
        {
            if (rest.size() != 1)
                return usage();
            return run_list(json_output);
        }
        if (session_id.empty())
        {
            std::cerr << "error: --session <id> is required\n";
            return usage();
        }

        client gui;
        gui.connect(session_id);
        if (command == "hello")
        {
            if (rest.size() != 1)
                return usage();
            return report(gui.hello(), json_output);
        }
        if (command == "resize")
        {
            long long width = 0;
            long long height = 0;
            if (rest.size() != 3 || !parse_integer(rest[1], width) || !parse_integer(rest[2], height))
                return usage();
            const auto response = gui.resize(static_cast<int>(width), static_cast<int>(height));
            std::string human;
            if (response_ok(response))
                human = "resized to " + std::to_string(response.at("client_size").at(0).as_long_long()) + "x"
                        + std::to_string(response.at("client_size").at(1).as_long_long());
            return report(response, json_output, human);
        }
        if (command == "click")
        {
            long long x = 0;
            long long y = 0;
            if (rest.size() != 3 || !parse_integer(rest[1], x) || !parse_integer(rest[2], y))
                return usage();
            const auto response = gui.click(static_cast<int>(x), static_cast<int>(y));
            return report(response, json_output);
        }
        if (command == "shutdown")
        {
            if (rest.size() != 1)
                return usage();
            const auto response = gui.shutdown();
            return report(response, json_output);
        }
        if (command == "capture")
        {
            json::value fields = json::value(json::object{});
            bool has_after = false;
            bool has_size = false;
            for (std::size_t i = 1; i < rest.size(); ++i)
            {
                if (rest[i] == "--after-command")
                {
                    long long value = 0;
                    if (has_after || i + 1 >= rest.size() || !parse_integer(rest[++i], value) || value < 0)
                    {
                        std::cerr << "error: --after-command needs a non-negative integer\n";
                        return usage();
                    }
                    fields["after_command"] = value;
                    has_after = true;
                }
                else if (rest[i] == "--until-size")
                {
                    long long width = 0;
                    long long height = 0;
                    if (has_size || i + 2 >= rest.size() || !parse_integer(rest[i + 1], width) || !parse_integer(rest[i + 2], height)
                        || width < 1 || height < 1)
                    {
                        std::cerr << "error: --until-size needs two positive integers\n";
                        return usage();
                    }
                    i += 2;
                    has_size = true;
                    json::value size;
                    size = json::array{width, height};
                    if (!fields.contains("until"))
                        fields["until"] = json::object{};
                    fields["until"]["client_size"] = std::move(size);
                }
                else if (rest[i] == "--until-layout-ready")
                {
                    if (!fields.contains("until"))
                        fields["until"] = json::object{};
                    fields["until"]["layout_ready"] = true;
                }
                else if (rest[i] == "--timeout")
                {
                    long long value = 0;
                    if (i + 1 >= rest.size() || !parse_integer(rest[++i], value) || value < 1 || value > 30000)
                    {
                        std::cerr << "error: --timeout needs an integer between 1 and 30000\n";
                        return usage();
                    }
                    fields["timeout_ms"] = value;
                }
                else
                {
                    std::cerr << "error: unknown capture option: " << rest[i] << '\n';
                    return usage();
                }
            }
            auto result = gui.capture(fields);
            return save_capture(result, session_id, json_output);
        }
        return usage();
    }
    catch (const std::exception& error)
    {
        if (json_output)
        {
            json::value response;
            response["ok"] = false;
            json::value description;
            description["code"] = "io_error";
            description["message"] = error.what();
            response["error"] = std::move(description);
            std::cout << response.to_string() << '\n';
        }
        else
        {
            std::cerr << "error: " << error.what() << '\n';
        }
        return 1;
    }
}
