#pragma once

#include "../transport/io.h"
#include "../transport/registry.h"
#include "../wire/wire.h"

#include <meojson/json.hpp>

#include <atomic>
#include <chrono>
#include <cstddef>
#include <functional>
#include <memory>
#include <mutex>
#include <stdexcept>
#include <string>
#include <system_error>
#include <thread>
#include <utility>
#include <vector>

namespace guiprobe::runtime_detail
{
struct protocol_error : std::runtime_error
{
    std::string code;
    json::value details;

    protocol_error(std::string error_code, std::string message, json::value extra = nullptr)
        : std::runtime_error(std::move(message))
        , code(std::move(error_code))
        , details(std::move(extra))
    {
    }
};

struct server_options
{
    std::string application;
    bool allow_shutdown = false;
    std::function<void()> on_shutdown_request;
};

// Owns the local listener, instance registration and request worker threads.
// The request handler is serialized across connections.
class probe_server
{
public:
    using handler = std::function<void(const json::value& request, json::value& response, std::string& binary)>;

    probe_server(server_options options, handler on_request)
        : options_(std::move(options))
        , handler_(std::move(on_request))
        , record_(options_.application)
    {
        if (!handler_)
            throw std::invalid_argument("a request handler is required");
        accept_thread_ = std::thread([this] { accept_loop(); });
    }

    probe_server(const probe_server&) = delete;
    probe_server& operator=(const probe_server&) = delete;

    ~probe_server() { stop(); }

    // Idempotent; waits until the accept loop and all connection workers have finished.
    void stop()
    {
        std::lock_guard stop_lock(stop_mutex_);
        if (stopped_)
            return;
        stopping_.store(true);
        {
            std::lock_guard lock(connections_mutex_);
            for (const auto& slot : slots_)
            {
                std::lock_guard slot_lock(slot->mutex);
                if (slot->handle)
                    CancelIoEx(slot->handle, nullptr);
            }
        }
        if (accept_thread_.joinable())
            accept_thread_.join();
        std::vector<std::thread> workers;
        {
            std::lock_guard lock(connections_mutex_);
            workers.swap(workers_);
        }
        for (auto& worker : workers)
        {
            if (worker.joinable())
                worker.join();
        }
        stopped_ = true;
    }

    [[nodiscard]] const std::string& session_id() const noexcept { return record_.session_id(); }
    [[nodiscard]] const std::string& application() const noexcept { return record_.info().application; }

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
            const std::wstring pipe_name = registry::pipe_name(record_.session_id());
            for (;;)
            {
                if (stopping_.load())
                    break;

                guiprobe::handle pipe(CreateNamedPipeW(
                    pipe_name.c_str(), PIPE_ACCESS_DUPLEX | FILE_FLAG_OVERLAPPED,
                    PIPE_TYPE_BYTE | PIPE_READMODE_BYTE | PIPE_WAIT | PIPE_REJECT_REMOTE_CLIENTS,
                    PIPE_UNLIMITED_INSTANCES, 64 * 1024, 64 * 1024, 0, nullptr));
                if (!pipe)
                {
                    Sleep(10);
                    continue;
                }

                guiprobe::handle connect_event(CreateEventW(nullptr, TRUE, FALSE, nullptr));
                if (!connect_event)
                    break;
                OVERLAPPED operation{};
                operation.hEvent = connect_event.get();
                const BOOL ok = ConnectNamedPipe(pipe.get(), &operation);
                const DWORD error = ok ? ERROR_SUCCESS : GetLastError();
                bool connected = ok || error == ERROR_PIPE_CONNECTED || error == ERROR_NO_DATA;
                if (!ok && error == ERROR_IO_PENDING)
                {
                    connected = false;
                    while (!stopping_.load())
                    {
                        const DWORD wait = WaitForSingleObject(connect_event.get(), 50);
                        if (wait == WAIT_TIMEOUT)
                            continue;
                        if (wait != WAIT_OBJECT_0)
                            break;
                        DWORD transferred = 0;
                        if (GetOverlappedResult(pipe.get(), &operation, &transferred, FALSE))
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
                        CancelIoEx(pipe.get(), &operation);
                        DWORD ignored = 0;
                        GetOverlappedResult(pipe.get(), &operation, &ignored, TRUE);
                    }
                }
                else if (!connected)
                {
                    continue;
                }
                if (!connected || stopping_.load())
                    break;

                auto slot = std::make_shared<connection_slot>();
                slot->handle = pipe.get();
                {
                    std::lock_guard lock(connections_mutex_);
                    if (stopping_.load())
                        break;
                    slots_.push_back(slot);
                    workers_.emplace_back([this, owned = std::move(pipe), slot]() mutable {
                        serve_connection(std::move(owned), slot);
                    });
                }
            }
        }
        catch (...)
        {
        }
    }

    void serve_connection(guiprobe::handle pipe, const std::shared_ptr<connection_slot>& slot) noexcept
    {
        try
        {
            for (;;)
            {
                io::message frame;
                try
                {
                    frame = io::read_message(pipe.get(), io::deadline::max());
                }
                catch (const std::exception&)
                {
                    break;
                }
                if (frame.type != wire::kind::request)
                    break;

                json::value response;
                response["v"] = 1;
                response["session_id"] = record_.session_id();
                response["request_id"] = nullptr;
                response["ok"] = true;
                std::string binary;
                bool request_shutdown = false;

                try
                {
                    json::value request;
                    const auto parsed = json::parse(frame.payload);
                    if (!parsed || !parsed->is_object())
                        throw protocol_error("invalid_json", "request must be a JSON object");
                    request = *parsed;
                    const auto& body = request.as_object();

                    if (!body.contains("request_id"))
                        throw protocol_error("invalid_argument", "request_id is required");
                    const auto& request_id = body.at("request_id");
                    if (!request_id.is_string() || request_id.as_string().empty() || request_id.as_string().size() > 64)
                        throw protocol_error("invalid_argument", "request_id must be a non-empty string of at most 64 bytes");
                    response["request_id"] = request_id.as_string();

                    if (!body.contains("v"))
                        throw protocol_error("unsupported_version", "v must be 1");
                    long long version = 0;
                    try
                    {
                        version = body.at("v").as_long_long();
                    }
                    catch (const std::exception&)
                    {
                        throw protocol_error("unsupported_version", "v must be 1");
                    }
                    if (version != 1)
                        throw protocol_error("unsupported_version", "unsupported protocol version");

                    if (!body.contains("action") || !body.at("action").is_string())
                        throw protocol_error("invalid_argument", "action must be a string");
                    const std::string action = body.at("action").as_string();
                    if (action != "hello")
                    {
                        if (!body.contains("session_id") || !body.at("session_id").is_string()
                            || body.at("session_id").as_string() != record_.session_id())
                            throw protocol_error("session_mismatch", "session_id does not match this instance");
                    }

                    {
                        std::lock_guard lock(request_mutex_);
                        handler_(request, response, binary);
                    }
                    if (action == "shutdown" && response.contains("ok") && response.at("ok").is_boolean()
                        && response.at("ok").as_boolean())
                        request_shutdown = true;
                }
                catch (const protocol_error& error)
                {
                    response["ok"] = false;
                    json::value description;
                    description["code"] = error.code;
                    description["message"] = error.what();
                    if (!error.details.is_null())
                        description["details"] = error.details;
                    response["error"] = std::move(description);
                    binary.clear();
                }
                catch (const std::exception&)
                {
                    response["ok"] = false;
                    json::value description;
                    description["code"] = "internal_error";
                    description["message"] = "internal error";
                    response["error"] = std::move(description);
                    binary.clear();
                }

                std::string payload;
                try
                {
                    payload = response.to_string();
                }
                catch (...)
                {
                    break;
                }
                if (payload.size() > wire::json_limit)
                {
                    json::value fallback;
                    fallback["v"] = 1;
                    fallback["session_id"] = record_.session_id();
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
                    const auto send_until = io::clock::now() + std::chrono::seconds(30);
                    io::write_message(pipe.get(), wire::kind::response, frame.id, payload, send_until);
                    if (!binary.empty())
                        io::write_message(pipe.get(), wire::kind::binary, frame.id, binary, send_until);
                }
                catch (const std::exception&)
                {
                    break;
                }
                if (request_shutdown)
                {
                    if (options_.on_shutdown_request)
                        options_.on_shutdown_request();
                    break;
                }
            }
        }
        catch (...)
        {
        }
        {
            std::lock_guard lock(slot->mutex);
            slot->handle = nullptr;
        }
    }

    server_options options_;
    handler handler_;
    registry::registration record_;
    std::mutex request_mutex_;
    std::mutex stop_mutex_;
    bool stopped_ = false;
    std::atomic_bool stopping_{false};
    std::mutex connections_mutex_;
    std::vector<std::shared_ptr<connection_slot>> slots_;
    std::vector<std::thread> workers_;
    std::thread accept_thread_;
};
}
