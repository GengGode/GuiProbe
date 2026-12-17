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
LRESULT CALLBACK host_proc(HWND window, UINT message, WPARAM wp, LPARAM lp)
{
    return DefWindowProcW(window, message, wp, lp);
}
}

int main()
{
    WNDCLASSW wc{};
    wc.lpfnWndProc = host_proc;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.lpszClassName = L"GuiProbeEmbeddedHost";
    if (!RegisterClassW(&wc))
    {
        std::cerr << "embedded test: failed to register host class\n";
        return 1;
    }
    HWND host = CreateWindowExW(0, wc.lpszClassName, L"", WS_OVERLAPPEDWINDOW, 0, 0, 200, 150, nullptr, nullptr, wc.hInstance, nullptr);
    if (!host)
    {
        std::cerr << "embedded test: failed to create host window\n";
        return 1;
    }

    runtime_visualizer visualizer;
    std::atomic<bool> toggle{false};
    std::atomic<bool> hit{false};
    std::atomic<int> rendered_width{0};
    visualizer.register_render([&](const runtime_visualizer::frame_target& target) {
        rendered_width.store(target.width);
        glBindFramebuffer(GL_FRAMEBUFFER, target.framebuffer);
        glViewport(0, 0, target.width, target.height);
        glDisable(GL_SCISSOR_TEST);
        if (toggle.load())
            glClearColor(0.0f, 1.0f, 0.0f, 1.0f);
        else
            glClearColor(1.0f, 0.0f, 0.0f, 1.0f);
        glClear(GL_COLOR_BUFFER_BIT);
    });
    visualizer.register_mouse_button([&](int button, int action, double x, double y, int) {
        if (button != 0 || action != 0)
            return;
        const bool inside = x >= 0 && x < 32 && y >= 0 && y < 32;
        hit.store(inside);
        if (inside)
            toggle.store(!toggle.load());
    });
#if GUIPROBE_ENABLE
    visualizer.register_probe_state([&] {
        json::value state;
        state["toggle"] = toggle.load();
        return state.to_string();
    });
    visualizer.register_click_result([&] { return hit.load() ? std::string("main/box") : std::string{}; });
#endif

    try
    {
        visualizer.enable_probe({.application = "GuiProbeEmbedded", .allow_shutdown = true});
        visualizer.set_parent_window(host);
        visualizer.set_rect(0, 0, 96, 64);
        visualizer.set_visible(false);
        CHECK(visualizer.initialize(runtime_visualizer::surface_mode::window, true));

        std::string session_id;
        for (const auto& item : guiprobe::registry::list_instances())
        {
            if (item.application == "GuiProbeEmbedded" && item.pid == GetCurrentProcessId())
                session_id = item.session_id;
        }
        CHECK(!session_id.empty());
        guiprobe::client client;
        client.connect(session_id);
        const auto hello = client.hello();
        CHECK(hello.at("ok").as_boolean());
        CHECK(hello.at("actions").contains(0));

        auto captured = client.capture();
        CHECK(captured.json.at("ok").as_boolean());
        CHECK(captured.json.at("client_size").at(0).as_integer() == 96);
        CHECK(captured.json.at("client_size").at(1).as_integer() == 64);
        CHECK(captured.json.at("frame_id").as_integer() >= 2);
        auto pixels = guiprobe::decode_png(captured.binary, 96, 64);
        CHECK(pixels[0] == 255 && pixels[1] == 0 && pixels[2] == 0 && pixels[3] == 255);
        CHECK(rendered_width.load() == 96);

        const auto click = client.click(16, 16);
        CHECK(click.at("ok").as_boolean());
        CHECK(click.at("hit").as_boolean());
        CHECK(click.at("target").as_string() == "main/box");
        captured = client.capture();
        CHECK(captured.json.at("state").at("toggle").as_boolean());
        pixels = guiprobe::decode_png(captured.binary, 96, 64);
        CHECK(pixels[0] == 0 && pixels[1] == 255 && pixels[2] == 0 && pixels[3] == 255);

        const auto resized = client.resize(80, 50);
        CHECK(resized.at("ok").as_boolean());
        captured = client.capture();
        CHECK(captured.json.at("ok").as_boolean());
        CHECK(captured.json.at("client_size").at(0).as_integer() == 80);
        CHECK(captured.json.at("client_size").at(1).as_integer() == 50);
        CHECK(rendered_width.load() == 80);

        const auto shutdown = client.shutdown();
        CHECK(shutdown.at("ok").as_boolean());
        visualizer.wait_exit();
        CHECK(!visualizer.running());
        visualizer.destroy();
        DestroyWindow(host);
        UnregisterClassW(wc.lpszClassName, wc.hInstance);
        std::cout << "embedded checks passed\n";
    }
    catch (const std::exception& error)
    {
        DestroyWindow(host);
        if (std::string(error.what()).find("GL_UNAVAILABLE") != std::string::npos)
            return 77;
        std::cerr << "embedded test failed: " << error.what() << '\n';
        return 1;
    }
    return 0;
}
