#pragma once

// Define GUIPROBE_ENABLE=0 for all translation units of a host to remove the probe
// implementation and its JSON, PNG and IPC dependencies entirely.
#ifndef GUIPROBE_ENABLE
#define GUIPROBE_ENABLE 1
#endif

#pragma push_macro("WIN32_LEAN_AND_MEAN")
#pragma push_macro("NOMINMAX")
#pragma push_macro("min")
#pragma push_macro("max")
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifdef min
#undef min
#endif
#ifdef max
#undef max
#endif

#include "platform/surface.h"
#include "platform/window.h"
#include "runtime/task_queue.h"
#if GUIPROBE_ENABLE
#include "runtime/server.h"
#endif

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <exception>
#include <functional>
#include <memory>
#include <mutex>
#include <stdexcept>
#include <string>
#include <thread>
#include <utility>

namespace guiprobe
{
// A drop-in window runtime for Windows applications. The host keeps its own rendering
// backend, input handlers and business state; GuiProbe owns the carrier window, the
// OpenGL surface and an opt-in local debugging server.
class runtime_visualizer
{
public:
    using rect = platform::rect;
    using mouse_button_fn = std::function<void(int, int, double, double, int)>;
    using cursor_pos_fn = std::function<void(double, double)>;
    using scroll_fn = std::function<void(double, double)>;
    using key_fn = std::function<void(int, int)>;
    using callback = std::function<void()>;

    struct frame_target
    {
        unsigned int framebuffer = 0;
        int width = 0;
        int height = 0;
    };

    struct probe_options
    {
        std::string application;
        std::string surface = "main";
        bool allow_shutdown = false;
    };

    runtime_visualizer() = default;
    runtime_visualizer(const runtime_visualizer&) = delete;
    runtime_visualizer& operator=(const runtime_visualizer&) = delete;
    ~runtime_visualizer();

    // Callback registration must happen before initialize(). Captured objects must
    // outlive destroy(). Render and layout callbacks run on the rendering thread.
    void register_initialize(callback fn);
    void register_destroy(callback fn);
    void register_render(std::function<void(const frame_target&)> fn);
    void register_frame_ready(callback fn);
    void register_resize(std::function<void(int, int)> fn);

    // Input callbacks run on the event thread with coordinates relative to the full view.
    void register_mouse_button(mouse_button_fn fn);
    void register_cursor_pos(cursor_pos_fn fn);
    void register_scroll(scroll_fn fn);
    void register_key(key_fn fn);

    // Enables the local probe before initialize(). v1 exposes a single "main" surface.
    void enable_probe(probe_options options);

    // Returns a UTF-8 JSON object string captured synchronously after each draw.
    void register_probe_state(std::function<std::string()> fn);

    // Returns the target path of the last click, or an empty string when nothing was hit.
    void register_click_result(std::function<std::string()> fn);

    // Starts the runtime once. Returns true when the event thread was created.
    [[nodiscard]] bool initialize(void* parent_window, const rect& view, bool visible);
    [[nodiscard]] bool initialize_offscreen(int width, int height);

    // Waits until OpenGL, the application's initialize callback and the local listener
    // are ready. A timeout does not stop the instance.
    [[nodiscard]] bool wait_ready(std::chrono::milliseconds timeout = std::chrono::seconds(10)) const;

    [[nodiscard]] std::exception_ptr failure() const;
    void rethrow_if_failed() const;

    // Waits for completion when called from a non-runtime thread. From a runtime
    // callback it only requests shutdown.
    void destroy();
    void wait_exit();

    // Thread-safe task submission. Rendering tasks run before the next draw.
    void enqueue_event(callback fn);
    void enqueue_render(callback fn);
    void request_redraw();

    // View coordinates are relative to the parent client area; clip to the full view.
    void set_rect(const rect& view, const rect& clip);
    void set_visible(bool visible);

    // Only valid on the rendering thread and only during the current callback.
    [[nodiscard]] const frame_target& current_target() const noexcept;

private:
    [[nodiscard]] bool start(HWND parent, rect view, bool visible);
    void request_stop() noexcept;
    void fail_thread() noexcept;
    void event_main() noexcept;
    void render_main(rect initial) noexcept;
    void update_geometry(rect view, rect clip, bool visible);
    void resize_target(int width, int height);
    void draw_frame();
    void present();

#if GUIPROBE_ENABLE
    void start_probe();
    void handle_request(const json::value& request, json::value& response, std::string& binary);
    std::unique_ptr<runtime_detail::probe_server> server_;
    probe_options options_;
    std::function<std::string()> snapshot_;
    std::function<std::string()> hit_;
#endif

    inline static thread_local runtime_visualizer* current_ = nullptr;
    std::atomic_bool started_{false};
    std::atomic_bool stopping_{false};
    std::atomic_bool redraw_{false};
    std::atomic<std::uint64_t> frame_id_{0};
    std::atomic<std::uint64_t> applied_{0};
    std::atomic<int> width_{0};
    std::atomic<int> height_{0};
    mutable std::mutex error_mutex_;
    std::exception_ptr error_;
    std::mutex join_mutex_;
    handle ready_{CreateEventW(nullptr, TRUE, FALSE, nullptr)};
    handle exited_{CreateEventW(nullptr, TRUE, FALSE, nullptr)};
    runtime_detail::task_queue event_queue_;
    runtime_detail::task_queue render_queue_;
    std::thread event_thread_;
    platform::window_events inputs_;
    callback init_;
    callback cleanup_;
    callback ready_frame_;
    std::function<void(int, int)> resize_;
    std::function<void(const frame_target&)> draw_;
    HWND parent_ = nullptr;
    std::mutex state_mutex_;
    rect view_{};
    rect clip_{};
    rect present_area_{};
    bool shown_ = false;
    std::unique_ptr<platform::window> window_;
    std::unique_ptr<platform::surface> surface_;
    frame_target target_{};
};
}

#include "runtime/visualizer.inl"

#if GUIPROBE_ENABLE
#include "runtime/probe.inl"
#endif

#ifndef GUIPROBE_NO_GLOBAL_ALIAS
using runtime_visualizer = guiprobe::runtime_visualizer;
#endif

#pragma pop_macro("NOMINMAX")
#pragma pop_macro("WIN32_LEAN_AND_MEAN")
#pragma pop_macro("max")
#pragma pop_macro("min")

