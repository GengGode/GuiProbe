#pragma once

#include "platform/handle.h"

#include <meojson/json.hpp>

#include <chrono>
#include <cstdint>
#include <string>
#include <vector>

namespace guiprobe
{
// 单个 GuiProbe 会话的同步客户端；一条连接不能在多个线程间共享。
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

    // `fields` 中不能包含保留字段 v、request_id、action 和 session_id。
    reply request(const std::string& action, const json::value& fields = json::value(json::object{}),
                  std::chrono::milliseconds timeout = std::chrono::seconds(30));

    json::value hello(std::chrono::milliseconds timeout = std::chrono::seconds(5));
    json::value resize(int width, int height);
    json::value click(int x, int y);
    // timeout 为零时，按 `fields` 中的 timeout_ms 推导截止时间。
    reply capture(const json::value& fields = json::value(json::object{}), std::chrono::milliseconds timeout = std::chrono::milliseconds(0));
    json::value shutdown();

private:
    handle pipe_;
    std::string session_id_;
    std::uint64_t next_request_ = 1;
};
}

#include "client.inl"
