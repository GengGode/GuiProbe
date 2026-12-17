#include "check.h"

#include <guiprobe/capture/png.h>
#include <guiprobe/client.h>
#include <guiprobe/runtime_visualizer.h>
#include <guiprobe/transport/registry.h>

#include <glad/glad.h>

#include <atomic>
#include <chrono>
#include <cstdint>
#include <iostream>
#include <string>
#include <vector>

namespace
{
constexpr int toggle_width = 96;
constexpr int toggle_height = 48;
constexpr int toggle_margin = 16;

bool inside_toggle(int width, double x, double y)
{
    const double left = width - toggle_width - toggle_margin;
    return x >= left && x < left + toggle_width && y >= toggle_margin && y < toggle_margin + toggle_height;
}

bool response_ok(const json::value& value)
{
    return value.is_object() && value.contains("ok") && value.at("ok").is_boolean() && value.at("ok").as_boolean();
}

std::string response_error(const json::value& value)
{
    if (!value.is_object() || !value.contains("error") || !value.at("error").is_object())
        return {};
    const auto& error = value.at("error");
    return error.contains("code") && error.at("code").is_string() ? error.at("code").as_string() : std::string{};
}

int pixel(const std::vector<std::uint8_t>& rgba, int width, int x, int y, int channel)
{
    return rgba[(static_cast<std::size_t>(y) * static_cast<std::size_t>(width) + static_cast<std::size_t>(x)) * 4 + channel];
}
}

int main()
{
    guiprobe::runtime_visualizer visualizer;
    std::atomic<int> width{0};
    std::atomic<int> height{0};
    std::atomic<bool> toggle{false};
    std::atomic<bool> last_hit{false};

    visualizer.register_resize([&](int new_width, int new_height) {
        width.store(new_width);
        height.store(new_height);
    });
    visualizer.register_render([&](const guiprobe::runtime_visualizer::frame_target& target) {
        glBindFramebuffer(GL_FRAMEBUFFER, target.framebuffer);
        glViewport(0, 0, target.width, target.height);
        const bool on = toggle.load();
        glClearColor((on ? 32.0f : 192.0f) / 255.0f, (on ? 192.0f : 48.0f) / 255.0f, (on ? 80.0f : 32.0f) / 255.0f, 1.0f);
        glDisable(GL_SCISSOR_TEST);
        glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
        glEnable(GL_SCISSOR_TEST);
        glScissor(0, target.height - 8, 8, 8);
        glClearColor(1.0f, 1.0f, 1.0f, 1.0f);
        glClear(GL_COLOR_BUFFER_BIT);
        glDisable(GL_SCISSOR_TEST);
    });
    visualizer.register_mouse_button([&](int button, int action, double x, double y, int) {
        if (button != 0 || action != 0)
            return;
        const bool hit = inside_toggle(width.load(), x, y);
        last_hit.store(hit);
        if (hit)
        {
            toggle.store(!toggle.load());
            visualizer.enqueue_render([] {});
        }
    });
    visualizer.register_probe_state([&] {
        json::value state;
        state["toggle"] = toggle.load();
        state["width"] = width.load();
        state["height"] = height.load();
        return state.to_string();
    });
    visualizer.register_click_result([&] {
        return last_hit.load() ? std::string("main/toggle") : std::string{};
    });

    try
    {
        visualizer.enable_probe({.application = "GuiProbeTestApp", .allow_shutdown = true});
        CHECK(visualizer.initialize_offscreen(320, 240));
        CHECK(visualizer.wait_ready(std::chrono::seconds(10)));
        visualizer.rethrow_if_failed();

        std::string session_id;
        for (const auto& item : guiprobe::registry::list_instances())
        {
            if (item.application == "GuiProbeTestApp" && item.pid == GetCurrentProcessId())
                session_id = item.session_id;
        }
        CHECK(!session_id.empty());

        guiprobe::client client;
        client.connect(session_id);

        const auto hello = client.hello();
        CHECK(response_ok(hello));
        CHECK(hello.at("surface").as_string() == "main");
        CHECK(hello.at("client_size").at(0).as_integer() == 320);
        CHECK(hello.at("client_size").at(1).as_integer() == 240);
        CHECK(hello.at("actions").contains(0) && hello.at("actions").at(0).as_string() == "hello");
        bool has_click = false;
        bool has_shutdown = false;
        for (const auto& action : hello.at("actions").as_array())
        {
            has_click |= action.as_string() == "click";
            has_shutdown |= action.as_string() == "shutdown";
        }
        CHECK(has_click && has_shutdown);

        auto first = client.capture();
        CHECK(response_ok(first.json));
        CHECK(first.json.at("frame_id").as_integer() >= 1);
        CHECK(first.json.at("last_applied_command_id").as_integer() == 0);
        CHECK(first.json.at("state").at("toggle").as_boolean() == false);
        CHECK(first.json.at("image").at("size").as_integer() == static_cast<int>(first.binary.size()));
        auto pixels = guiprobe::decode_png(first.binary, 320, 240);
        CHECK(pixel(pixels, 320, 0, 0, 0) >= 254 && pixel(pixels, 320, 0, 0, 1) >= 254 && pixel(pixels, 320, 0, 0, 2) >= 254);
        CHECK(pixel(pixels, 320, 319, 239, 0) >= 190 && pixel(pixels, 320, 319, 239, 1) <= 50);

        const auto click = client.click(320 - toggle_width - toggle_margin + toggle_width / 2, toggle_margin + toggle_height / 2);
        CHECK(response_ok(click));
        CHECK(click.at("command_id").as_integer() == 1);
        CHECK(click.at("hit_reported").as_boolean());
        CHECK(click.at("hit").as_boolean());
        CHECK(click.at("target").as_string() == "main/toggle");

        json::value capture_fields;
        capture_fields["after_command"] = 1;
        auto second = client.capture(capture_fields);
        CHECK(response_ok(second.json));
        CHECK(second.json.at("last_applied_command_id").as_integer() == 1);
        CHECK(second.json.at("state").at("toggle").as_boolean());
        CHECK(second.json.at("frame_id").as_integer() > first.json.at("frame_id").as_integer());
        pixels = guiprobe::decode_png(second.binary, 320, 240);
        CHECK(pixel(pixels, 320, 319, 239, 0) <= 40 && pixel(pixels, 320, 319, 239, 1) >= 185);

        const auto resize = client.resize(200, 150);
        CHECK(response_ok(resize));
        CHECK(resize.at("command_id").as_integer() == 2);
        CHECK(resize.at("client_size").at(0).as_integer() == 200);
        CHECK(resize.at("client_size").at(1).as_integer() == 150);

        const auto invalid = client.click(256, 40);
        CHECK(!response_ok(invalid));
        CHECK(response_error(invalid) == "invalid_argument");

        const auto resize_click = client.click(200 - toggle_width - toggle_margin + toggle_width / 2, toggle_margin + toggle_height / 2);
        CHECK(response_ok(resize_click));
        CHECK(resize_click.at("command_id").as_integer() == 3);
        CHECK(resize_click.at("hit").as_boolean());

        json::value expected;
        expected["after_command"] = 3;
        expected["until"] = json::object{{"client_size", json::array{200, 150}}, {"layout_ready", true}};
        auto third = client.capture(expected);
        CHECK(response_ok(third.json));
        CHECK(third.json.at("client_size").at(0).as_integer() == 200);
        CHECK(third.json.at("state").at("toggle").as_boolean() == false);
        pixels = guiprobe::decode_png(third.binary, 200, 150);
        CHECK(pixel(pixels, 200, 0, 0, 0) >= 254);
        CHECK(pixel(pixels, 200, 199, 149, 0) >= 190);

        const auto second_click = client.click(200 - toggle_width - toggle_margin + toggle_width / 2, toggle_margin + toggle_height / 2);
        CHECK(response_ok(second_click));
        CHECK(second_click.at("command_id").as_integer() == 4);
        json::value after_four;
        after_four["after_command"] = 4;
        auto fourth = client.capture(after_four);
        CHECK(response_ok(fourth.json));
        CHECK(fourth.json.at("state").at("toggle").as_boolean());
        pixels = guiprobe::decode_png(fourth.binary, 200, 150);
        CHECK(pixel(pixels, 200, 199, 149, 0) <= 40 && pixel(pixels, 200, 199, 149, 1) >= 185);

        json::value future;
        future["after_command"] = 5;
        auto unknown = client.capture(future);
        CHECK(!response_ok(unknown.json));
        CHECK(response_error(unknown.json) == "unknown_command");

        json::value unmet;
        unmet["timeout_ms"] = 150;
        unmet["until"] = json::object{{"client_size", json::array{201, 150}}};
        auto timed_out = client.capture(unmet);
        CHECK(!response_ok(timed_out.json));
        CHECK(response_error(timed_out.json) == "timeout");
        CHECK(timed_out.json.at("error").at("details").at("client_size").at(0).as_integer() == 200);

        auto after_timeout = client.capture();
        CHECK(response_ok(after_timeout.json));
        CHECK(after_timeout.json.at("last_applied_command_id").as_integer() == 4);

        const auto shutdown = client.shutdown();
        CHECK(response_ok(shutdown));
        visualizer.wait_exit();
        CHECK(!visualizer.failure());
        std::cout << "persistent checks passed\n";
    }
    catch (const std::exception& error)
    {
        if (std::string(error.what()).find("GL_UNAVAILABLE") != std::string::npos)
        {
            std::cerr << "OpenGL unavailable: " << error.what() << '\n';
            return 77;
        }
        std::cerr << "persistent test failed: " << error.what() << '\n';
        return 1;
    }
    return 0;
}
