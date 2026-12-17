#pragma once

#include "../capture/png.h"

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <exception>
#include <initializer_list>
#include <memory>
#include <mutex>
#include <stdexcept>
#include <string>
#include <thread>
#include <utility>
#include <vector>

namespace guiprobe
{
namespace probe_detail
{
struct completion
{
    std::mutex mutex;
    std::condition_variable changed;
    bool done = false;
    std::exception_ptr error;
};

inline void complete(const std::shared_ptr<completion>& state) noexcept
{
    {
        std::lock_guard lock(state->mutex);
        state->done = true;
    }
    state->changed.notify_all();
}

template <typename fn_t>
inline void complete_with(const std::shared_ptr<completion>& state, fn_t&& fn) noexcept
{
    try
    {
        fn();
    }
    catch (...)
    {
        state->error = std::current_exception();
    }
    complete(state);
}

inline void wait_for_completion(const std::shared_ptr<completion>& state, io::deadline until, const std::atomic_bool& stopping)
{
    std::exception_ptr error;
    {
        std::unique_lock lock(state->mutex);
        for (;;)
        {
            if (state->changed.wait_for(lock, std::chrono::milliseconds(20), [&] { return state->done; }))
                break;
            if (stopping.load())
                throw runtime_detail::protocol_error("io_error", "the instance is shutting down");
            if (until != io::deadline::max() && io::clock::now() >= until)
                throw io::timeout_error("task timed out");
        }
        error = state->error;
    }
    if (error)
        std::rethrow_exception(error);
}

inline void check_fields(const json::object& body, std::initializer_list<const char*> allowed)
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
            throw runtime_detail::protocol_error("invalid_argument", "unknown field: " + entry.first);
    }
}

inline bool read_integer(const json::value& value, long long& out)
{
    if (!value.is_number())
        return false;
    try
    {
        out = value.as_long_long();
    }
    catch (const std::exception&)
    {
        return false;
    }
    return true;
}

inline json::array integers(std::initializer_list<long long> values)
{
    json::array result;
    for (const auto value : values)
        result.push_back(value);
    return result;
}
}
}

inline void runtime_visualizer::impl_t::start_probe()
{
    using namespace guiprobe;
    runtime_detail::server_options server_options;
    server_options.application = options_.application;
    server_options.allow_shutdown = options_.allow_shutdown;
    server_options.on_shutdown_request = [this] { request_stop(); };
    auto server = std::make_unique<runtime_detail::probe_server>(
        std::move(server_options),
        [this](const json::value& request, json::value& response, std::string& binary) {
            handle_request(request, response, binary);
        });
    server_ = std::move(server);
}

inline void runtime_visualizer::impl_t::handle_request(const json::value& request, json::value& response, std::string& binary)
{
    using namespace guiprobe;
    using namespace probe_detail;
    using runtime_detail::protocol_error;

    const auto& body = request.as_object();
    const std::string action = body.at("action").as_string();
    const auto read_field = [&](const char* name, long long& out) -> bool {
        const json::value* value = body.find_value(name);
        return value && read_integer(*value, out);
    };
    const auto timeout_error = [&](const std::vector<std::string>& unmet) {
        json::value details;
        details["frame_id"] = static_cast<unsigned long long>(frame_id_.load());
        details["last_applied_command_id"] = static_cast<unsigned long long>(applied_.load());
        details["client_size"] = json::array{width_.load(), height_.load()};
        json::array missing;
        for (const auto& name : unmet)
            missing.push_back(name);
        details["unmet"] = std::move(missing);
        return protocol_error("timeout", "waiting for the capture timed out", std::move(details));
    };

    if (action == "hello")
    {
        check_fields(body, {"v", "request_id", "action", "session_id"});
        response["surface"] = "main";
        response["application"] = options_.application;
        response["pid"] = static_cast<unsigned long long>(GetCurrentProcessId());
        response["transport"] = "named_pipe";
        response["client_size"] = json::array{width_.load(), height_.load()};
        response["scale"] = 1;
        response["last_applied_command_id"] = static_cast<unsigned long long>(applied_.load());
        json::array actions;
        actions.push_back("hello");
        actions.push_back("resize");
        if (inputs_.mouse_button)
            actions.push_back("click");
        actions.push_back("capture");
        if (options_.allow_shutdown)
            actions.push_back("shutdown");
        response["actions"] = std::move(actions);
        response["capabilities"] = json::array{mode_ == surface_mode::window ? "window" : "offscreen", "png", "binary_png"};
        return;
    }

    if (action == "resize")
    {
        check_fields(body, {"v", "request_id", "action", "session_id", "width", "height"});
        long long width = 0;
        long long height = 0;
        if (!read_field("width", width) || !read_field("height", height) || width < 1 || height < 1
            || width > 8192 || height > 8192 || width * height > 33'554'432)
            throw protocol_error("invalid_argument", "width and height must be integers within the supported range");
        if (applied_.load() >= (1ULL << 53) - 1)
            throw protocol_error("resource_limit", "command id space is exhausted");

        auto state = std::make_shared<completion>();
        render_queue_.post([this, state, width, height] {
            complete_with(state, [this, width, height] {
                resize_target(static_cast<int>(width), static_cast<int>(height));
            });
        });
        try
        {
            wait_for_completion(state, io::clock::now() + std::chrono::seconds(30), stopping_);
        }
        catch (const protocol_error&)
        {
            throw;
        }
        catch (const io::timeout_error&)
        {
            throw protocol_error("timeout", "resize timed out");
        }
        catch (const std::length_error&)
        {
            throw protocol_error("resource_limit", "the requested surface size is not supported");
        }
        catch (const std::exception&)
        {
            throw protocol_error("render_failed", "resizing the rendering surface failed");
        }

        if (window_mode_)
        {
            auto geometry_state = std::make_shared<completion>();
            event_queue_.post([this, geometry_state, width, height] {
                complete_with(geometry_state, [this, width, height] {
                    if (!window_)
                        return;
                    const rect area{0, 0, static_cast<int>(width), static_cast<int>(height)};
                    {
                        std::lock_guard lock(state_mutex_);
                        view_.width = static_cast<int>(width);
                        view_.height = static_cast<int>(height);
                        clip_ = area;
                        present_area_ = shown_ ? area : rect{};
                    }
                    window_->geometry(view_, clip_, shown_);
                });
            });
            try
            {
                wait_for_completion(geometry_state, io::clock::now() + std::chrono::seconds(30), stopping_);
            }
            catch (const protocol_error&)
            {
                throw;
            }
            catch (const io::timeout_error&)
            {
                throw protocol_error("timeout", "resize timed out");
            }
            catch (const std::exception&)
            {
                throw protocol_error("render_failed", "updating the window size failed");
            }
        }

        const auto command = applied_.fetch_add(1) + 1;
        request_redraw();
        response["command_id"] = static_cast<unsigned long long>(command);
        response["client_size"] = json::array{static_cast<int>(width), static_cast<int>(height)};
        return;
    }

    if (action == "click")
    {
        check_fields(body, {"v", "request_id", "action", "session_id", "x", "y"});
        if (!inputs_.mouse_button)
            throw protocol_error("unsupported_action", "the application did not register mouse input");
        long long x = 0;
        long long y = 0;
        if (!read_field("x", x) || !read_field("y", y) || x < 0 || y < 0 || x >= width_.load() || y >= height_.load())
            throw protocol_error("invalid_argument", "click coordinates are outside the surface");
        if (applied_.load() >= (1ULL << 53) - 1)
            throw protocol_error("resource_limit", "command id space is exhausted");

        auto input_state = std::make_shared<completion>();
        event_queue_.post([this, input_state, x, y] {
            complete_with(input_state, [this, x, y] {
                if (inputs_.cursor_pos)
                    inputs_.cursor_pos(static_cast<double>(x), static_cast<double>(y));
                inputs_.mouse_button(0, 1, static_cast<double>(x), static_cast<double>(y), 0);
                inputs_.mouse_button(0, 0, static_cast<double>(x), static_cast<double>(y), 0);
            });
        });
        try
        {
            wait_for_completion(input_state, io::clock::now() + std::chrono::seconds(30), stopping_);
        }
        catch (const protocol_error&)
        {
            throw;
        }
        catch (const io::timeout_error&)
        {
            throw protocol_error("timeout", "click timed out");
        }
        catch (const std::exception&)
        {
            throw protocol_error("render_failed", "the input handler failed");
        }

        struct hit_result
        {
            bool reported = false;
            std::string target;
        };
        auto outcome = std::make_shared<hit_result>();
        auto fence = std::make_shared<completion>();
        render_queue_.post([this, outcome, fence] {
            complete_with(fence, [this, outcome] {
                if (hit_)
                {
                    outcome->target = hit_();
                    outcome->reported = true;
                }
            });
        });
        try
        {
            wait_for_completion(fence, io::clock::now() + std::chrono::seconds(30), stopping_);
        }
        catch (const protocol_error&)
        {
            throw;
        }
        catch (const io::timeout_error&)
        {
            throw protocol_error("timeout", "click timed out");
        }
        catch (const std::exception&)
        {
            throw protocol_error("render_failed", "the click result callback failed");
        }

        const auto command = applied_.fetch_add(1) + 1;
        request_redraw();
        response["command_id"] = static_cast<unsigned long long>(command);
        response["hit_reported"] = outcome->reported;
        response["hit"] = !outcome->target.empty();
        response["target"] = outcome->target.empty() ? json::value(nullptr) : json::value(outcome->target);
        return;
    }

    if (action == "capture")
    {
        check_fields(body, {"v", "request_id", "action", "session_id", "surface", "after_command", "until", "timeout_ms"});
        if (body.contains("surface"))
        {
            const auto& surface = body.at("surface");
            if (!surface.is_string())
                throw protocol_error("invalid_argument", "surface must be a string");
            if (surface.as_string() != "main")
                throw protocol_error("unknown_surface", "only the main surface is available");
        }
        long long timeout_ms = 5000;
        if (body.contains("timeout_ms") && (!read_field("timeout_ms", timeout_ms) || timeout_ms < 1 || timeout_ms > 30000))
            throw protocol_error("invalid_argument", "timeout_ms must be between 1 and 30000");
        const auto deadline = io::clock::now() + std::chrono::milliseconds(timeout_ms);

        long long after_command = 0;
        const bool has_after = body.contains("after_command");
        if (has_after && (!read_field("after_command", after_command) || after_command < 0))
            throw protocol_error("invalid_argument", "after_command must be a non-negative integer");
        if (has_after && static_cast<unsigned long long>(after_command) > applied_.load())
            throw protocol_error("unknown_command", "after_command has not been applied");

        bool require_size = false;
        long long until_width = 0;
        long long until_height = 0;
        bool require_layout = false;
        bool layout_ready = false;
        if (body.contains("until"))
        {
            const auto& until_value = body.at("until");
            if (!until_value.is_object())
                throw protocol_error("invalid_argument", "until must be an object");
            const auto& until = until_value.as_object();
            check_fields(until, {"client_size", "layout_ready"});
            if (until.contains("client_size"))
            {
                const auto& size = until.at("client_size");
                if (!size.is_array() || size.as_array().size() != 2
                    || !read_integer(size.at(0), until_width) || !read_integer(size.at(1), until_height)
                    || until_width < 1 || until_height < 1)
                    throw protocol_error("invalid_argument", "until.client_size must be a pair of positive integers");
                require_size = true;
            }
            if (until.contains("layout_ready"))
            {
                const auto& flag = until.at("layout_ready");
                if (!flag.is_boolean())
                    throw protocol_error("invalid_argument", "until.layout_ready must be a boolean");
                require_layout = true;
                layout_ready = flag.as_boolean();
            }
        }

        std::vector<std::string> unmet;
        for (;;)
        {
            unmet.clear();
            if (require_size && (width_.load() != until_width || height_.load() != until_height))
                unmet.emplace_back("client_size");
            if (require_layout && !layout_ready)
                unmet.emplace_back("layout_ready");
            if (unmet.empty())
                break;
            if (stopping_.load())
                throw protocol_error("io_error", "the instance is shutting down");
            if (io::clock::now() >= deadline)
                throw timeout_error(unmet);
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
        }

        struct capture_data
        {
            std::uint64_t frame = 0;
            int width = 0;
            int height = 0;
            std::string png;
            json::value state;
        };
        auto data = std::make_shared<capture_data>();
        auto done = std::make_shared<completion>();
        render_queue_.post([this, data, done] {
            complete_with(done, [this, data] {
                if (stopping_.load())
                    throw protocol_error("io_error", "the instance is shutting down");
                try
                {
                    draw_frame();
                }
                catch (const std::length_error&)
                {
                    throw protocol_error("resource_limit", "the draw callback ran out of resources");
                }
                catch (...)
                {
                    throw protocol_error("render_failed", "the draw callback failed");
                }
                data->frame = frame_id_.load();
                data->width = target_.width;
                data->height = target_.height;
                data->state = json::value(json::object{});
                try
                {
                    if (snapshot_)
                    {
                        const auto parsed = json::parse(snapshot_());
                        if (!parsed || !parsed->is_object())
                            throw std::runtime_error("the probe state callback must return a JSON object");
                        data->state = *parsed;
                    }
                    const auto pixels = surface_->read_rgba();
                    const auto encoded = encode_png(pixels, data->width, data->height);
                    data->png.assign(reinterpret_cast<const char*>(encoded.data()), encoded.size());
                }
                catch (const std::length_error&)
                {
                    throw protocol_error("resource_limit", "capturing the frame ran out of memory");
                }
                catch (...)
                {
                    throw protocol_error("capture_failed", "reading back or encoding the frame failed");
                }
                try
                {
                    present();
                }
                catch (...)
                {
                    throw protocol_error("render_failed", "the frame ready callback failed");
                }
            });
        });
        try
        {
            wait_for_completion(done, deadline, stopping_);
        }
        catch (const protocol_error&)
        {
            throw;
        }
        catch (const io::timeout_error&)
        {
            throw timeout_error({"capture"});
        }
        catch (const std::exception&)
        {
            throw protocol_error("capture_failed", "capturing the frame failed");
        }

        response["surface"] = "main";
        response["frame_id"] = static_cast<unsigned long long>(data->frame);
        response["last_applied_command_id"] = static_cast<unsigned long long>(applied_.load());
        response["snapshot_id"] = "snap_" + std::to_string(data->frame);
        response["client_size"] = json::array{data->width, data->height};
        response["layout_ready"] = true;
        response["state"] = data->state;
        json::value image;
        image["transfer"] = "binary";
        image["format"] = "png";
        image["width"] = data->width;
        image["height"] = data->height;
        image["size"] = static_cast<unsigned long long>(data->png.size());
        response["image"] = std::move(image);
        binary = std::move(data->png);
        return;
    }

    if (action == "shutdown")
    {
        check_fields(body, {"v", "request_id", "action", "session_id"});
        if (!options_.allow_shutdown)
            throw protocol_error("unsupported_action", "shutdown is not enabled on this instance");
        return;
    }

    throw protocol_error("unknown_action", "unsupported action: " + action);
}
