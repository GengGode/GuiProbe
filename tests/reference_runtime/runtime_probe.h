#pragma once

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <latch>
#include <memory>
#include <mutex>
#include <spdlog/spdlog.h>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#ifndef PROBE_ENABLED
    #define PROBE_ENABLED 1
#endif

#if PROBE_ENABLED

    #include <glad/glad.h>
    #include <meojson/json.hpp>
    #include <png.h>

    #include <array>
    #include <charconv>
    #include <cstddef>
    #include <ctime>
    #include <exception>
    #include <filesystem>
    #include <fstream>
    #include <initializer_list>
    #include <limits>
    #include <random>
    #include <span>
    #include <system_error>
    #include <thread>

    #ifdef _WIN32
        #ifndef NOMINMAX
            #define NOMINMAX
        #endif
        #include <windows.h>
    #else
        #include <sys/socket.h>
        #include <sys/stat.h>
        #include <sys/types.h>
        #include <sys/un.h>

        #include <cerrno>
        #include <cstdlib>
        #include <cstring>
        #include <fcntl.h>
        #include <poll.h>
        #include <unistd.h>
    #endif

namespace rvprobe
{
    using clock = std::chrono::steady_clock;
    using deadline = clock::time_point;

    struct capture_result
    {
        std::vector<std::uint8_t> pixels;
        std::string state_text;
        std::string error;
        std::uint64_t frame = 0;
        int width = 0;
        int height = 0;
        bool visible = false;
        bool updated = false;
        bool ok = false;
    };

    struct probe_state
    {
        std::uint64_t frame = 0;
        int width = 0;
        int height = 0;
        float scale = 1.0f;
        bool mouse = false;
        bool running = false;
        std::string mode;
    };

    struct resize_result
    {
        int width = 0;
        int height = 0;
        bool ok = true;
        std::string error;
    };

    struct click_result
    {
        bool ok = true;
        bool reported = false;
        std::string target;
        std::string error;
    };
} // namespace rvprobe

namespace rvprobe
{
    inline constexpr std::size_t header_size = 24;
    inline constexpr std::uint16_t protocol_version = 1;
    inline constexpr std::uint64_t json_limit = 64 * 1024;
    inline constexpr std::uint64_t binary_limit = 128ULL * 1024 * 1024;

    enum class message_kind : std::uint16_t
    {
        request = 1,
        response = 2,
        binary = 4
    };

    inline std::uint32_t process_id()
    {
    #ifdef _WIN32
        return static_cast<std::uint32_t>(GetCurrentProcessId());
    #else
        return static_cast<std::uint32_t>(::getpid());
    #endif
    }

    inline const char* transport_name()
    {
    #ifdef _WIN32
        return "named_pipe";
    #else
        return "unix_socket";
    #endif
    }

    inline void set_error(json::value& response, const std::string& code, const std::string& message, json::value details = nullptr)
    {
        response["ok"] = false;
        json::value error;
        error["code"] = code;
        error["message"] = message;
        if (!details.is_null())
            error["details"] = std::move(details);
        response["error"] = std::move(error);
    }

    struct timeout_error : std::runtime_error
    {
        using std::runtime_error::runtime_error;
    };

    struct closed_error : std::runtime_error
    {
        using std::runtime_error::runtime_error;
    };

    inline bool check_fields(const json::object& body, std::initializer_list<const char*> allowed, std::string& unknown)
    {
        for (const auto& entry : body)
        {
            bool known = false;
            for (const char* name : allowed)
            {
                if (entry.first == name)
                {
                    known = true;
                    break;
                }
            }
            if (!known)
            {
                unknown = entry.first;
                return false;
            }
        }
        return true;
    }

    inline bool read_integer(const json::value& value, long long& out)
    {
        if (!value.is_number())
            return false;
        const std::string text = value.to_string();
        const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), out);
        return error == std::errc{} && end == text.data() + text.size();
    }

    inline std::array<std::uint8_t, header_size> encode_header(message_kind kind, std::uint64_t id, std::uint64_t size)
    {
        if (kind != message_kind::request && kind != message_kind::response && kind != message_kind::binary)
            throw std::runtime_error("unknown message type");
        if (id == 0)
            throw std::runtime_error("message id must not be zero");
        const auto limit = kind == message_kind::binary ? binary_limit : json_limit;
        if (size == 0 || size > limit)
            throw std::runtime_error("message size is out of range");
        const auto type = static_cast<std::uint16_t>(kind);
        std::array<std::uint8_t, header_size> out{ 'G', 'P', 'R', 'B' };
        out[4] = static_cast<std::uint8_t>(protocol_version & 0xff);
        out[5] = static_cast<std::uint8_t>(protocol_version >> 8);
        out[6] = static_cast<std::uint8_t>(type & 0xff);
        out[7] = static_cast<std::uint8_t>(type >> 8);
        for (int i = 0; i < 8; ++i)
        {
            out[8 + i] = static_cast<std::uint8_t>(id >> (i * 8));
            out[16 + i] = static_cast<std::uint8_t>(size >> (i * 8));
        }
        return out;
    }

    struct frame_header
    {
        message_kind kind = message_kind::request;
        std::uint64_t id = 0;
        std::uint64_t size = 0;
    };

    inline frame_header decode_header(const std::array<std::uint8_t, header_size>& in)
    {
        if (in[0] != 'G' || in[1] != 'P' || in[2] != 'R' || in[3] != 'B')
            throw std::runtime_error("invalid message magic");
        const auto load16 = [&](std::size_t offset) { return static_cast<std::uint16_t>(in[offset] | (in[offset + 1] << 8)); };
        const auto load64 = [&](std::size_t offset) {
            std::uint64_t value = 0;
            for (int i = 0; i < 8; ++i)
                value |= static_cast<std::uint64_t>(in[offset + i]) << (i * 8);
            return value;
        };
        if (load16(4) != protocol_version)
            throw std::runtime_error("unsupported message version");
        const auto type = static_cast<message_kind>(load16(6));
        const auto id = load64(8);
        const auto size = load64(16);
        const auto limit = type == message_kind::binary ? binary_limit : json_limit;
        if ((type != message_kind::request && type != message_kind::response && type != message_kind::binary) || id == 0 || size == 0 || size > limit)
            throw std::runtime_error("invalid message header");
        return { type, id, size };
    }

    #ifdef _WIN32
    struct win_handle
    {
        HANDLE value = nullptr;

        win_handle() = default;
        explicit win_handle(HANDLE handle) noexcept : value(handle) {}
        ~win_handle() { reset(); }
        win_handle(const win_handle&) = delete;
        win_handle& operator=(const win_handle&) = delete;
        win_handle(win_handle&& other) noexcept : value(std::exchange(other.value, nullptr)) {}
        win_handle& operator=(win_handle&& other) noexcept
        {
            if (this != &other)
            {
                reset();
                value = std::exchange(other.value, nullptr);
            }
            return *this;
        }

        void reset(HANDLE handle = nullptr) noexcept
        {
            if (value != nullptr && value != INVALID_HANDLE_VALUE)
                CloseHandle(value);
            value = handle;
        }

        HANDLE get() const noexcept { return value; }
        explicit operator bool() const noexcept { return value != nullptr && value != INVALID_HANDLE_VALUE; }
    };

    inline void throw_win32(const char* operation, DWORD code = GetLastError())
    {
        throw std::system_error(static_cast<int>(code), std::system_category(), operation);
    }

    inline DWORD wait_milliseconds(deadline until)
    {
        if (until == deadline::max())
            return INFINITE;
        const auto now = clock::now();
        if (now >= until)
            return 0;
        const auto remaining = std::chrono::duration_cast<std::chrono::milliseconds>(until - now).count();
        return static_cast<DWORD>((std::min)(remaining, static_cast<long long>(std::numeric_limits<DWORD>::max() - 1)));
    }

    inline bool is_eof(DWORD code)
    {
        return code == ERROR_BROKEN_PIPE || code == ERROR_PIPE_NOT_CONNECTED || code == ERROR_NO_DATA || code == ERROR_HANDLE_EOF;
    }

    inline DWORD complete_io(HANDLE pipe, OVERLAPPED& operation, const char* name, deadline until, bool allow_eof)
    {
        const DWORD wait = WaitForSingleObject(operation.hEvent, wait_milliseconds(until));
        if (wait == WAIT_TIMEOUT)
        {
            CancelIoEx(pipe, &operation);
            DWORD ignored = 0;
            GetOverlappedResult(pipe, &operation, &ignored, TRUE);
            throw timeout_error(std::string(name) + " timed out");
        }
        if (wait != WAIT_OBJECT_0)
            throw_win32("WaitForSingleObject");

        DWORD transferred = 0;
        if (!GetOverlappedResult(pipe, &operation, &transferred, FALSE))
        {
            const DWORD code = GetLastError();
            if (is_eof(code) || code == ERROR_OPERATION_ABORTED)
            {
                if (allow_eof)
                    throw closed_error(std::string(name) + ": connection closed");
                throw closed_error(std::string(name) + ": connection closed in the middle of a frame");
            }
            throw_win32(name, code);
        }
        return transferred;
    }

    inline void read_exact(HANDLE pipe, void* buffer, std::size_t size, deadline until)
    {
        auto* bytes = static_cast<std::uint8_t*>(buffer);
        std::size_t done = 0;
        while (done < size)
        {
            if (until != deadline::max() && clock::now() >= until)
                throw timeout_error("pipe read timed out");
            win_handle event(CreateEventW(nullptr, TRUE, FALSE, nullptr));
            if (!event)
                throw_win32("CreateEventW");
            OVERLAPPED operation{};
            operation.hEvent = event.value;
            const DWORD chunk = static_cast<DWORD>((std::min)(size - done, static_cast<std::size_t>(1u << 20)));
            const BOOL ok = ReadFile(pipe, bytes + done, chunk, nullptr, &operation);
            const DWORD error = ok ? ERROR_SUCCESS : GetLastError();
            if (!ok && error != ERROR_IO_PENDING)
            {
                if (is_eof(error))
                    throw closed_error("pipe read: connection closed");
                throw_win32("ReadFile", error);
            }
            const DWORD transferred = complete_io(pipe, operation, "ReadFile", until, done == 0);
            if (transferred == 0)
                throw closed_error("pipe read: connection closed");
            done += transferred;
        }
    }

    inline void write_exact(HANDLE pipe, const void* buffer, std::size_t size, deadline until)
    {
        const auto* bytes = static_cast<const std::uint8_t*>(buffer);
        std::size_t done = 0;
        while (done < size)
        {
            if (until != deadline::max() && clock::now() >= until)
                throw timeout_error("pipe write timed out");
            win_handle event(CreateEventW(nullptr, TRUE, FALSE, nullptr));
            if (!event)
                throw_win32("CreateEventW");
            OVERLAPPED operation{};
            operation.hEvent = event.value;
            const DWORD chunk = static_cast<DWORD>((std::min)(size - done, static_cast<std::size_t>(1u << 20)));
            const BOOL ok = WriteFile(pipe, bytes + done, chunk, nullptr, &operation);
            const DWORD error = ok ? ERROR_SUCCESS : GetLastError();
            if (!ok && error != ERROR_IO_PENDING)
            {
                if (is_eof(error))
                    throw closed_error("pipe write: connection closed");
                throw_win32("WriteFile", error);
            }
            done += complete_io(pipe, operation, "WriteFile", until, done == 0);
        }
    }

    struct message
    {
        message_kind kind = message_kind::request;
        std::uint64_t id = 0;
        std::string payload;
    };

    inline message read_message(HANDLE pipe, deadline until)
    {
        std::array<std::uint8_t, header_size> raw{};
        read_exact(pipe, raw.data(), raw.size(), until);
        const auto header = decode_header(raw);
        message result;
        result.kind = header.kind;
        result.id = header.id;
        result.payload.resize(static_cast<std::size_t>(header.size));
        read_exact(pipe, result.payload.data(), result.payload.size(), until);
        return result;
    }

    inline void write_message(HANDLE pipe, message_kind kind, std::uint64_t id, std::string_view payload, deadline until)
    {
        const auto header = encode_header(kind, id, payload.size());
        write_exact(pipe, header.data(), header.size(), until);
        if (!payload.empty())
            write_exact(pipe, payload.data(), payload.size(), until);
    }
    #else
    struct socket_handle
    {
        int value = -1;

        socket_handle() = default;
        explicit socket_handle(int fd) noexcept : value(fd) {}
        ~socket_handle() { reset(); }
        socket_handle(const socket_handle&) = delete;
        socket_handle& operator=(const socket_handle&) = delete;
        socket_handle(socket_handle&& other) noexcept : value(std::exchange(other.value, -1)) {}
        socket_handle& operator=(socket_handle&& other) noexcept
        {
            if (this != &other)
            {
                reset();
                value = std::exchange(other.value, -1);
            }
            return *this;
        }

        void reset(int fd = -1) noexcept
        {
            if (value >= 0)
                ::close(value);
            value = fd;
        }

        int get() const noexcept { return value; }
        explicit operator bool() const noexcept { return value >= 0; }
    };

    inline int poll_timeout(deadline until)
    {
        if (until == deadline::max())
            return -1;
        const auto now = clock::now();
        if (now >= until)
            return 0;
        const auto remaining = std::chrono::duration_cast<std::chrono::milliseconds>(until - now).count();
        return remaining > std::numeric_limits<int>::max() ? std::numeric_limits<int>::max() : static_cast<int>(remaining);
    }

    inline void read_exact(int fd, void* buffer, std::size_t size, deadline until)
    {
        auto* bytes = static_cast<std::uint8_t*>(buffer);
        std::size_t done = 0;
        while (done < size)
        {
            if (until != deadline::max() && clock::now() >= until)
                throw timeout_error("socket read timed out");
            pollfd pending{ fd, POLLIN, 0 };
            const int result = ::poll(&pending, 1, poll_timeout(until));
            if (result < 0)
            {
                if (errno == EINTR)
                    continue;
                throw std::system_error(errno, std::generic_category(), "poll(socket read)");
            }
            if (result == 0)
            {
                if (until != deadline::max())
                    throw timeout_error("socket read timed out");
                continue;
            }
            if (pending.revents & POLLNVAL)
                throw std::runtime_error("socket read: invalid descriptor");
            const ssize_t received = ::recv(fd, bytes + done, size - done, 0);
            if (received < 0)
            {
                if (errno == EINTR)
                    continue;
                if (errno == ECONNRESET || errno == ENOTCONN || errno == EPIPE)
                    throw closed_error("socket read: connection closed");
                throw std::system_error(errno, std::generic_category(), "recv(socket)");
            }
            if (received == 0)
                throw closed_error("socket read: connection closed");
            done += static_cast<std::size_t>(received);
        }
    }

    inline void write_exact(int fd, const void* buffer, std::size_t size, deadline until)
    {
        const auto* bytes = static_cast<const std::uint8_t*>(buffer);
        std::size_t done = 0;
        while (done < size)
        {
            if (until != deadline::max() && clock::now() >= until)
                throw timeout_error("socket write timed out");
            pollfd pending{ fd, POLLOUT, 0 };
            const int result = ::poll(&pending, 1, poll_timeout(until));
            if (result < 0)
            {
                if (errno == EINTR)
                    continue;
                throw std::system_error(errno, std::generic_category(), "poll(socket write)");
            }
            if (result == 0)
            {
                if (until != deadline::max())
                    throw timeout_error("socket write timed out");
                continue;
            }
            if (pending.revents & POLLNVAL)
                throw std::runtime_error("socket write: invalid descriptor");
        #ifdef MSG_NOSIGNAL
            constexpr int flags = MSG_NOSIGNAL;
        #else
            constexpr int flags = 0;
        #endif
            const ssize_t sent = ::send(fd, bytes + done, size - done, flags);
            if (sent < 0)
            {
                if (errno == EINTR || errno == EAGAIN || errno == EWOULDBLOCK)
                    continue;
                if (errno == ECONNRESET || errno == ENOTCONN || errno == EPIPE)
                    throw closed_error("socket write: connection closed");
                throw std::system_error(errno, std::generic_category(), "send(socket)");
            }
            if (sent == 0)
                throw closed_error("socket write: connection closed");
            done += static_cast<std::size_t>(sent);
        }
    }

    struct message
    {
        message_kind kind = message_kind::request;
        std::uint64_t id = 0;
        std::string payload;
    };

    inline message read_message(int fd, deadline until)
    {
        std::array<std::uint8_t, header_size> raw{};
        read_exact(fd, raw.data(), raw.size(), until);
        const auto header = decode_header(raw);
        message result;
        result.kind = header.kind;
        result.id = header.id;
        result.payload.resize(static_cast<std::size_t>(header.size));
        read_exact(fd, result.payload.data(), result.payload.size(), until);
        return result;
    }

    inline void write_message(int fd, message_kind kind, std::uint64_t id, std::string_view payload, deadline until)
    {
        const auto header = encode_header(kind, id, payload.size());
        write_exact(fd, header.data(), header.size(), until);
        if (!payload.empty())
            write_exact(fd, payload.data(), payload.size(), until);
    }
    #endif

    inline std::vector<std::uint8_t> encode_png(std::span<const std::uint8_t> rgba, int width, int height)
    {
        constexpr int max_dimension = 8192;
        constexpr std::int64_t max_pixels = 33'554'432;
        if (width <= 0 || height <= 0 || width > max_dimension || height > max_dimension || static_cast<std::int64_t>(width) * height > max_pixels)
            throw std::length_error("PNG dimensions are out of range");
        const auto pixels = static_cast<std::size_t>(width) * static_cast<std::size_t>(height);
        if (pixels > std::numeric_limits<std::size_t>::max() / 4)
            throw std::length_error("PNG pixel buffer is too large");
        if (rgba.size() != pixels * 4)
            throw std::runtime_error("RGBA buffer size does not match the image size");

        png_image image{};
        image.version = PNG_IMAGE_VERSION;
        image.width = static_cast<png_uint_32>(width);
        image.height = static_cast<png_uint_32>(height);
        image.format = PNG_FORMAT_RGBA;
        png_alloc_size_t size = PNG_IMAGE_PNG_SIZE_MAX(image);
        if (size > binary_limit)
            throw std::length_error("encoded PNG exceeds the transfer limit");

        std::vector<std::uint8_t> output(size);
        if (!png_image_write_to_memory(&image, output.data(), &size, 0, rgba.data(), 0, nullptr))
            throw std::runtime_error(std::string("PNG encoding failed: ") + image.message);
        output.resize(size);
        return output;
    }

    inline std::string utc_now()
    {
        const auto now = std::chrono::system_clock::now();
        const std::time_t seconds = std::chrono::system_clock::to_time_t(now);
        std::tm tm{};
    #ifdef _WIN32
        gmtime_s(&tm, &seconds);
    #else
        gmtime_r(&seconds, &tm);
    #endif
        char buffer[24]{};
        std::strftime(buffer, sizeof(buffer), "%Y-%m-%dT%H:%M:%SZ", &tm);
        return buffer;
    }

    inline std::uint64_t process_start_time(std::uint32_t pid)
    {
    #ifdef _WIN32
        win_handle process(OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid));
        if (!process)
            return 0;
        FILETIME creation{}, exit{}, kernel{}, user{};
        if (!GetProcessTimes(process.value, &creation, &exit, &kernel, &user))
            return 0;
        ULARGE_INTEGER value{};
        value.LowPart = creation.dwLowDateTime;
        value.HighPart = creation.dwHighDateTime;
        return value.QuadPart;
    #else
        std::ifstream stream("/proc/" + std::to_string(pid) + "/stat", std::ios::binary);
        if (!stream)
            return 0;
        std::string stat;
        std::getline(stream, stat);
        const auto close = stat.rfind(')');
        if (close == std::string::npos)
            return 0;
        std::size_t cursor = close + 1;
        for (int field = 3; field <= 22; ++field)
        {
            while (cursor < stat.size() && stat[cursor] == ' ')
                ++cursor;
            const std::size_t begin = cursor;
            while (cursor < stat.size() && stat[cursor] != ' ')
                ++cursor;
            if (begin == cursor)
                return 0;
            if (field == 22)
            {
                std::uint64_t value = 0;
                for (std::size_t i = begin; i < cursor; ++i)
                {
                    if (stat[i] < '0' || stat[i] > '9')
                        return 0;
                    value = value * 10 + static_cast<std::uint64_t>(stat[i] - '0');
                }
                return value;
            }
        }
        return 0;
    #endif
    }

    #ifdef _WIN32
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
    #else
    inline std::filesystem::path instance_directory()
    {
        if (const char* override_directory = std::getenv("GUIPROBE_REGISTRY_DIR"); override_directory && *override_directory)
            return std::filesystem::path(override_directory);
        if (const char* runtime_directory = std::getenv("XDG_RUNTIME_DIR"); runtime_directory && *runtime_directory)
            return std::filesystem::path(runtime_directory) / "guiprobe";
        return std::filesystem::path("/tmp") / ("guiprobe-" + std::to_string(static_cast<unsigned long>(::getuid())));
    }

    inline std::filesystem::path socket_path(const std::string& session_id)
    {
        return instance_directory() / (session_id + ".sock");
    }
    #endif

    inline std::string new_session_id()
    {
        std::random_device random;
        const auto now = static_cast<std::uint64_t>(std::chrono::steady_clock::now().time_since_epoch().count());
        const auto mix = now ^ (static_cast<std::uint64_t>(process_id()) << 32) ^ (static_cast<std::uint64_t>(random()) << 16) ^ random();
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

    class registration
    {
    public:
        explicit registration(std::string application)
        {
            if (application.empty())
                throw std::invalid_argument("application name must not be empty");
            const auto directory = instance_directory();
            std::error_code error;
    #ifdef _WIN32
            std::filesystem::create_directories(directory, error);
            if (error)
                throw std::runtime_error("cannot create the instance directory: " + error.message());
    #else
            const bool created = std::filesystem::create_directories(directory, error);
            if (error)
                throw std::runtime_error("cannot create the instance directory: " + error.message());
            if (created && ::chmod(directory.c_str(), 0700) != 0)
                throw std::system_error(errno, std::generic_category(), "chmod(instance directory)");
    #endif

            session = new_session_id();
            app = std::move(application);
            process = process_id();
            process_start = process_start_time(process);
            started_at = utc_now();

            json::value value;
            value["session_id"] = session;
            value["application"] = app;
            value["pid"] = static_cast<unsigned long long>(process);
            value["process_start"] = static_cast<unsigned long long>(process_start);
            value["started_at"] = started_at;

            file_path = directory / (session + ".json");
            const auto temporary = directory / (session + ".tmp");
            {
                std::ofstream stream(temporary, std::ios::binary | std::ios::trunc);
                if (!stream)
                    throw std::runtime_error("cannot write the instance file");
                stream << value.to_string();
                if (!stream)
                    throw std::runtime_error("cannot write the instance file");
            }
    #ifdef _WIN32
            if (!MoveFileExW(temporary.c_str(), file_path.c_str(), MOVEFILE_REPLACE_EXISTING))
            {
                std::error_code ignored;
                std::filesystem::remove(temporary, ignored);
                throw std::system_error(static_cast<int>(GetLastError()), std::system_category(), "MoveFileExW");
            }
    #else
            if (::chmod(temporary.c_str(), 0600) != 0)
            {
                const int code = errno;
                std::error_code ignored;
                std::filesystem::remove(temporary, ignored);
                throw std::system_error(code, std::generic_category(), "chmod(instance file)");
            }
            std::filesystem::rename(temporary, file_path, error);
            if (error)
            {
                std::error_code ignored;
                std::filesystem::remove(temporary, ignored);
                throw std::system_error(error, "rename(instance file)");
            }
    #endif
            active = true;
        }

        ~registration()
        {
            if (!active)
                return;
            std::error_code error;
            std::filesystem::remove(file_path, error);
        }

        registration(const registration&) = delete;
        registration& operator=(const registration&) = delete;

        const std::string& session_id() const noexcept { return session; }
        const std::string& application() const noexcept { return app; }

    private:
        std::string session;
        std::string app;
        std::string started_at;
        std::uint32_t process = 0;
        std::uint64_t process_start = 0;
        std::filesystem::path file_path;
        bool active = false;
    };

    inline bool decode_request(const std::string& payload, const std::string& session, json::value& request, json::value& response, std::string& action)
    {
        const auto parsed = json::parse(payload);
        if (!parsed || !parsed->is_object())
        {
            set_error(response, "invalid_json", "request must be a JSON object");
            return false;
        }
        request = *parsed;
        const auto& body = request.as_object();
        if (!body.contains("request_id"))
        {
            set_error(response, "invalid_argument", "request_id is required");
            return false;
        }
        const auto& request_id = body.at("request_id");
        if (!request_id.is_string() || request_id.as_string().empty() || request_id.as_string().size() > 64)
        {
            set_error(response, "invalid_argument", "request_id must be a non-empty string of at most 64 bytes");
            return false;
        }
        response["request_id"] = request_id.as_string();
        long long version = 0;
        if (!body.contains("v") || !read_integer(body.at("v"), version))
        {
            set_error(response, "unsupported_version", "v must be 1");
            return false;
        }
        if (version != 1)
        {
            set_error(response, "unsupported_version", "unsupported protocol version");
            return false;
        }
        if (!body.contains("action") || !body.at("action").is_string())
        {
            set_error(response, "invalid_argument", "action must be a string");
            return false;
        }
        action = body.at("action").as_string();
        if (action != "hello")
        {
            if (!body.contains("session_id") || !body.at("session_id").is_string() || body.at("session_id").as_string() != session)
            {
                set_error(response, "session_mismatch", "session_id does not match this instance");
                return false;
            }
        }
        return true;
    }

    #ifdef _WIN32
    class probe_server
    {
    public:
        using request_handler = std::function<void(const json::value&, json::value&, std::string&)>;

        probe_server(std::string application, bool allow_shutdown, request_handler on_request, std::function<void()> on_shutdown)
            : application_name(std::move(application)), shutdown_allowed(allow_shutdown), handler(std::move(on_request)), shutdown_callback(std::move(on_shutdown)), record(application_name)
        {
            accept_thread = std::thread([this] { accept_loop(); });
        }

        probe_server(const probe_server&) = delete;
        probe_server& operator=(const probe_server&) = delete;

        ~probe_server() noexcept
        {
            try
            {
                stop();
            }
            catch (const std::exception& error)
            {
                SPDLOG_ERROR("探针服务器停止失败：{}", error.what());
            }
            catch (...)
            {
                SPDLOG_ERROR("探针服务器停止遇到未知错误");
            }
        }

        void stop()
        {
            std::lock_guard stop_lock(stop_mutex);
            if (stopped)
                return;
            stopping.store(true);
            {
                std::lock_guard lock(connections_mutex);
                for (const auto& slot : slots)
                {
                    std::lock_guard slot_lock(slot->mutex);
                    if (slot->handle)
                        CancelIoEx(slot->handle, nullptr);
                }
            }
            if (accept_thread.joinable())
                accept_thread.join();
            std::vector<std::thread> remaining;
            {
                std::lock_guard lock(connections_mutex);
                remaining.swap(workers);
            }
            for (auto& worker_thread : remaining)
            {
                if (worker_thread.joinable())
                    worker_thread.join();
            }
            stopped = true;
        }

        const std::string& session_id() const noexcept { return record.session_id(); }
        const std::string& application() const noexcept { return record.application(); }

    private:
        struct connection_slot
        {
            std::mutex mutex;
            HANDLE handle = nullptr;
        };

        void accept_loop() noexcept
        {
            try
            {
                const std::wstring name = pipe_name(record.session_id());
                for (;;)
                {
                    if (stopping.load())
                        break;

                    win_handle pipe(CreateNamedPipeW(name.c_str(), PIPE_ACCESS_DUPLEX | FILE_FLAG_OVERLAPPED, PIPE_TYPE_BYTE | PIPE_READMODE_BYTE | PIPE_WAIT | PIPE_REJECT_REMOTE_CLIENTS,
                                                     PIPE_UNLIMITED_INSTANCES, 64 * 1024, 64 * 1024, 0, nullptr));
                    if (!pipe)
                    {
                        Sleep(10);
                        continue;
                    }

                    win_handle connect_event(CreateEventW(nullptr, TRUE, FALSE, nullptr));
                    if (!connect_event)
                        break;
                    OVERLAPPED operation{};
                    operation.hEvent = connect_event.value;
                    const BOOL ok = ConnectNamedPipe(pipe.value, &operation);
                    const DWORD error = ok ? ERROR_SUCCESS : GetLastError();
                    bool connected = ok || error == ERROR_PIPE_CONNECTED || error == ERROR_NO_DATA;
                    if (!ok && error == ERROR_IO_PENDING)
                    {
                        connected = false;
                        while (!stopping.load())
                        {
                            const DWORD wait = WaitForSingleObject(connect_event.value, 50);
                            if (wait == WAIT_TIMEOUT)
                                continue;
                            if (wait != WAIT_OBJECT_0)
                                break;
                            DWORD transferred = 0;
                            if (GetOverlappedResult(pipe.value, &operation, &transferred, FALSE))
                                connected = true;
                            else
                            {
                                const DWORD code = GetLastError();
                                connected = code == ERROR_PIPE_CONNECTED || code == ERROR_NO_DATA;
                            }
                            break;
                        }
                        if (!connected)
                        {
                            CancelIoEx(pipe.value, &operation);
                            DWORD ignored = 0;
                            GetOverlappedResult(pipe.value, &operation, &ignored, TRUE);
                        }
                    }
                    else if (!connected)
                    {
                        continue;
                    }
                    if (!connected || stopping.load())
                        break;

                    auto slot = std::make_shared<connection_slot>();
                    slot->handle = pipe.value;
                    {
                        std::lock_guard lock(connections_mutex);
                        if (stopping.load())
                        {
                            slot->handle = nullptr;
                            break;
                        }
                        slots.push_back(slot);
                        workers.emplace_back([this, owned = std::move(pipe), slot]() mutable { serve_connection(std::move(owned), slot); });
                    }
                }
            }
            catch (const std::exception& error)
            {
                SPDLOG_ERROR("探针监听线程错误：{}", error.what());
            }
            catch (...)
            {
                SPDLOG_ERROR("探针监听线程遇到未知错误");
            }
        }

        void serve_connection(win_handle pipe, const std::shared_ptr<connection_slot>& slot) noexcept
        {
            try
            {
                for (;;)
                {
                    message frame;
                    try
                    {
                        frame = read_message(pipe.value, deadline::max());
                    }
                    catch (const std::exception&)
                    {
                        break;
                    }
                    if (frame.kind != message_kind::request)
                        break;

                    json::value response;
                    response["v"] = 1;
                    response["session_id"] = record.session_id();
                    response["request_id"] = nullptr;
                    response["ok"] = true;
                    std::string binary;
                    bool request_shutdown = false;

                    json::value request;
                    std::string action;
                    if (decode_request(frame.payload, record.session_id(), request, response, action))
                    {
                        try
                        {
                            std::lock_guard lock(request_mutex);
                            handler(request, response, binary);
                        }
                        catch (const std::exception& error)
                        {
                            SPDLOG_ERROR("探针请求处理失败：{}", error.what());
                            set_error(response, "internal_error", "internal error");
                            binary.clear();
                        }
                        catch (...)
                        {
                            SPDLOG_ERROR("探针请求处理遇到未知错误");
                            set_error(response, "internal_error", "internal error");
                            binary.clear();
                        }
                        if (action == "shutdown" && response.contains("ok") && response.at("ok").is_boolean() && response.at("ok").as_boolean())
                            request_shutdown = true;
                    }

                    std::string payload = response.to_string();
                    if (payload.size() > json_limit)
                    {
                        json::value fallback;
                        fallback["v"] = 1;
                        fallback["session_id"] = record.session_id();
                        fallback["request_id"] = nullptr;
                        fallback["ok"] = false;
                        json::value description;
                        description["code"] = "resource_limit";
                        description["message"] = "response exceeds the JSON limit";
                        fallback["error"] = std::move(description);
                        payload = fallback.to_string();
                        binary.clear();
                    }

                    try
                    {
                        const auto send_until = clock::now() + std::chrono::seconds(30);
                        write_message(pipe.value, message_kind::response, frame.id, payload, send_until);
                        if (!binary.empty())
                            write_message(pipe.value, message_kind::binary, frame.id, binary, send_until);
                    }
                    catch (const std::exception&)
                    {
                        break;
                    }
                    if (request_shutdown)
                    {
                        if (shutdown_callback)
                            shutdown_callback();
                        break;
                    }
                }
            }
            catch (const std::exception& error)
            {
                SPDLOG_ERROR("探针连接线程错误：{}", error.what());
            }
            catch (...)
            {
                SPDLOG_ERROR("探针连接线程遇到未知错误");
            }
            {
                std::lock_guard lock(slot->mutex);
                slot->handle = nullptr;
            }
        }

        std::string application_name;
        bool shutdown_allowed = false;
        request_handler handler;
        std::function<void()> shutdown_callback;
        registration record;
        std::mutex request_mutex;
        std::mutex stop_mutex;
        bool stopped = false;
        std::atomic<bool> stopping{ false };
        std::mutex connections_mutex;
        std::vector<std::shared_ptr<connection_slot>> slots;
        std::vector<std::thread> workers;
        std::thread accept_thread;
    };
    #else
    class probe_server
    {
    public:
        using request_handler = std::function<void(const json::value&, json::value&, std::string&)>;

        probe_server(std::string application, bool allow_shutdown, request_handler on_request, std::function<void()> on_shutdown)
            : application_name(std::move(application)), shutdown_allowed(allow_shutdown), handler(std::move(on_request)), shutdown_callback(std::move(on_shutdown)), record(application_name)
        {
            socket_file = socket_path(record.session_id());
            try
            {
                listen_socket = open_listener(socket_file);
                accept_thread = std::thread([this] { accept_loop(); });
            }
            catch (...)
            {
                listen_socket.reset();
                std::error_code ignored;
                std::filesystem::remove(socket_file, ignored);
                socket_file.clear();
                throw;
            }
        }

        probe_server(const probe_server&) = delete;
        probe_server& operator=(const probe_server&) = delete;

        ~probe_server() noexcept
        {
            try
            {
                stop();
            }
            catch (const std::exception& error)
            {
                SPDLOG_ERROR("探针服务器停止失败：{}", error.what());
            }
            catch (...)
            {
                SPDLOG_ERROR("探针服务器停止遇到未知错误");
            }
        }

        void stop()
        {
            std::lock_guard stop_lock(stop_mutex);
            if (stopped)
                return;
            stopping.store(true);
            {
                std::lock_guard lock(connections_mutex);
                for (const auto& slot : slots)
                {
                    std::lock_guard slot_lock(slot->mutex);
                    if (slot->fd >= 0)
                        ::shutdown(slot->fd, SHUT_RDWR);
                }
            }
            if (accept_thread.joinable())
                accept_thread.join();
            std::vector<std::thread> remaining;
            {
                std::lock_guard lock(connections_mutex);
                remaining.swap(workers);
            }
            for (auto& worker_thread : remaining)
            {
                if (worker_thread.joinable())
                    worker_thread.join();
            }
            listen_socket.reset();
            if (!socket_file.empty())
            {
                std::error_code error;
                std::filesystem::remove(socket_file, error);
                socket_file.clear();
            }
            stopped = true;
        }

        const std::string& session_id() const noexcept { return record.session_id(); }
        const std::string& application() const noexcept { return record.application(); }

    private:
        struct connection_slot
        {
            std::mutex mutex;
            int fd = -1;
        };

        socket_handle open_listener(const std::filesystem::path& path)
        {
            const std::string address = path.string();
            sockaddr_un name{};
            name.sun_family = AF_UNIX;
            if (address.empty() || address.size() >= sizeof(name.sun_path))
                throw std::runtime_error("Unix socket path is too long: " + address);
            std::memcpy(name.sun_path, address.c_str(), address.size() + 1);
            socket_handle listener(::socket(AF_UNIX, SOCK_STREAM, 0));
            if (!listener)
                throw std::system_error(errno, std::generic_category(), "socket(AF_UNIX)");
            if (::bind(listener.get(), reinterpret_cast<sockaddr*>(&name), sizeof(name)) != 0)
                throw std::system_error(errno, std::generic_category(), "bind(Unix socket)");
            try
            {
                if (::chmod(address.c_str(), 0600) != 0)
                    throw std::system_error(errno, std::generic_category(), "chmod(Unix socket)");
                if (::listen(listener.get(), SOMAXCONN) != 0)
                    throw std::system_error(errno, std::generic_category(), "listen(Unix socket)");
            }
            catch (...)
            {
                std::error_code ignored;
                std::filesystem::remove(path, ignored);
                throw;
            }
            return listener;
        }

        void accept_loop() noexcept
        {
            try
            {
                for (;;)
                {
                    if (stopping.load())
                        break;
                    pollfd pending{ listen_socket.get(), POLLIN, 0 };
                    const int result = ::poll(&pending, 1, 50);
                    if (result < 0)
                    {
                        if (errno == EINTR)
                            continue;
                        throw std::system_error(errno, std::generic_category(), "poll(accept)");
                    }
                    if (result == 0)
                        continue;
                    if (!(pending.revents & POLLIN))
                    {
                        if (pending.revents & (POLLERR | POLLHUP | POLLNVAL))
                            break;
                        continue;
                    }
                    socket_handle client(::accept(listen_socket.get(), nullptr, nullptr));
                    if (!client)
                    {
                        if (errno == EINTR)
                            continue;
                        if (stopping.load())
                            break;
                        throw std::system_error(errno, std::generic_category(), "accept(Unix socket)");
                    }
                    auto slot = std::make_shared<connection_slot>();
                    slot->fd = client.get();
                    {
                        std::lock_guard lock(connections_mutex);
                        if (stopping.load())
                            break;
                        slots.push_back(slot);
                        try
                        {
                            workers.emplace_back([this, owned = std::move(client), slot]() mutable { serve_connection(std::move(owned), slot); });
                        }
                        catch (...)
                        {
                            slot->fd = -1;
                            slots.pop_back();
                            throw;
                        }
                    }
                }
            }
            catch (const std::exception& error)
            {
                SPDLOG_ERROR("探针监听线程错误：{}", error.what());
            }
            catch (...)
            {
                SPDLOG_ERROR("探针监听线程遇到未知错误");
            }
        }

        void serve_connection(socket_handle client, const std::shared_ptr<connection_slot>& slot) noexcept
        {
            try
            {
                for (;;)
                {
                    message frame;
                    try
                    {
                        frame = read_message(client.get(), deadline::max());
                    }
                    catch (const std::exception&)
                    {
                        break;
                    }
                    if (frame.kind != message_kind::request)
                        break;

                    json::value response;
                    response["v"] = 1;
                    response["session_id"] = record.session_id();
                    response["request_id"] = nullptr;
                    response["ok"] = true;
                    std::string binary;
                    bool request_shutdown = false;

                    json::value request;
                    std::string action;
                    if (decode_request(frame.payload, record.session_id(), request, response, action))
                    {
                        try
                        {
                            std::lock_guard lock(request_mutex);
                            handler(request, response, binary);
                        }
                        catch (const std::exception& error)
                        {
                            SPDLOG_ERROR("探针请求处理失败：{}", error.what());
                            set_error(response, "internal_error", "internal error");
                            binary.clear();
                        }
                        catch (...)
                        {
                            SPDLOG_ERROR("探针请求处理遇到未知错误");
                            set_error(response, "internal_error", "internal error");
                            binary.clear();
                        }
                        if (action == "shutdown" && response.contains("ok") && response.at("ok").is_boolean() && response.at("ok").as_boolean())
                            request_shutdown = true;
                    }

                    std::string payload = response.to_string();
                    if (payload.size() > json_limit)
                    {
                        json::value fallback;
                        fallback["v"] = 1;
                        fallback["session_id"] = record.session_id();
                        fallback["request_id"] = nullptr;
                        fallback["ok"] = false;
                        json::value description;
                        description["code"] = "resource_limit";
                        description["message"] = "response exceeds the JSON limit";
                        fallback["error"] = std::move(description);
                        payload = fallback.to_string();
                        binary.clear();
                    }

                    try
                    {
                        const auto send_until = clock::now() + std::chrono::seconds(30);
                        write_message(client.get(), message_kind::response, frame.id, payload, send_until);
                        if (!binary.empty())
                            write_message(client.get(), message_kind::binary, frame.id, binary, send_until);
                    }
                    catch (const std::exception&)
                    {
                        break;
                    }
                    if (request_shutdown)
                    {
                        if (shutdown_callback)
                            shutdown_callback();
                        break;
                    }
                }
            }
            catch (const std::exception& error)
            {
                SPDLOG_ERROR("探针连接线程错误：{}", error.what());
            }
            catch (...)
            {
                SPDLOG_ERROR("探针连接线程遇到未知错误");
            }
            {
                std::lock_guard lock(slot->mutex);
                slot->fd = -1;
            }
        }

        std::string application_name;
        bool shutdown_allowed = false;
        request_handler handler;
        std::function<void()> shutdown_callback;
        registration record;
        std::mutex request_mutex;
        std::mutex stop_mutex;
        bool stopped = false;
        std::atomic<bool> stopping{ false };
        std::mutex connections_mutex;
        std::vector<std::shared_ptr<connection_slot>> slots;
        std::vector<std::thread> workers;
        std::thread accept_thread;
        socket_handle listen_socket;
        std::filesystem::path socket_file;
    };
    #endif
} // namespace rvprobe

struct probe_detail
{
    // 由 runtime_visualizer 注册的简单操作，写法与 platform_detail 的 on_xx 回调一致
    std::function<rvprobe::probe_state()> on_query;
    std::function<void()> on_redraw;
    std::function<rvprobe::resize_result(int, int)> on_resize;
    std::function<rvprobe::click_result(double, double)> on_click;
    std::function<void()> on_stop;

    void enable(runtime_visualizer::probe_options options) { settings = std::move(options); }
    void register_state(std::function<std::string()> function) { state_callback = std::move(function); }
    void register_click(std::function<std::string()> function) { click_callback = std::move(function); }
    std::uint64_t frame_number() const noexcept { return frame_count.load(std::memory_order_relaxed); }
    void read_click(rvprobe::click_result& result)
    {
        try
        {
            if (click_callback)
            {
                result.target = click_callback();
                result.reported = true;
            }
        }
        catch (...)
        {
            result.ok = false;
            result.error = "the click result callback failed";
        }
    }

    void frame_attempt(bool drawn, bool visible, int width, int height, unsigned int framebuffer);

    void start()
    {
        if (settings.application.empty())
            return;
        try
        {
            auto handler = [this](const json::value& request, json::value& response, std::string& binary) { handle_request(request, response, binary); };
            auto shutdown = [this] {
                if (on_stop)
                    on_stop();
            };
            server = std::make_unique<rvprobe::probe_server>(settings.application, settings.allow_shutdown, std::move(handler), std::move(shutdown));
        }
        catch (const std::exception& error)
        {
            SPDLOG_ERROR("探针启动失败：{}", error.what());
            server.reset();
        }
        catch (...)
        {
            SPDLOG_ERROR("探针启动遇到未知错误");
            server.reset();
        }
    }

    void stop()
    {
        try
        {
            server.reset();
        }
        catch (const std::exception& error)
        {
            SPDLOG_ERROR("探针停止失败：{}", error.what());
        }
        catch (...)
        {
            SPDLOG_ERROR("探针停止遇到未知错误");
        }
    }

private:
    using frame_callback = std::function<void(bool, bool, int, int, unsigned int)>;

    static std::vector<std::uint8_t> read_pixels(unsigned int framebuffer, int width, int height);

    void handle_request(const json::value& request, json::value& response, std::string& binary);
    std::unique_ptr<rvprobe::probe_server> server;

    runtime_visualizer::probe_options settings;
    std::function<std::string()> state_callback;
    std::function<std::string()> click_callback;
    std::atomic<std::uint64_t> applied{ 0 };
    std::atomic<std::uint64_t> frame_count{ 0 };
    std::mutex frame_mutex;
    frame_callback on_frame_attempt;
};

inline std::vector<std::uint8_t> probe_detail::read_pixels(unsigned int framebuffer, int width, int height)
{
    const std::size_t stride = static_cast<std::size_t>(width) * 4;
    std::vector<std::uint8_t> pixels(stride * static_cast<std::size_t>(height));

    GLint previous_read = 0;
    GLint previous_pack = 0;
    GLint previous_alignment = 0;
    GLint previous_row = 0;
    GLint previous_skip_rows = 0;
    GLint previous_skip_pixels = 0;
    glGetIntegerv(GL_READ_FRAMEBUFFER_BINDING, &previous_read);
    glGetIntegerv(GL_PIXEL_PACK_BUFFER_BINDING, &previous_pack);
    glGetIntegerv(GL_PACK_ALIGNMENT, &previous_alignment);
    glGetIntegerv(GL_PACK_ROW_LENGTH, &previous_row);
    glGetIntegerv(GL_PACK_SKIP_ROWS, &previous_skip_rows);
    glGetIntegerv(GL_PACK_SKIP_PIXELS, &previous_skip_pixels);

    glBindFramebuffer(GL_READ_FRAMEBUFFER, framebuffer);
    glReadBuffer(GL_COLOR_ATTACHMENT0);
    glBindBuffer(GL_PIXEL_PACK_BUFFER, 0);
    glPixelStorei(GL_PACK_ALIGNMENT, 1);
    glPixelStorei(GL_PACK_ROW_LENGTH, 0);
    glPixelStorei(GL_PACK_SKIP_ROWS, 0);
    glPixelStorei(GL_PACK_SKIP_PIXELS, 0);
    glReadPixels(0, 0, width, height, GL_RGBA, GL_UNSIGNED_BYTE, pixels.data());

    glBindFramebuffer(GL_READ_FRAMEBUFFER, static_cast<GLuint>(previous_read));
    glBindBuffer(GL_PIXEL_PACK_BUFFER, static_cast<GLuint>(previous_pack));
    glPixelStorei(GL_PACK_ALIGNMENT, previous_alignment);
    glPixelStorei(GL_PACK_ROW_LENGTH, previous_row);
    glPixelStorei(GL_PACK_SKIP_ROWS, previous_skip_rows);
    glPixelStorei(GL_PACK_SKIP_PIXELS, previous_skip_pixels);

    const GLenum error = glGetError();
    if (error != GL_NO_ERROR)
    {
        while (glGetError() != GL_NO_ERROR) {}
        throw std::runtime_error(std::string("reading back RGBA8 pixels failed (OpenGL error ") + std::to_string(error) + ")");
    }

    for (std::size_t top = 0, bottom = pixels.size() - stride; top < bottom; top += stride, bottom -= stride)
        std::swap_ranges(pixels.begin() + static_cast<std::ptrdiff_t>(top), pixels.begin() + static_cast<std::ptrdiff_t>(top + stride), pixels.begin() + static_cast<std::ptrdiff_t>(bottom));
    for (std::size_t i = 3; i < pixels.size(); i += 4)
        pixels[i] = 255;
    return pixels;
}

inline void probe_detail::frame_attempt(bool drawn, bool visible, int width, int height, unsigned int framebuffer)
{
    if (settings.application.empty())
        return;
    if (drawn)
        frame_count.fetch_add(1, std::memory_order_acq_rel);

    frame_callback callback;
    {
        std::lock_guard lock(frame_mutex);
        callback = std::move(on_frame_attempt);
    }
    if (callback)
        callback(drawn, visible, width, height, framebuffer);
}

inline void probe_detail::handle_request(const json::value& request, json::value& response, std::string& binary)
{
    using namespace rvprobe;
    const auto& body = request.as_object();
    const std::string action = body.at("action").as_string();
    const auto read_field = [&](const char* name, long long& out) -> bool {
        const json::value* value = body.find_value(name);
        return value && read_integer(*value, out);
    };
    const auto reject_unknown = [&](const json::object& object, std::initializer_list<const char*> allowed) {
        std::string unknown;
        if (check_fields(object, allowed, unknown))
            return false;
        set_error(response, "invalid_argument", "unknown field: " + unknown);
        return true;
    };
    const auto fail_timeout = [&](const std::vector<std::string>& unmet) {
        const auto state = on_query();
        json::value details;
        details["frame_id"] = static_cast<unsigned long long>(state.frame);
        details["last_applied_command_id"] = static_cast<unsigned long long>(applied.load());
        details["client_size"] = json::array{ state.width, state.height };
        json::array missing;
        for (const auto& name : unmet)
            missing.push_back(name);
        details["unmet"] = std::move(missing);
        set_error(response, "timeout", "waiting for the capture timed out", std::move(details));
    };
    if (action == "hello")
    {
        if (reject_unknown(body, { "v", "request_id", "action", "session_id" }))
            return;
        const auto state = on_query();
        response["surface"] = "main";
        response["application"] = settings.application;
        response["pid"] = static_cast<unsigned long long>(process_id());
        response["transport"] = transport_name();
        response["client_size"] = json::array{ state.width, state.height };
        response["scale"] = 1;
        response["last_applied_command_id"] = static_cast<unsigned long long>(applied.load());
        json::array actions;
        actions.push_back("hello");
        actions.push_back("resize");
        if (state.mouse)
            actions.push_back("click");
        actions.push_back("capture");
        if (settings.allow_shutdown)
            actions.push_back("shutdown");
        response["actions"] = std::move(actions);
        response["capabilities"] = json::array{ state.mode, "png", "binary_png" };
        return;
    }

    if (action == "resize")
    {
        if (reject_unknown(body, { "v", "request_id", "action", "session_id", "width", "height" }))
            return;
        long long new_width = 0;
        long long new_height = 0;
        if (!read_field("width", new_width) || !read_field("height", new_height) || new_width < 1 || new_height < 1 || new_width > 8192 || new_height > 8192 || new_width * new_height > 33'554'432)
        {
            set_error(response, "invalid_argument", "width and height must be integers within the supported range");
            return;
        }
        if (applied.load() >= (1ULL << 53) - 1)
        {
            set_error(response, "resource_limit", "command id space is exhausted");
            return;
        }

        const resize_result result = on_resize ? on_resize(static_cast<int>(new_width), static_cast<int>(new_height)) : resize_result{};
        if (!result.ok || result.width != static_cast<int>(new_width) || result.height != static_cast<int>(new_height))
        {
            set_error(response, "render_failed", result.error.empty() ? "resizing the rendering surface failed" : result.error);
            return;
        }
        const auto command = applied.fetch_add(1) + 1;
        response["command_id"] = static_cast<unsigned long long>(command);
        response["client_size"] = json::array{ result.width, result.height };
        return;
    }

    if (action == "click")
    {
        if (reject_unknown(body, { "v", "request_id", "action", "session_id", "x", "y" }))
            return;
        const auto state = on_query();
        if (!state.mouse)
        {
            set_error(response, "unsupported_action", "the application did not register mouse input");
            return;
        }
        long long x = 0;
        long long y = 0;
        if (!read_field("x", x) || !read_field("y", y) || x < 0 || y < 0 || x >= state.width || y >= state.height)
        {
            set_error(response, "invalid_argument", "click coordinates are outside the surface");
            return;
        }
        if (applied.load() >= (1ULL << 53) - 1)
        {
            set_error(response, "resource_limit", "command id space is exhausted");
            return;
        }

        const click_result result = on_click ? on_click(static_cast<double>(x), static_cast<double>(y)) : click_result{};
        if (!result.ok)
        {
            set_error(response, "render_failed", result.error.empty() ? "the input handler failed" : result.error);
            return;
        }
        const auto command = applied.fetch_add(1) + 1;
        response["command_id"] = static_cast<unsigned long long>(command);
        response["hit_reported"] = result.reported;
        response["hit"] = !result.target.empty();
        response["target"] = result.target.empty() ? json::value(nullptr) : json::value(result.target);
        return;
    }

    if (action == "capture")
    {
        if (reject_unknown(body, { "v", "request_id", "action", "session_id", "surface", "after_command", "until", "timeout_ms" }))
            return;
        if (body.contains("surface"))
        {
            const auto& surface = body.at("surface");
            if (!surface.is_string())
            {
                set_error(response, "invalid_argument", "surface must be a string");
                return;
            }
            if (surface.as_string() != "main")
            {
                set_error(response, "unknown_surface", "only the main surface is available");
                return;
            }
        }
        long long timeout_ms = 5000;
        if (body.contains("timeout_ms") && (!read_field("timeout_ms", timeout_ms) || timeout_ms < 1 || timeout_ms > 30000))
        {
            set_error(response, "invalid_argument", "timeout_ms must be between 1 and 30000");
            return;
        }
        const auto capture_until = clock::now() + std::chrono::milliseconds(timeout_ms);

        long long after_command = 0;
        const bool has_after = body.contains("after_command");
        if (has_after && (!read_field("after_command", after_command) || after_command < 0))
        {
            set_error(response, "invalid_argument", "after_command must be a non-negative integer");
            return;
        }
        if (has_after && static_cast<unsigned long long>(after_command) > applied.load())
        {
            set_error(response, "unknown_command", "after_command has not been applied");
            return;
        }

        bool require_size = false;
        long long until_width = 0;
        long long until_height = 0;
        bool require_layout = false;
        bool layout_ready = false;
        if (body.contains("until"))
        {
            const auto& until_value = body.at("until");
            if (!until_value.is_object())
            {
                set_error(response, "invalid_argument", "until must be an object");
                return;
            }
            const auto& until_object = until_value.as_object();
            if (reject_unknown(until_object, { "client_size", "layout_ready" }))
                return;
            if (until_object.contains("client_size"))
            {
                const auto& size = until_object.at("client_size");
                if (!size.is_array() || size.as_array().size() != 2 || !read_integer(size.at(0), until_width) || !read_integer(size.at(1), until_height) || until_width < 1 || until_height < 1)
                {
                    set_error(response, "invalid_argument", "until.client_size must be a pair of positive integers");
                    return;
                }
                require_size = true;
            }
            if (until_object.contains("layout_ready"))
            {
                const auto& flag = until_object.at("layout_ready");
                if (!flag.is_boolean())
                {
                    set_error(response, "invalid_argument", "until.layout_ready must be a boolean");
                    return;
                }
                require_layout = true;
                layout_ready = flag.as_boolean();
            }
        }

        std::vector<std::string> unmet;
        for (;;)
        {
            const auto state = on_query();
            unmet.clear();
            if (require_size && (state.width != until_width || state.height != until_height))
                unmet.emplace_back("client_size");
            if (require_layout && !layout_ready)
                unmet.emplace_back("layout_ready");
            if (unmet.empty())
                break;
            if (clock::now() >= capture_until)
            {
                fail_timeout(unmet);
                return;
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
        }

        auto done = std::make_shared<std::latch>(1);
        capture_result result;
        {
            std::lock_guard lock(frame_mutex);
            on_frame_attempt = [this, done, &result](bool drawn, bool visible, int width, int height, unsigned int framebuffer) {
                result.width = width;
                result.height = height;
                result.frame = frame_count.load(std::memory_order_relaxed);
                if (!drawn)
                {
                    if (!visible)
                    {
                        result.ok = true;
                        result.visible = false;
                        result.updated = false;
                    }
                    else
                    {
                        result.ok = false;
                        result.error = "the rendering surface size is not supported";
                    }
                }
                else
                {
                    result.visible = true;
                    result.updated = true;
                    try
                    {
                        if (state_callback)
                            result.state_text = state_callback();
                        result.pixels = read_pixels(framebuffer, width, height);
                        result.ok = true;
                    }
                    catch (const std::exception& error)
                    {
                        result.ok = false;
                        result.error = error.what();
                    }
                    catch (...)
                    {
                        result.ok = false;
                        result.error = "capturing the frame failed";
                    }
                }
                done->count_down();
            };
        }
        if (on_redraw)
            on_redraw();
        done->wait();
        if (!result.ok)
        {
            set_error(response, "capture_failed", result.error.empty() ? "capturing the frame failed" : result.error);
            return;
        }

        json::value state_value = json::value(json::object{});
        if (result.updated && state_callback)
        {
            const auto parsed = json::parse(result.state_text);
            if (!parsed || !parsed->is_object())
            {
                set_error(response, "capture_failed", "the probe state callback must return a JSON object");
                return;
            }
            state_value = *parsed;
        }
        std::string png;
        if (result.updated)
        {
            try
            {
                const auto encoded = encode_png(result.pixels, result.width, result.height);
                png.assign(reinterpret_cast<const char*>(encoded.data()), encoded.size());
            }
            catch (const std::length_error&)
            {
                set_error(response, "resource_limit", "capturing the frame ran out of memory");
                return;
            }
            catch (const std::exception&)
            {
                set_error(response, "capture_failed", "reading back or encoding the frame failed");
                return;
            }
        }

        response["surface"] = "main";
        response["visible"] = result.visible;
        response["updated"] = result.updated;
        response["frame_id"] = static_cast<unsigned long long>(result.frame);
        response["last_applied_command_id"] = static_cast<unsigned long long>(applied.load());
        response["snapshot_id"] = result.updated ? json::value("snap_" + std::to_string(result.frame)) : json::value(nullptr);
        response["client_size"] = json::array{ result.width, result.height };
        response["layout_ready"] = true;
        response["state"] = state_value;
        if (result.updated)
        {
            json::value image;
            image["transfer"] = "binary";
            image["format"] = "png";
            image["width"] = result.width;
            image["height"] = result.height;
            image["size"] = static_cast<unsigned long long>(png.size());
            response["image"] = std::move(image);
            binary = std::move(png);
        }
        else
            response["image"] = nullptr;
        return;
    }

    if (action == "shutdown")
    {
        if (reject_unknown(body, { "v", "request_id", "action", "session_id" }))
            return;
        if (!settings.allow_shutdown)
        {
            set_error(response, "unsupported_action", "shutdown is not enabled on this instance");
            return;
        }
        return;
    }

    set_error(response, "unknown_action", "unsupported action: " + action);
}

#endif // PROBE_ENABLED
