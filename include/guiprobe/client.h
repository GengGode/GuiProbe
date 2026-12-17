#pragma once

#include "platform/handle.h"

#include <meojson/json.hpp>

#include <chrono>
#include <cstdint>
#include <string>
#include <vector>

namespace guiprobe
{
// Synchronous client for one GuiProbe session. A connection is not shared between threads.
class client
{
public:
    struct reply
    {
        json::value json;
        std::vector<std::uint8_t> binary;
    };

    client() = default;
    client(const client&) = delete;
    client& operator=(const client&) = delete;
    ~client();

    void connect(const std::string& session_id, std::chrono::milliseconds timeout = std::chrono::seconds(10));
    void close() noexcept;

    [[nodiscard]] bool connected() const noexcept { return static_cast<bool>(pipe_); }
    [[nodiscard]] const std::string& session_id() const noexcept { return session_id_; }

    // Protocol fields v, request_id, action and session_id are reserved in `fields`.
    reply request(const std::string& action, const json::value& fields = json::value(json::object{}),
                  std::chrono::milliseconds timeout = std::chrono::seconds(30));

    json::value hello(std::chrono::milliseconds timeout = std::chrono::seconds(5));
    json::value resize(int width, int height);
    json::value click(int x, int y);
    // When timeout is zero, the deadline is derived from timeout_ms in `fields`.
    reply capture(const json::value& fields = json::value(json::object{}), std::chrono::milliseconds timeout = std::chrono::milliseconds(0));
    json::value shutdown();

private:
    handle pipe_;
    std::string session_id_;
    std::uint64_t next_request_ = 1;
};
}

#include "client.inl"

