#include <guiprobe/runtime_visualizer.h>

#include <glad/glad.h>

#include <atomic>
#include <chrono>
#include <cstdint>
#include <exception>
#include <iostream>
#include <string>
#include <string_view>

namespace
{
using runtime = guiprobe::runtime_visualizer;

constexpr int button_width = 128;
constexpr int button_height = 64;
constexpr int button_margin = 32;
constexpr int color_width = 64;
constexpr int color_height = 48;
constexpr int color_margin = 24;

bool inside_button(int width, double x, double y)
{
    const double left = width - button_width - button_margin;
    return x >= left && x < left + button_width && y >= button_margin && y < button_margin + button_height;
}

void fill_rect(const runtime::frame_target& target, int x, int y, int width, int height, float r, float g, float b)
{
    glEnable(GL_SCISSOR_TEST);
    glScissor(x, target.height - (y + height), width, height);
    glClearColor(r, g, b, 1.0f);
    glClear(GL_COLOR_BUFFER_BIT);
    glDisable(GL_SCISSOR_TEST);
}
}

int main(int argc, char** argv)
{
    bool window_mode = false;
    bool ipc = false;
    for (int i = 1; i < argc; ++i)
    {
        const std::string_view argument = argv[i];
        if (argument == "--window")
            window_mode = true;
        else if (argument == "--offscreen")
            window_mode = false;
        else if (argument == "--ipc")
            ipc = true;
        else
        {
            std::cerr << "usage: guiprobe_demo [--offscreen | --window] [--ipc]\n";
            return 2;
        }
    }
    if (!window_mode && !ipc)
    {
        std::cerr << "usage: guiprobe_demo --offscreen --ipc\n";
        return 2;
    }

    runtime visualizer;
    std::atomic<int> width{0};
    std::atomic<int> height{0};
    std::atomic<bool> toggle{false};
    std::atomic<bool> press_inside{false};
    std::atomic<bool> last_hit{false};

    visualizer.register_resize([&](int new_width, int new_height) {
        width.store(new_width);
        height.store(new_height);
    });
    visualizer.register_render([&](const runtime::frame_target& target) {
        glBindFramebuffer(GL_FRAMEBUFFER, target.framebuffer);
        glViewport(0, 0, target.width, target.height);
        glDisable(GL_SCISSOR_TEST);
        glClearColor(16.0f / 255.0f, 24.0f / 255.0f, 32.0f / 255.0f, 1.0f);
        glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);

        const bool on = toggle.load();
        fill_rect(target, color_margin, target.height - color_height - color_margin, color_width, color_height,
                  (on ? 32.0f : 192.0f) / 255.0f, (on ? 192.0f : 48.0f) / 255.0f, (on ? 80.0f : 32.0f) / 255.0f);
        fill_rect(target, target.width - button_width - button_margin, button_margin, button_width, button_height,
                  48.0f / 255.0f, 96.0f / 255.0f, 192.0f / 255.0f);
    });
    visualizer.register_mouse_button([&](int button, int action, double x, double y, int) {
        if (button != 0 || (action != 1 && action != 0))
            return;
        const bool inside = inside_button(width.load(), x, y);
        if (action == 1)
        {
            press_inside.store(inside);
            return;
        }
        const bool hit = inside && press_inside.exchange(false);
        last_hit.store(hit);
        if (hit)
        {
            toggle.store(!toggle.load());
            visualizer.request_redraw();
        }
    });
#if GUIPROBE_ENABLE
    visualizer.register_probe_state([&] {
        const int w = width.load();
        const int h = height.load();
        json::value state;
        state["toggle"] = toggle.load();
        state["toggle_rect"] = json::array{w - button_width - button_margin, button_margin, button_width, button_height};
        state["client_size"] = json::array{w, h};
        return state.to_string();
    });
    visualizer.register_click_result([&] {
        return last_hit.load() ? std::string("main/toggle") : std::string{};
    });
#endif

    if (ipc)
        visualizer.enable_probe({.application = "GuiProbeDemo", .allow_shutdown = true});

    if (window_mode)
    {
        // A minimal visible parent window for the embedded carrier.
        WNDCLASSW wc{};
        wc.lpfnWndProc = [](HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) -> LRESULT {
            if (msg == WM_CLOSE)
            {
                DestroyWindow(hwnd);
                return 0;
            }
            if (msg == WM_DESTROY)
            {
                PostQuitMessage(0);
                return 0;
            }
            return DefWindowProcW(hwnd, msg, wp, lp);
        };
        wc.hInstance = GetModuleHandleW(nullptr);
        wc.lpszClassName = L"GuiProbeDemoHost";
        wc.hCursor = LoadCursorW(nullptr, MAKEINTRESOURCEW(32512));
        if (!RegisterClassW(&wc))
        {
            std::cerr << "failed to register the host window class\n";
            return 1;
        }
        RECT rect{0, 0, 800, 600};
        AdjustWindowRect(&rect, WS_OVERLAPPEDWINDOW, FALSE);
        HWND host = CreateWindowExW(0, wc.lpszClassName, L"GuiProbe Demo", WS_OVERLAPPEDWINDOW | WS_VISIBLE,
                                    CW_USEDEFAULT, CW_USEDEFAULT, rect.right - rect.left, rect.bottom - rect.top,
                                    nullptr, nullptr, wc.hInstance, nullptr);
        if (!host)
        {
            std::cerr << "failed to create the host window\n";
            return 1;
        }
        if (!visualizer.initialize(host, {0, 0, 800, 600}, true))
        {
            std::cerr << "failed to start the visualizer\n";
            return 1;
        }
        if (!visualizer.wait_ready(std::chrono::seconds(10)))
        {
            try
            {
                visualizer.rethrow_if_failed();
            }
            catch (const std::exception& error)
            {
                std::cerr << "startup failed: " << error.what() << '\n';
            }
            visualizer.destroy();
            return 1;
        }

        MSG message{};
        while (GetMessageW(&message, nullptr, 0, 0) > 0)
        {
            TranslateMessage(&message);
            DispatchMessageW(&message);
        }
        visualizer.destroy();
        return 0;
    }

    if (!visualizer.initialize_offscreen(800, 600))
    {
        std::cerr << "failed to start the visualizer\n";
        return 1;
    }
    if (!visualizer.wait_ready(std::chrono::seconds(10)))
    {
        try
        {
            visualizer.rethrow_if_failed();
        }
        catch (const std::exception& error)
        {
            std::cerr << "startup failed: " << error.what() << '\n';
        }
        visualizer.destroy();
        return 1;
    }
    visualizer.wait_exit();
    visualizer.destroy();
    return 0;
}
