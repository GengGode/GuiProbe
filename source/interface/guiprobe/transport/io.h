#pragma once

#include "../platform/handle.h"
#include "../wire/wire.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <stdexcept>
#include <string>
#include <string_view>
#include <system_error>

namespace guiprobe::io
{
using clock = std::chrono::steady_clock;
using deadline = clock::time_point;

struct eof_error : std::runtime_error
{
    using std::runtime_error::runtime_error;
};

struct timeout_error : std::runtime_error
{
    using std::runtime_error::runtime_error;
};

struct message
{
    wire::kind type = wire::kind::request;
    std::uint64_t id = 0;
    std::string payload;
};

[[noreturn]] inline void throw_win32(const char* operation, DWORD code = GetLastError())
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

inline bool is_eof_error(DWORD code)
{
    return code == ERROR_BROKEN_PIPE || code == ERROR_PIPE_NOT_CONNECTED || code == ERROR_NO_DATA || code == ERROR_HANDLE_EOF;
}

// Completes an overlapped operation. On timeout or failure the operation is cancelled and drained
// before returning, so stack buffers borrowed by the kernel stay valid.
inline DWORD complete(HANDLE pipe, OVERLAPPED& operation, const char* name, deadline until, bool allow_eof_at_start)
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
        if (is_eof_error(code) || code == ERROR_OPERATION_ABORTED)
        {
            if (allow_eof_at_start)
                throw eof_error(std::string(name) + ": connection closed");
            throw eof_error(std::string(name) + ": connection closed in the middle of a frame");
        }
        throw_win32(name, code);
    }
    return transferred;
}

inline void wait_timeout_or_stop(HANDLE pipe, OVERLAPPED& operation, HANDLE stop_event, const char* name)
{
    const HANDLE events[] = {operation.hEvent, stop_event};
    const DWORD result = WaitForMultipleObjects(2, events, FALSE, INFINITE);
    if (result == WAIT_OBJECT_0 + 1)
    {
        CancelIoEx(pipe, &operation);
        DWORD ignored = 0;
        GetOverlappedResult(pipe, &operation, &ignored, TRUE);
        throw eof_error(std::string(name) + ": stopped");
    }
    if (result != WAIT_OBJECT_0)
        throw_win32("WaitForMultipleObjects");
}

inline void read_exact(HANDLE pipe, void* buffer, std::size_t size, deadline until)
{
    auto* bytes = static_cast<std::uint8_t*>(buffer);
    std::size_t done = 0;
    while (done < size)
    {
        if (until != deadline::max() && clock::now() >= until)
            throw timeout_error("pipe read timed out");
        handle event(CreateEventW(nullptr, TRUE, FALSE, nullptr));
        if (!event)
            throw_win32("CreateEventW");
        OVERLAPPED operation{};
        operation.hEvent = event.get();
        const DWORD chunk = static_cast<DWORD>((std::min)(size - done, static_cast<std::size_t>(1u << 20)));
        const BOOL ok = ReadFile(pipe, bytes + done, chunk, nullptr, &operation);
        const DWORD error = ok ? ERROR_SUCCESS : GetLastError();
        if (!ok && error != ERROR_IO_PENDING)
        {
            if (is_eof_error(error))
                throw eof_error("pipe read: connection closed");
            throw_win32("ReadFile", error);
        }
        const DWORD transferred = complete(pipe, operation, "ReadFile", until, done == 0);
        if (transferred == 0)
            throw eof_error("pipe read: connection closed");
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
        handle event(CreateEventW(nullptr, TRUE, FALSE, nullptr));
        if (!event)
            throw_win32("CreateEventW");
        OVERLAPPED operation{};
        operation.hEvent = event.get();
        const DWORD chunk = static_cast<DWORD>((std::min)(size - done, static_cast<std::size_t>(1u << 20)));
        const BOOL ok = WriteFile(pipe, bytes + done, chunk, nullptr, &operation);
        const DWORD error = ok ? ERROR_SUCCESS : GetLastError();
        if (!ok && error != ERROR_IO_PENDING)
        {
            if (is_eof_error(error))
                throw eof_error("pipe write: connection closed");
            throw_win32("WriteFile", error);
        }
        done += complete(pipe, operation, "WriteFile", until, done == 0);
    }
}

inline message read_message(HANDLE pipe, deadline until)
{
    std::array<std::uint8_t, wire::header_size> raw{};
    read_exact(pipe, raw.data(), raw.size(), until);
    const auto header = wire::decode(raw);
    message result;
    result.type = header.type;
    result.id = header.id;
    result.payload.resize(static_cast<std::size_t>(header.size));
    read_exact(pipe, result.payload.data(), result.payload.size(), until);
    return result;
}

inline void write_message(HANDLE pipe, wire::kind type, std::uint64_t id, std::string_view payload, deadline until)
{
    const auto header = wire::encode(type, id, payload.size());
    write_exact(pipe, header.data(), header.size(), until);
    if (!payload.empty())
        write_exact(pipe, payload.data(), payload.size(), until);
}

// Opens the client end of a named pipe, retrying while all instances are busy.
inline handle open_pipe(const std::wstring& name, deadline until)
{
    const auto first_attempt = clock::now();
    for (;;)
    {
        handle pipe(CreateFileW(name.c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr, OPEN_EXISTING,
                                FILE_ATTRIBUTE_NORMAL | FILE_FLAG_OVERLAPPED, nullptr));
        if (pipe)
            return pipe;
        const DWORD error = GetLastError();
        if (error == ERROR_PIPE_BUSY)
        {
            if (until != deadline::max() && clock::now() >= until)
                throw timeout_error("named pipe is busy");
            WaitNamedPipeW(name.c_str(), 20);
            continue;
        }
        if (error == ERROR_FILE_NOT_FOUND)
        {
            const auto grace_end = (std::min)(until, first_attempt + std::chrono::milliseconds(1000));
            if (clock::now() < grace_end)
            {
                Sleep(5);
                continue;
            }
            throw eof_error("named pipe not found");
        }
        throw_win32("CreateFileW", error);
    }
}
}
