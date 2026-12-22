#pragma once

#include "transport/io.h"
#include "transport/registry.h"

#include <stdexcept>
#include <system_error>

namespace guiprobe
{
inline client::~client()
{
    close();
}

inline void client::close() noexcept
{
    pipe_.reset();
}

inline void client::connect(const std::string& session_id, std::chrono::milliseconds timeout)
{
    close();
    if (session_id.empty())
        throw std::invalid_argument("session_id must not be empty");
    session_id_ = session_id;
    next_request_ = 1;
    try
    {
        pipe_ = io::open_pipe(registry::pipe_name(session_id_), io::clock::now() + timeout);
    }
    catch (...)
    {
        session_id_.clear();
        throw;
    }
}

inline client::reply client::request(const std::string& action, const json::value& fields, std::chrono::milliseconds timeout)
{
    if (!pipe_)
        throw std::logic_error("the client is not connected");
    if (!fields.is_object())
        throw std::invalid_argument("request fields must be a JSON object");
    for (const auto& entry : fields.as_object())
    {
        if (entry.first == "v" || entry.first == "request_id" || entry.first == "action" || entry.first == "session_id")
            throw std::invalid_argument("reserved request field: " + entry.first);
    }

    const std::uint64_t frame_id = next_request_++;
    json::value body;
    body["v"] = 1;
    body["request_id"] = "r" + std::to_string(frame_id);
    body["action"] = action;
    if (action != "hello")
        body["session_id"] = session_id_;
    for (const auto& entry : fields.as_object())
        body[entry.first] = entry.second;

    const auto text = body.to_string();
    const auto deadline = io::clock::now() + timeout;
    io::write_message(pipe_.get(), wire::kind::request, frame_id, text, deadline);

    const auto response_frame = io::read_message(pipe_.get(), deadline);
    if (response_frame.type != wire::kind::response || response_frame.id != frame_id)
        throw std::runtime_error("unexpected response frame");
    const auto parsed = json::parse(response_frame.payload);
    if (!parsed || !parsed->is_object())
        throw std::runtime_error("the response is not a JSON object");

    reply result;
    result.json = *parsed;
    if (action != "capture" || !result.json.contains("ok") || !result.json.at("ok").is_boolean()
        || !result.json.at("ok").as_boolean())
        return result;
    if (result.json.contains("updated") && result.json.at("updated").is_boolean() && !result.json.at("updated").as_boolean())
        return result;
    if (!result.json.contains("image") || !result.json.at("image").is_object())
        throw std::runtime_error("capture response is missing image metadata");
    const auto& image = result.json.at("image");
    if (!image.contains("transfer") || !image.at("transfer").is_string() || image.at("transfer").as_string() != "binary")
        throw std::runtime_error("capture response has no binary image");

    long long image_size = -1;
    try
    {
        image_size = image.at("size").as_long_long();
    }
    catch (const std::exception&)
    {
    }
    if (image_size <= 0 || static_cast<unsigned long long>(image_size) > wire::binary_limit)
        throw std::runtime_error("capture response has an invalid image size");

    const auto binary_frame = io::read_message(pipe_.get(), deadline);
    if (binary_frame.type != wire::kind::binary || binary_frame.id != frame_id
        || binary_frame.payload.size() != static_cast<std::size_t>(image_size))
        throw std::runtime_error("unexpected image frame");
    result.binary.assign(reinterpret_cast<const std::uint8_t*>(binary_frame.payload.data()),
                         reinterpret_cast<const std::uint8_t*>(binary_frame.payload.data()) + binary_frame.payload.size());
    return result;
}

inline json::value client::hello(std::chrono::milliseconds timeout)
{
    return request("hello", json::value(json::object{}), timeout).json;
}

inline json::value client::resize(int width, int height)
{
    json::value fields;
    fields["width"] = width;
    fields["height"] = height;
    return request("resize", fields).json;
}

inline json::value client::click(int x, int y)
{
    json::value fields;
    fields["x"] = x;
    fields["y"] = y;
    return request("click", fields).json;
}

inline client::reply client::capture(const json::value& fields, std::chrono::milliseconds timeout)
{
    if (timeout.count() <= 0)
    {
        long long capture_timeout = 5000;
        if (fields.is_object() && fields.contains("timeout_ms"))
        {
            try
            {
                capture_timeout = fields.at("timeout_ms").as_long_long();
            }
            catch (const std::exception&)
            {
                capture_timeout = 5000;
            }
        }
        capture_timeout = capture_timeout < 1 ? 1 : (capture_timeout > 30000 ? 30000 : capture_timeout);
        timeout = std::chrono::milliseconds(capture_timeout + 15000);
    }
    return request("capture", fields, timeout);
}

inline json::value client::shutdown()
{
    return request("shutdown", json::value(json::object{})).json;
}
}

