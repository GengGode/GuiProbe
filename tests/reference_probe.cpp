#include "check.h"
#include "reference_runtime/runtime_visualizer.h"

#include <guiprobe/capture/png.h>
#include <guiprobe/client.h>
#include <guiprobe/transport/registry.h>

#include <glad/glad.h>

#include <atomic>
#include <chrono>
#include <cstdint>
#include <iostream>
#include <memory>
#include <string>
#include <thread>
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

std::string find_session(const char* application)
{
    for (const auto& item : guiprobe::registry::list_instances())
    {
        if (item.application == application && item.pid == GetCurrentProcessId())
            return item.session_id;
    }
    return {};
}

HWND create_host_window()
{
    static const bool registered = [] {
        WNDCLASSW wc{};
        wc.lpfnWndProc = DefWindowProcW;
        wc.hInstance = GetModuleHandleW(nullptr);
        wc.lpszClassName = L"RvReferenceProbeHost";
        return RegisterClassW(&wc) != 0;
    }();
    if (!registered)
        throw std::runtime_error("RegisterClassW failed");
    return CreateWindowExW(0, L"RvReferenceProbeHost", L"RvReferenceProbeHost", WS_OVERLAPPEDWINDOW, 0, 0, 64, 64,
                           nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
}

struct host_gl
{
    HWND window = nullptr;
    HDC dc = nullptr;
    HGLRC context = nullptr;

    bool create()
    {
        window = create_host_window();
        if (!window)
            return false;
        dc = GetDC(window);
        if (!dc)
            return false;
        PIXELFORMATDESCRIPTOR format{};
        format.nSize = sizeof(format);
        format.nVersion = 1;
        format.dwFlags = PFD_DRAW_TO_WINDOW | PFD_SUPPORT_OPENGL | PFD_DOUBLEBUFFER;
        format.iPixelType = PFD_TYPE_RGBA;
        format.cColorBits = 32;
        format.cAlphaBits = 8;
        format.cDepthBits = 24;
        const int pixel_format = ChoosePixelFormat(dc, &format);
        if (pixel_format == 0 || !SetPixelFormat(dc, pixel_format, &format))
            return false;
        HGLRC temporary = wglCreateContext(dc);
        if (!temporary)
            return false;
        if (!wglMakeCurrent(dc, temporary))
        {
            wglDeleteContext(temporary);
            return false;
        }
        using create_fn = HGLRC(WINAPI*)(HDC, HGLRC, const int*);
        const auto create = reinterpret_cast<create_fn>(wglGetProcAddress("wglCreateContextAttribsARB"));
        HGLRC core = nullptr;
        if (create)
        {
            const int attributes[] = { 0x2091, 4, 0x2092, 3, 0x9126, 1, 0 };
            core = create(dc, nullptr, attributes);
        }
        if (core)
        {
            wglMakeCurrent(nullptr, nullptr);
            wglDeleteContext(temporary);
            context = core;
            if (!wglMakeCurrent(dc, context))
                return false;
        }
        else
            context = temporary;
        return true;
    }

    void destroy()
    {
        if (context)
        {
            wglMakeCurrent(nullptr, nullptr);
            wglDeleteContext(context);
            context = nullptr;
        }
        if (dc && window)
        {
            ReleaseDC(window, dc);
            dc = nullptr;
        }
        if (window)
        {
            DestroyWindow(window);
            window = nullptr;
        }
    }

    ~host_gl() { destroy(); }
};
}

int run(const std::string& mode)
{
    const bool use_window = mode == "window";
    const bool use_texture = mode == "texture";
    std::unique_ptr<host_gl> host;
    if (use_texture)
    {
        host = std::make_unique<host_gl>();
        CHECK(host->create());
    }
    runtime_visualizer visualizer;
    std::atomic<int> width{ 0 };
    std::atomic<int> height{ 0 };
    std::atomic<bool> toggle{ false };
    std::atomic<bool> last_hit{ false };

    visualizer.register_resize([&](int new_width, int new_height) {
        width.store(new_width);
        height.store(new_height);
    });
    visualizer.register_render([&](const runtime_visualizer::frame_target& target) {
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
    visualizer.register_click_result([&] { return last_hit.load() ? std::string("main/toggle") : std::string{}; });

    visualizer.enable_probe({ .application = "ReferenceProbeTestApp", .allow_shutdown = true });
    visualizer.set_rect(0, 0, 320, 240);
    const auto surface_mode = use_texture    ? runtime_visualizer::surface_mode::texture
                              : use_window   ? runtime_visualizer::surface_mode::window
                                             : runtime_visualizer::surface_mode::offscreen;
    CHECK(visualizer.initialize(surface_mode, true));

    std::string session_id;
    for (int attempt = 0; attempt < 200 && session_id.empty(); ++attempt)
    {
        session_id = find_session("ReferenceProbeTestApp");
        if (session_id.empty())
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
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

    auto first = client.capture();
    CHECK(response_ok(first.json));
    CHECK(first.json.at("visible").as_boolean());
    CHECK(first.json.at("updated").as_boolean());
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
    expected["until"] = json::object{ { "client_size", json::array{ 200, 150 } }, { "layout_ready", true } };
    auto third = client.capture(expected);
    CHECK(response_ok(third.json));
    CHECK(third.json.at("client_size").at(0).as_integer() == 200);
    CHECK(third.json.at("state").at("toggle").as_boolean() == false);
    pixels = guiprobe::decode_png(third.binary, 200, 150);
    CHECK(pixel(pixels, 200, 0, 0, 0) >= 254);
    CHECK(pixel(pixels, 200, 199, 149, 0) >= 190);

    json::value future;
    future["after_command"] = 5;
    auto unknown = client.capture(future);
    CHECK(!response_ok(unknown.json));
    CHECK(response_error(unknown.json) == "unknown_command");

    json::value unmet;
    unmet["timeout_ms"] = 150;
    unmet["until"] = json::object{ { "client_size", json::array{ 201, 150 } } };
    auto timed_out = client.capture(unmet);
    CHECK(!response_ok(timed_out.json));
    CHECK(response_error(timed_out.json) == "timeout");
    CHECK(timed_out.json.at("error").at("details").at("client_size").at(0).as_integer() == 200);

    auto after_timeout = client.capture();
    CHECK(response_ok(after_timeout.json));
    CHECK(after_timeout.json.at("last_applied_command_id").as_integer() == 3);

    const auto shutdown = client.shutdown();
    CHECK(response_ok(shutdown));
    visualizer.wait_exit();
    CHECK(!visualizer.running());
    std::cout << "reference probe checks passed\n";
    return 0;
}

int run_hidden()
{
    runtime_visualizer visualizer;
    std::atomic<int> frames{ 0 };
    std::atomic<int> states{ 0 };
    visualizer.register_render([](const runtime_visualizer::frame_target& target) {
        glBindFramebuffer(GL_FRAMEBUFFER, target.framebuffer);
        glViewport(0, 0, target.width, target.height);
        glDisable(GL_SCISSOR_TEST);
        glClearColor(0.25f, 0.5f, 0.75f, 1.0f);
        glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
    });
    visualizer.register_frame_ready([&] { frames.fetch_add(1); });
    visualizer.register_probe_state([&] {
        states.fetch_add(1);
        json::value state;
        state["hidden_test"] = true;
        return state.to_string();
    });

    visualizer.enable_probe({ .application = "ReferenceProbeHiddenTestApp", .allow_shutdown = true });
    visualizer.set_rect(0, 0, 96, 64);
    visualizer.set_visible(false);
    CHECK(visualizer.initialize(runtime_visualizer::surface_mode::offscreen, true));

    std::string session_id;
    for (int attempt = 0; attempt < 200 && session_id.empty(); ++attempt)
    {
        session_id = find_session("ReferenceProbeHiddenTestApp");
        if (session_id.empty())
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    CHECK(!session_id.empty());

    guiprobe::client client;
    client.connect(session_id);
    const auto hello = client.hello();
    CHECK(response_ok(hello));
    CHECK(hello.at("client_size").at(0).as_integer() == 96);
    CHECK(hello.at("client_size").at(1).as_integer() == 64);

    auto hidden = client.capture();
    CHECK(response_ok(hidden.json));
    CHECK(hidden.json.at("visible").is_boolean() && !hidden.json.at("visible").as_boolean());
    CHECK(hidden.json.at("updated").is_boolean() && !hidden.json.at("updated").as_boolean());
    CHECK(hidden.json.at("image").is_null());
    CHECK(hidden.json.at("snapshot_id").is_null());
    CHECK(hidden.binary.empty());
    CHECK(hidden.json.at("frame_id").as_integer() == 0);
    CHECK(frames.load() == 0);
    CHECK(states.load() == 0);

    visualizer.set_visible(true);
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
    while (frames.load() == 0 && std::chrono::steady_clock::now() < deadline)
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    CHECK(frames.load() > 0);

    auto visible = client.capture();
    CHECK(response_ok(visible.json));
    CHECK(visible.json.at("visible").as_boolean());
    CHECK(visible.json.at("updated").as_boolean());
    CHECK(visible.json.at("image").is_object());
    CHECK(visible.json.at("frame_id").as_integer() > hidden.json.at("frame_id").as_integer());
    CHECK(states.load() > 0);
    auto pixels = guiprobe::decode_png(visible.binary, 96, 64);
    CHECK(pixel(pixels, 96, 0, 0, 0) >= 60 && pixel(pixels, 96, 0, 0, 0) <= 68);
    CHECK(pixel(pixels, 96, 0, 0, 1) >= 125 && pixel(pixels, 96, 0, 0, 1) <= 132);
    CHECK(pixel(pixels, 96, 0, 0, 2) >= 188 && pixel(pixels, 96, 0, 0, 2) <= 195);

    const auto shutdown = client.shutdown();
    CHECK(response_ok(shutdown));
    visualizer.wait_exit();
    CHECK(!visualizer.running());
    std::cout << "reference hidden probe checks passed\n";
    return 0;
}

int run_isolation()
{
    runtime_visualizer visualizer;
    std::atomic<bool> fail_state{ false };
    std::atomic<bool> fail_click{ false };
    visualizer.register_render([](const runtime_visualizer::frame_target& target) {
        glBindFramebuffer(GL_FRAMEBUFFER, target.framebuffer);
        glViewport(0, 0, target.width, target.height);
        glDisable(GL_SCISSOR_TEST);
        glClearColor(0.1f, 0.2f, 0.3f, 1.0f);
        glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
    });
    visualizer.register_mouse_button([](int, int, double, double, int) {});
    visualizer.register_probe_state([&] {
        if (fail_state.load())
            throw std::runtime_error("state failure");
        json::value state;
        state["ok"] = true;
        return state.to_string();
    });
    visualizer.register_click_result([&] {
        if (fail_click.load())
            throw std::runtime_error("click failure");
        return std::string("main/target");
    });

    visualizer.enable_probe({ .application = "ReferenceProbeIsolationTestApp", .allow_shutdown = true });
    visualizer.set_rect(0, 0, 64, 48);
    CHECK(visualizer.initialize(runtime_visualizer::surface_mode::offscreen, true));

    std::string session_id;
    for (int attempt = 0; attempt < 200 && session_id.empty(); ++attempt)
    {
        session_id = find_session("ReferenceProbeIsolationTestApp");
        if (session_id.empty())
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    CHECK(!session_id.empty());

    guiprobe::client client;
    client.connect(session_id);

    fail_state.store(true);
    const auto bad_capture = client.capture();
    CHECK(!response_ok(bad_capture.json));
    CHECK(response_error(bad_capture.json) == "capture_failed");
    CHECK(visualizer.running());

    fail_state.store(false);
    const auto good_capture = client.capture();
    CHECK(response_ok(good_capture.json));
    CHECK(good_capture.json.at("updated").as_boolean());

    fail_click.store(true);
    const auto bad_click = client.click(1, 1);
    CHECK(!response_ok(bad_click));
    CHECK(response_error(bad_click) == "render_failed");
    CHECK(visualizer.running());

    fail_click.store(false);
    const auto good_click = client.click(1, 1);
    CHECK(response_ok(good_click));

    const auto shutdown = client.shutdown();
    CHECK(response_ok(shutdown));
    visualizer.wait_exit();
    CHECK(!visualizer.running());
    std::cout << "reference probe isolation checks passed\n";
    return 0;
}

int main(int argc, char** argv)
{
    try
    {
        const std::string mode = argc > 1 ? argv[1] : "offscreen";
        if (mode == "hidden")
            return run_hidden();
        if (mode == "isolation")
            return run_isolation();
        if (mode != "offscreen" && mode != "window" && mode != "texture")
        {
            std::cerr << "usage: reference_probe_test [offscreen|window|texture|hidden|isolation]\n";
            return 2;
        }
        return run(mode);
    }
    catch (const std::exception& error)
    {
        std::cerr << "reference probe test failed: " << error.what() << '\n';
        return 1;
    }
}
