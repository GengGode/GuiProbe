#include "reference_runtime/runtime_visualizer.h"

#include <windows.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

namespace
{
using namespace std::chrono_literals;

void require(bool condition, const char* expression, int line)
{
    if (!condition)
        throw std::runtime_error("require failed at line " + std::to_string(line) + ": " + expression);
}

#define REQUIRE(condition) require((condition), #condition, __LINE__)

template <typename predicate>
bool wait_until(predicate&& condition, std::chrono::milliseconds timeout = 8000ms)
{
    const auto deadline = std::chrono::steady_clock::now() + timeout;
    for (;;)
    {
        if (condition())
            return true;
        if (std::chrono::steady_clock::now() >= deadline)
            return condition();
        std::this_thread::sleep_for(5ms);
    }
}

bool wait_until_frame_quiet(const std::atomic<int>& frames, std::chrono::milliseconds quiet = 300ms,
                            std::chrono::milliseconds timeout = 5000ms)
{
    const auto deadline = std::chrono::steady_clock::now() + timeout;
    int last = frames.load();
    auto stable_since = std::chrono::steady_clock::now();
    while (std::chrono::steady_clock::now() < deadline)
    {
        std::this_thread::sleep_for(5ms);
        const int current = frames.load();
        const auto now = std::chrono::steady_clock::now();
        if (current != last)
        {
            last = current;
            stable_since = now;
        }
        else if (now - stable_since >= quiet)
        {
            return true;
        }
    }
    return false;
}

struct host_window_handle
{
    HWND value = nullptr;

    ~host_window_handle()
    {
        if (value != nullptr)
            DestroyWindow(value);
    }
};

HWND create_host_window(bool visible)
{
    static bool registered = false;
    static constexpr wchar_t class_name[] = L"RvReferenceTestHost";
    const HINSTANCE instance = GetModuleHandleW(nullptr);
    if (!registered)
    {
        WNDCLASSW wc{};
        wc.lpfnWndProc = DefWindowProcW;
        wc.hInstance = instance;
        wc.lpszClassName = class_name;
        if (!RegisterClassW(&wc))
            throw std::runtime_error("RegisterClassW failed: " + std::to_string(GetLastError()));
        registered = true;
    }
    HWND window = CreateWindowExW(0, class_name, L"RvReferenceTestHost", WS_OVERLAPPEDWINDOW, 0, 0, 400, 300, nullptr,
                                  nullptr, instance, nullptr);
    if (window == nullptr)
        throw std::runtime_error("CreateWindowExW failed: " + std::to_string(GetLastError()));
    if (visible)
        ShowWindow(window, SW_SHOWNOACTIVATE);
    return window;
}

struct host_gl
{
    HWND window = nullptr;
    HDC dc = nullptr;
    HGLRC context = nullptr;

    bool create()
    {
        window = create_host_window(false);
        dc = GetDC(window);
        if (dc == nullptr)
            return false;
        PIXELFORMATDESCRIPTOR pfd{};
        pfd.nSize = sizeof(pfd);
        pfd.nVersion = 1;
        pfd.dwFlags = PFD_DRAW_TO_WINDOW | PFD_SUPPORT_OPENGL | PFD_DOUBLEBUFFER;
        pfd.iPixelType = PFD_TYPE_RGBA;
        pfd.cColorBits = 32;
        pfd.cAlphaBits = 8;
        pfd.cDepthBits = 24;
        const int format = ChoosePixelFormat(dc, &pfd);
        if (format == 0 || !SetPixelFormat(dc, format, &pfd))
            return false;
        HGLRC temporary = wglCreateContext(dc);
        if (temporary == nullptr)
            return false;
        if (!wglMakeCurrent(dc, temporary))
        {
            wglDeleteContext(temporary);
            return false;
        }
        using create_fn = HGLRC(WINAPI*)(HDC, HGLRC, const int*);
        const auto create = reinterpret_cast<create_fn>(wglGetProcAddress("wglCreateContextAttribsARB"));
        HGLRC core = nullptr;
        if (create != nullptr)
        {
            const int attributes[] = {0x2091, 4, 0x2092, 3, 0x9126, 1, 0};
            core = create(dc, nullptr, attributes);
        }
        if (core != nullptr)
        {
            wglMakeCurrent(nullptr, nullptr);
            wglDeleteContext(temporary);
            context = core;
            if (!wglMakeCurrent(dc, context))
                return false;
        }
        else
        {
            context = temporary;
        }
        return true;
    }

    void destroy()
    {
        if (context != nullptr)
        {
            wglMakeCurrent(nullptr, nullptr);
            wglDeleteContext(context);
            context = nullptr;
        }
        if (dc != nullptr && window != nullptr)
        {
            ReleaseDC(window, dc);
            dc = nullptr;
        }
        if (window != nullptr)
        {
            DestroyWindow(window);
            window = nullptr;
        }
    }

    ~host_gl() { destroy(); }
};

struct color
{
    float r = 0.0f;
    float g = 0.0f;
    float b = 0.0f;
};

int channel(float value)
{
    return static_cast<int>(std::clamp(value, 0.0f, 1.0f) * 255.0f + 0.5f);
}

void check_texture(const char* stage, unsigned int texture, int width, int height, color expected)
{
    REQUIRE(texture != 0);
    REQUIRE(width > 0 && height > 0);
    glBindTexture(GL_TEXTURE_2D, texture);
    std::vector<unsigned char> pixels(static_cast<std::size_t>(width) * static_cast<std::size_t>(height) * 4, 0);
    glGetTexImage(GL_TEXTURE_2D, 0, GL_RGBA, GL_UNSIGNED_BYTE, pixels.data());
    glBindTexture(GL_TEXTURE_2D, 0);

    const int want_r = channel(expected.r);
    const int want_g = channel(expected.g);
    const int want_b = channel(expected.b);
    const auto check_pixel = [&](std::size_t pixel_index) {
        const auto base = pixel_index * 4;
        const int got_r = pixels[base];
        const int got_g = pixels[base + 1];
        const int got_b = pixels[base + 2];
        const int got_a = pixels[base + 3];
        if (std::abs(got_r - want_r) > 4 || std::abs(got_g - want_g) > 4 || std::abs(got_b - want_b) > 4
            || std::abs(got_a - 255) > 1)
        {
            std::fprintf(stderr,
                         "texture mismatch [%s] size=%dx%d pixel=%zu expect=(%d,%d,%d,255) got=(%d,%d,%d,%d)\n",
                         stage, width, height, pixel_index, want_r, want_g, want_b, got_r, got_g, got_b, got_a);
        }
        REQUIRE(std::abs(static_cast<int>(pixels[base]) - want_r) <= 4);
        REQUIRE(std::abs(static_cast<int>(pixels[base + 1]) - want_g) <= 4);
        REQUIRE(std::abs(static_cast<int>(pixels[base + 2]) - want_b) <= 4);
        REQUIRE(std::abs(static_cast<int>(pixels[base + 3]) - 255) <= 1);
    };
    check_pixel(0);
    check_pixel(static_cast<std::size_t>(width) * static_cast<std::size_t>(height) - 1);
}

bool acquire_frame(std::uint64_t* slot, unsigned int& texture, int& width, int& height)
{
    return runtime_visualizer::frame_slot::acquire(slot, texture, width, height);
}

struct frame_lease
{
    std::uint64_t* slot = nullptr;
    bool held = false;

    explicit frame_lease(std::uint64_t* value) : slot(value) {}
    frame_lease(const frame_lease&) = delete;
    frame_lease& operator=(const frame_lease&) = delete;
    ~frame_lease() { release(); }

    void release()
    {
        if (held)
        {
            runtime_visualizer::frame_slot::release(slot);
            held = false;
        }
    }
};

void test_window()
{
    runtime_visualizer rv;
    std::atomic<int> init_calls{0};
    std::atomic<int> frame_calls{0};
    std::atomic<int> resize_calls{0};
    std::atomic<int> fini_calls{0};
    std::atomic<int> resize_w{0};
    std::atomic<int> resize_h{0};
    std::atomic<int> target_w{0};
    std::atomic<int> target_h{0};
    std::atomic<unsigned int> target_fbo{0};
    std::atomic<DWORD> render_thread{0};
    std::atomic<DWORD> init_thread{0};
    std::atomic<DWORD> input_thread{0};
    std::atomic<DWORD> event_thread{0};
    std::atomic<int> button_calls{0};
    std::atomic<int> motion_calls{0};
    std::atomic<int> scroll_calls{0};
    std::atomic<int> key_calls{0};
    std::atomic<int> char_calls{0};
    std::atomic<int> focus_calls{0};
    std::atomic<int> last_button_action{-1};
    std::atomic<int> last_key{-1};
    std::atomic<int> last_key_action{-1};
    std::atomic<int> last_codepoint{-1};
    std::atomic<int> last_focus{-1};

    rv.register_initialize([&] {
        ++init_calls;
        init_thread = GetCurrentThreadId();
    });
    rv.register_render([&](const runtime_visualizer::frame_target& target) {
        render_thread = GetCurrentThreadId();
        target_w = target.width;
        target_h = target.height;
        target_fbo = target.framebuffer;
        glBindFramebuffer(GL_FRAMEBUFFER, target.framebuffer);
        glViewport(0, 0, target.width, target.height);
        glDisable(GL_SCISSOR_TEST);
        glClearColor(0.2f, 0.4f, 0.6f, 1.0f);
        glClear(GL_COLOR_BUFFER_BIT);
    });
    rv.register_resize([&](int width, int height) {
        resize_w = width;
        resize_h = height;
        ++resize_calls;
    });
    rv.register_frame_ready([&] { ++frame_calls; });
    rv.register_destroy([&] { ++fini_calls; });
    rv.register_mouse_button([&](int, int action, double, double, int) {
        ++button_calls;
        last_button_action = action;
        input_thread = GetCurrentThreadId();
    });
    rv.register_cursor_pos([&](double, double) {
        ++motion_calls;
        input_thread = GetCurrentThreadId();
    });
    rv.register_scroll([&](double, double, int) {
        ++scroll_calls;
        input_thread = GetCurrentThreadId();
    });
    rv.register_key([&](int key, int, int action, int) {
        ++key_calls;
        last_key = key;
        last_key_action = action;
        input_thread = GetCurrentThreadId();
    });
    rv.register_char([&](unsigned int codepoint) {
        ++char_calls;
        last_codepoint = static_cast<int>(codepoint);
        input_thread = GetCurrentThreadId();
    });
    rv.register_focus([&](bool focused) {
        ++focus_calls;
        last_focus = focused ? 1 : 0;
        input_thread = GetCurrentThreadId();
    });

    rv.set_title("Reference Runtime Test");
    rv.set_rect(120, 80, 240, 160);
    rv.set_visible(true);

    REQUIRE(rv.initialize(runtime_visualizer::surface_mode::window, true));
    REQUIRE(rv.running());
    rv.enqueue_event([&] { event_thread = GetCurrentThreadId(); });
    REQUIRE(wait_until([&] { return event_thread.load() != 0; }));
    const DWORD main_thread = GetCurrentThreadId();
    REQUIRE(wait_until([&] { return init_calls.load() == 1 && frame_calls.load() >= 1; }));
    REQUIRE(init_thread.load() == render_thread.load());
    REQUIRE(render_thread.load() != main_thread);
    REQUIRE(target_fbo.load() != 0);
    REQUIRE(target_w.load() == 240);
    REQUIRE(target_h.load() == 160);
    REQUIRE(resize_calls.load() >= 1);
    REQUIRE(resize_w.load() == 240);
    REQUIRE(resize_h.load() == 160);
    REQUIRE(rv.native_window() != nullptr);
    REQUIRE(IsWindow(static_cast<HWND>(rv.native_window())));

    rv.post_cursor_pos(11.5, 22.5);
    rv.post_mouse_button(0, 1, 11.5, 22.5, 3);
    rv.post_mouse_button(0, 0, 11.5, 22.5, 3);
    rv.post_scroll(0.0, 1.0, 3);
    rv.post_key(65, 30, 1, 2);
    rv.post_key(65, 30, 0, 2);
    rv.post_char(0x4e2d);
    REQUIRE(wait_until([&] {
        return motion_calls.load() >= 1 && button_calls.load() >= 2 && scroll_calls.load() >= 1
               && key_calls.load() >= 2 && char_calls.load() >= 1;
    }));
    REQUIRE(last_button_action.load() == 0);
    REQUIRE(last_key.load() == 65);
    REQUIRE(last_key_action.load() == 0);
    REQUIRE(last_codepoint.load() == 0x4e2d);
    REQUIRE(input_thread.load() == event_thread.load());
    REQUIRE(input_thread.load() != render_thread.load());

    const int button_before = button_calls.load();
    const int key_before = key_calls.load();
    const int focus_before = focus_calls.load();
    rv.post_mouse_button(1, 1, 5.0, 6.0, 0);
    rv.post_key(66, 31, 1, 0);
    rv.post_focus(false);
    REQUIRE(wait_until([&] {
        return button_calls.load() >= button_before + 2 && key_calls.load() >= key_before + 2
               && focus_calls.load() >= focus_before + 1;
    }));
    REQUIRE(last_button_action.load() == 0);
    REQUIRE(last_key_action.load() == 0);
    REQUIRE(last_focus.load() == 0);

    const int frames_before_resize = frame_calls.load();
    rv.set_rect(130, 90, 320, 200);
    REQUIRE(wait_until([&] {
        return target_w.load() == 320 && target_h.load() == 200 && resize_w.load() == 320 && resize_h.load() == 200;
    }));
    REQUIRE(wait_until([&] { return frame_calls.load() > frames_before_resize; }));

    std::atomic<bool> event_done{false};
    std::atomic<bool> render_task_done{false};
    std::atomic<DWORD> render_task_thread{0};
    rv.enqueue_event([&] {
        event_thread = GetCurrentThreadId();
        event_done = true;
    });
    rv.enqueue_render([&] {
        render_task_thread = GetCurrentThreadId();
        render_task_done = true;
    });
    REQUIRE(wait_until([&] { return event_done.load() && render_task_done.load(); }));
    REQUIRE(event_thread.load() != main_thread);
    REQUIRE(event_thread.load() != render_thread.load());
    REQUIRE(render_task_thread.load() == render_thread.load());

    std::atomic<DWORD> execute_event_thread{0};
    std::atomic<int> execute_event_value{0};
    rv.execture_event([&] {
        execute_event_thread = GetCurrentThreadId();
        execute_event_value = 41;
    });
    REQUIRE(execute_event_thread.load() == event_thread.load());
    REQUIRE(execute_event_value.load() == 41);

    std::atomic<DWORD> execute_render_thread{0};
    std::atomic<int> execute_render_value{0};
    rv.execture_render([&] {
        execute_render_thread = GetCurrentThreadId();
        execute_render_value = 42;
    });
    REQUIRE(execute_render_thread.load() == render_thread.load());
    REQUIRE(execute_render_value.load() == 42);

    rv.execture_event({});
    rv.execture_render({});

    bool event_error = false;
    try
    {
        rv.execture_event([] { throw std::runtime_error("execute event test"); });
    }
    catch (const std::runtime_error&)
    {
        event_error = true;
    }
    REQUIRE(event_error);
    REQUIRE(rv.running());

    bool render_error = false;
    try
    {
        rv.execture_render([] { throw std::runtime_error("execute render test"); });
    }
    catch (const std::runtime_error&)
    {
        render_error = true;
    }
    REQUIRE(render_error);
    REQUIRE(rv.running());

    REQUIRE(wait_until_frame_quiet(frame_calls));
    const int continuous_before = frame_calls.load();
    rv.set_continuous_render(true);
    REQUIRE(wait_until([&] { return frame_calls.load() >= continuous_before + 2; }));
    rv.set_continuous_render(false);
    REQUIRE(wait_until_frame_quiet(frame_calls));

    const HWND window = static_cast<HWND>(rv.native_window());
    REQUIRE(window != nullptr);
    PostMessageW(window, WM_CLOSE, 0, 0);
    REQUIRE(wait_until([&] { return !rv.running(); }));
    rv.wait_exit();
    REQUIRE(!rv.running());
    REQUIRE(fini_calls.load() == 1);
    rv.destroy();
    REQUIRE(!rv.running());
    REQUIRE(fini_calls.load() == 1);

    bool executed = false;
    rv.execture_event([&] { executed = true; });
    rv.execture_render([&] { executed = true; });
    REQUIRE(!executed);
}

void test_embedded()
{
    host_window_handle host;
    host.value = create_host_window(true);

    runtime_visualizer rv;
    std::atomic<int> init_calls{0};
    std::atomic<int> frame_calls{0};
    std::atomic<int> fini_calls{0};
    std::atomic<int> target_w{0};
    std::atomic<int> target_h{0};
    std::atomic<DWORD> render_thread{0};
    rv.register_initialize([&] { ++init_calls; });
    rv.register_render([&](const runtime_visualizer::frame_target& target) {
        render_thread = GetCurrentThreadId();
        target_w = target.width;
        target_h = target.height;
        glBindFramebuffer(GL_FRAMEBUFFER, target.framebuffer);
        glViewport(0, 0, target.width, target.height);
        glDisable(GL_SCISSOR_TEST);
        glClearColor(0.3f, 0.5f, 0.7f, 1.0f);
        glClear(GL_COLOR_BUFFER_BIT);
    });
    rv.register_frame_ready([&] { ++frame_calls; });
    rv.register_destroy([&] { ++fini_calls; });
    rv.set_parent_window(host.value);
    rv.set_rect(15, 20, 180, 120);
    rv.set_visible(true);

    REQUIRE(rv.initialize(runtime_visualizer::surface_mode::window, true));
    REQUIRE(wait_until([&] { return init_calls.load() == 1 && frame_calls.load() >= 1; }));
    const HWND child = static_cast<HWND>(rv.native_window());
    REQUIRE(child != nullptr);
    REQUIRE(IsWindow(child));
    REQUIRE(GetParent(child) == host.value);
    REQUIRE(target_w.load() == 180);
    REQUIRE(target_h.load() == 120);
    REQUIRE(render_thread.load() != GetCurrentThreadId());

    rv.destroy();
    REQUIRE(!rv.running());
    REQUIRE(fini_calls.load() == 1);
}

void test_texture()
{
    {
        host_gl host;
        REQUIRE(host.create());
        runtime_visualizer rv;
        std::atomic<color> current_color{color{0.25f, 0.5f, 0.75f}};
        std::atomic<int> init_calls{0};
        std::atomic<int> frame_calls{0};
        std::atomic<int> fini_calls{0};
        std::atomic<int> resize_w{0};
        std::atomic<int> resize_h{0};
        std::atomic<int> target_w{0};
        std::atomic<int> target_h{0};
        std::atomic<unsigned int> target_fbo{0};
        std::atomic<DWORD> render_thread{0};
        std::atomic<DWORD> input_thread{0};
        std::atomic<DWORD> event_thread{0};
        std::atomic<int> motion_calls{0};
        std::atomic<int> char_calls{0};
        rv.register_initialize([&] { ++init_calls; });
        rv.register_render([&](const runtime_visualizer::frame_target& target) {
            render_thread = GetCurrentThreadId();
            target_w = target.width;
            target_h = target.height;
            target_fbo = target.framebuffer;
            glBindFramebuffer(GL_FRAMEBUFFER, target.framebuffer);
            glViewport(0, 0, target.width, target.height);
            glDisable(GL_SCISSOR_TEST);
            const color value = current_color.load();
            glClearColor(value.r, value.g, value.b, 1.0f);
            glClear(GL_COLOR_BUFFER_BIT);
        });
        rv.register_resize([&](int width, int height) {
            resize_w = width;
            resize_h = height;
        });
        rv.register_frame_ready([&] { ++frame_calls; });
        rv.register_destroy([&] { ++fini_calls; });
        rv.register_cursor_pos([&](double, double) {
            ++motion_calls;
            input_thread = GetCurrentThreadId();
        });
        rv.register_char([&](unsigned int) {
            ++char_calls;
            input_thread = GetCurrentThreadId();
        });
        rv.set_rect(0, 0, 64, 48);
        rv.set_visible(true);

        REQUIRE(rv.initialize(runtime_visualizer::surface_mode::texture, true));
        REQUIRE(rv.running());
        rv.enqueue_event([&] { event_thread = GetCurrentThreadId(); });
        REQUIRE(wait_until([&] { return event_thread.load() != 0; }));
        REQUIRE(init_calls.load() == 1);
        std::uint64_t* slot = rv.frame_slot_address();
        REQUIRE(slot != nullptr);
        REQUIRE(runtime_visualizer::frame_slot::supported(slot));
        REQUIRE(rv.native_window() == nullptr);
        REQUIRE(resize_w.load() == 64);
        REQUIRE(resize_h.load() == 48);

        REQUIRE(wait_until([&] { return frame_calls.load() >= 1; }));
        REQUIRE(render_thread.load() != 0);
        REQUIRE(render_thread.load() != GetCurrentThreadId());
        unsigned int texture = 0;
        int width = 0;
        int height = 0;
        bool acquired = false;
        REQUIRE(wait_until([&] {
            acquired = acquire_frame(slot, texture, width, height);
            return acquired;
        }));
        frame_lease lease(slot);
        lease.held = true;
        REQUIRE(width == 64);
        REQUIRE(height == 48);
        REQUIRE(target_w.load() == 64);
        REQUIRE(target_h.load() == 48);
        REQUIRE(target_fbo.load() != 0);
        check_texture("blue", texture, width, height, current_color.load());
        lease.release();

        current_color.store(color{0.0f, 1.0f, 0.0f});
        rv.request_redraw();
        REQUIRE(wait_until([&] { return frame_calls.load() >= 2; }));
        REQUIRE(wait_until([&] {
            acquired = acquire_frame(slot, texture, width, height);
            return acquired;
        }));
        frame_lease held_lease(slot);
        held_lease.held = true;
        REQUIRE(width == 64);
        REQUIRE(height == 48);
        check_texture("green", texture, width, height, current_color.load());

        current_color.store(color{1.0f, 0.0f, 0.0f});
        rv.request_redraw();
        REQUIRE(wait_until([&] { return frame_calls.load() >= 3; }));
        {
            unsigned int other_texture = 0;
            int other_width = 0;
            int other_height = 0;
            REQUIRE(!acquire_frame(slot, other_texture, other_width, other_height));
        }
        held_lease.release();
        REQUIRE(wait_until([&] {
            acquired = acquire_frame(slot, texture, width, height);
            return acquired;
        }));
        frame_lease red_lease(slot);
        red_lease.held = true;
        REQUIRE(width == 64);
        REQUIRE(height == 48);
        check_texture("red", texture, width, height, current_color.load());
        red_lease.release();

        current_color.store(color{0.1f, 0.2f, 0.3f});
        rv.set_rect(0, 0, 96, 80);
        REQUIRE(wait_until([&] {
            if (!acquire_frame(slot, texture, width, height))
                return false;
            if (width == 96 && height == 80)
                return true;
            runtime_visualizer::frame_slot::release(slot);
            return false;
        }));
        frame_lease resized_lease(slot);
        resized_lease.held = true;
        REQUIRE(width == 96);
        REQUIRE(height == 80);
        REQUIRE(resize_w.load() == 96);
        REQUIRE(resize_h.load() == 80);
        REQUIRE(target_w.load() == 96);
        REQUIRE(target_h.load() == 80);
        check_texture("resize", texture, width, height, current_color.load());
        resized_lease.release();

        rv.set_display_scale(1.25f);
        REQUIRE(wait_until([&] { return std::fabs(rv.display_scale() - 1.25f) < 0.001f; }));

        rv.post_cursor_pos(3.0, 4.0);
        rv.post_char(0x41);
        REQUIRE(wait_until([&] { return motion_calls.load() >= 1 && char_calls.load() >= 1; }));
        REQUIRE(input_thread.load() == event_thread.load());
        REQUIRE(input_thread.load() != render_thread.load());

        std::atomic<bool> event_done{false};
        std::atomic<bool> render_task_done{false};
        std::atomic<DWORD> render_task_thread{0};
        rv.enqueue_event([&] {
            event_thread = GetCurrentThreadId();
            event_done = true;
        });
        rv.enqueue_render([&] {
            render_task_thread = GetCurrentThreadId();
            render_task_done = true;
        });
        REQUIRE(wait_until([&] { return event_done.load() && render_task_done.load(); }));
        REQUIRE(event_thread.load() != GetCurrentThreadId());
        REQUIRE(event_thread.load() != render_thread.load());
        REQUIRE(render_task_thread.load() == render_thread.load());

        REQUIRE(wait_until_frame_quiet(frame_calls));
        const int continuous_before = frame_calls.load();
        rv.set_continuous_render(true);
        REQUIRE(wait_until([&] { return frame_calls.load() >= continuous_before + 2; }));
        rv.set_continuous_render(false);
        REQUIRE(wait_until_frame_quiet(frame_calls));

        rv.destroy();
        REQUIRE(!rv.running());
        REQUIRE(fini_calls.load() == 1);
    }

    runtime_visualizer without_context;
    REQUIRE(!without_context.initialize(runtime_visualizer::surface_mode::texture, true));
    REQUIRE(!without_context.running());
    without_context.destroy();
}

void test_offscreen()
{
    runtime_visualizer rv;
    std::atomic<color> current_color{color{0.2f, 0.5f, 0.75f}};
    std::atomic<int> init_calls{0};
    std::atomic<int> frame_calls{0};
    std::atomic<int> fini_calls{0};
    std::atomic<int> resize_w{0};
    std::atomic<int> resize_h{0};
    std::atomic<int> target_w{0};
    std::atomic<int> target_h{0};
    std::atomic<int> pixel_r{0};
    std::atomic<int> pixel_g{0};
    std::atomic<int> pixel_b{0};
    std::atomic<int> pixel_a{0};
    std::atomic<DWORD> render_thread{0};
    std::atomic<DWORD> input_thread{0};
    std::atomic<DWORD> event_thread{0};
    std::atomic<int> motion_calls{0};
    std::atomic<int> button_calls{0};

    rv.register_initialize([&] { ++init_calls; });
    rv.register_render([&](const runtime_visualizer::frame_target& target) {
        render_thread = GetCurrentThreadId();
        target_w = target.width;
        target_h = target.height;
        glBindFramebuffer(GL_FRAMEBUFFER, target.framebuffer);
        glViewport(0, 0, target.width, target.height);
        glDisable(GL_SCISSOR_TEST);
        const color value = current_color.load();
        glClearColor(value.r, value.g, value.b, 1.0f);
        glClear(GL_COLOR_BUFFER_BIT);
    });
    rv.register_resize([&](int width, int height) {
        resize_w = width;
        resize_h = height;
    });
    rv.register_frame_ready([&] {
        const auto& target = rv.current_target();
        unsigned char pixel[4] = {};
        glBindFramebuffer(GL_FRAMEBUFFER, target.framebuffer);
        glReadBuffer(GL_COLOR_ATTACHMENT0);
        glPixelStorei(GL_PACK_ALIGNMENT, 1);
        glReadPixels(0, 0, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, pixel);
        pixel_r = pixel[0];
        pixel_g = pixel[1];
        pixel_b = pixel[2];
        pixel_a = pixel[3];
        ++frame_calls;
    });
    rv.register_destroy([&] { ++fini_calls; });
    rv.register_cursor_pos([&](double, double) {
        ++motion_calls;
        input_thread = GetCurrentThreadId();
    });
    rv.register_mouse_button([&](int, int, double, double, int) {
        ++button_calls;
        input_thread = GetCurrentThreadId();
    });
    rv.set_rect(0, 0, 128, 96);
    rv.set_visible(true);

    REQUIRE(rv.initialize(runtime_visualizer::surface_mode::offscreen, true));
    REQUIRE(rv.running());
    rv.enqueue_event([&] { event_thread = GetCurrentThreadId(); });
    REQUIRE(wait_until([&] { return event_thread.load() != 0; }));
    REQUIRE(init_calls.load() == 1);
    REQUIRE(rv.native_window() == nullptr);
    REQUIRE(rv.frame_slot_address() == nullptr);
    REQUIRE(resize_w.load() == 128);
    REQUIRE(resize_h.load() == 96);
    REQUIRE(wait_until([&] { return frame_calls.load() >= 1; }));
    REQUIRE(render_thread.load() != 0);
    REQUIRE(render_thread.load() != GetCurrentThreadId());
    REQUIRE(target_w.load() == 128);
    REQUIRE(target_h.load() == 96);

    const auto check_color = [&](color expected) {
        REQUIRE(std::abs(pixel_r.load() - channel(expected.r)) <= 4);
        REQUIRE(std::abs(pixel_g.load() - channel(expected.g)) <= 4);
        REQUIRE(std::abs(pixel_b.load() - channel(expected.b)) <= 4);
        REQUIRE(std::abs(pixel_a.load() - 255) <= 1);
    };
    check_color(current_color.load());

    rv.post_cursor_pos(4.0, 5.0);
    rv.post_mouse_button(0, 1, 4.0, 5.0, 0);
    rv.post_mouse_button(0, 0, 4.0, 5.0, 0);
    REQUIRE(wait_until([&] { return motion_calls.load() >= 1 && button_calls.load() >= 2; }));
    REQUIRE(input_thread.load() == event_thread.load());
    REQUIRE(input_thread.load() != render_thread.load());

    REQUIRE(wait_until_frame_quiet(frame_calls));
    const int frames_before_hide = frame_calls.load();
    std::atomic<bool> hide_processed{false};
    rv.set_visible(false);
    rv.enqueue_event([&] { hide_processed = true; });
    rv.request_redraw();
    REQUIRE(wait_until([&] { return hide_processed.load(); }));
    REQUIRE(wait_until_frame_quiet(frame_calls));
    const int frames_after_hide = frame_calls.load();
    std::this_thread::sleep_for(200ms);
    REQUIRE(frame_calls.load() == frames_after_hide);

    rv.set_visible(true);
    rv.request_redraw();
    REQUIRE(wait_until([&] { return frame_calls.load() > frames_before_hide; }));

    const int frames_before_resize = frame_calls.load();
    current_color.store(color{0.0f, 1.0f, 0.0f});
    rv.set_rect(0, 0, 160, 120);
    REQUIRE(wait_until([&] { return resize_w.load() == 160 && resize_h.load() == 120; }));
    REQUIRE(wait_until([&] {
        return frame_calls.load() > frames_before_resize && target_w.load() == 160 && target_h.load() == 120;
    }));
    check_color(current_color.load());

    const float scale_before = rv.display_scale();
    std::atomic<bool> scale_done{false};
    rv.set_display_scale(scale_before + 0.25f);
    rv.enqueue_event([&] { scale_done = true; });
    REQUIRE(wait_until([&] { return scale_done.load(); }));
    REQUIRE(std::fabs(rv.display_scale() - (scale_before + 0.25f)) < 0.001f);

    std::atomic<bool> event_done{false};
    std::atomic<bool> render_task_done{false};
    std::atomic<DWORD> render_task_thread{0};
    rv.enqueue_event([&] {
        event_thread = GetCurrentThreadId();
        event_done = true;
    });
    rv.enqueue_render([&] {
        render_task_thread = GetCurrentThreadId();
        render_task_done = true;
    });
    REQUIRE(wait_until([&] { return event_done.load() && render_task_done.load(); }));
    REQUIRE(event_thread.load() != GetCurrentThreadId());
    REQUIRE(event_thread.load() != render_thread.load());
    REQUIRE(render_task_thread.load() == render_thread.load());

    REQUIRE(wait_until_frame_quiet(frame_calls));
    const int continuous_before = frame_calls.load();
    rv.set_continuous_render(true);
    REQUIRE(wait_until([&] { return frame_calls.load() >= continuous_before + 2; }));
    rv.set_continuous_render(false);
    REQUIRE(wait_until_frame_quiet(frame_calls));

    rv.destroy();
    REQUIRE(!rv.running());
    REQUIRE(fini_calls.load() == 1);
}

void test_async()
{
    runtime_visualizer rv;
    std::atomic<int> init_calls{0};
    std::atomic<int> frame_calls{0};
    std::atomic<int> fini_calls{0};
    rv.register_initialize([&] { ++init_calls; });
    rv.register_render([&](const runtime_visualizer::frame_target& target) {
        glBindFramebuffer(GL_FRAMEBUFFER, target.framebuffer);
        glViewport(0, 0, target.width, target.height);
        glDisable(GL_SCISSOR_TEST);
        glClearColor(0.4f, 0.4f, 0.8f, 1.0f);
        glClear(GL_COLOR_BUFFER_BIT);
    });
    rv.register_frame_ready([&] { ++frame_calls; });
    rv.register_destroy([&] { ++fini_calls; });
    rv.set_rect(0, 0, 128, 96);
    rv.set_visible(true);

    REQUIRE(rv.initialize(runtime_visualizer::surface_mode::window, false));
    REQUIRE(wait_until([&] { return init_calls.load() == 1 && frame_calls.load() >= 1; }));
    REQUIRE(rv.running());
    rv.destroy();
    REQUIRE(!rv.running());
    REQUIRE(fini_calls.load() == 1);
}
}

int main(int argc, char** argv)
{
    if (argc != 2)
    {
        std::fprintf(stderr, "usage: reference_runtime_test <window|embedded|texture|offscreen|async>\n");
        return 2;
    }
    const std::string mode = argv[1];
    try
    {
        if (mode == "window")
            test_window();
        else if (mode == "embedded")
            test_embedded();
        else if (mode == "texture")
            test_texture();
        else if (mode == "offscreen")
            test_offscreen();
        else if (mode == "async")
            test_async();
        else
            return 2;
        std::printf("reference_runtime %s passed\n", mode.c_str());
        return 0;
    }
    catch (const std::exception& error)
    {
        std::fprintf(stderr, "reference_runtime %s failed: %s\n", mode.c_str(), error.what());
        return 1;
    }
}
