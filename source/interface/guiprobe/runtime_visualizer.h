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
    ~runtime_visualizer() { destroy(); }

    // Callback registration must happen before initialize(). Captured objects must
    // outlive destroy(). Render and layout callbacks run on the rendering thread.
    void register_initialize(callback fn) { init_ = std::move(fn); }
    void register_destroy(callback fn) { cleanup_ = std::move(fn); }
    void register_render(std::function<void(const frame_target&)> fn) { draw_ = std::move(fn); }
    void register_frame_ready(callback fn) { ready_frame_ = std::move(fn); }
    void register_resize(std::function<void(int, int)> fn) { resize_ = std::move(fn); }

    // Input callbacks run on the event thread with coordinates relative to the full view.
    void register_mouse_button(mouse_button_fn fn) { inputs_.mouse_button = std::move(fn); }
    void register_cursor_pos(cursor_pos_fn fn) { inputs_.cursor_pos = std::move(fn); }
    void register_scroll(scroll_fn fn) { inputs_.scroll = std::move(fn); }
    void register_key(key_fn fn) { inputs_.key = std::move(fn); }

    // Enables the local probe before initialize(). v1 exposes a single "main" surface.
    void enable_probe(probe_options options)
    {
#if GUIPROBE_ENABLE
        if (started_.load() || options.application.empty() || options.surface != "main")
            throw std::invalid_argument("enable_probe needs an application name, surface \"main\" and must run before initialize");
        options_ = std::move(options);
#else
        (void)options;
#endif
    }

    // Returns a UTF-8 JSON object string captured synchronously after each draw.
    void register_probe_state(std::function<std::string()> fn)
    {
#if GUIPROBE_ENABLE
        snapshot_ = std::move(fn);
#else
        (void)fn;
#endif
    }

    // Returns the target path of the last click, or an empty string when nothing was hit.
    void register_click_result(std::function<std::string()> fn)
    {
#if GUIPROBE_ENABLE
        hit_ = std::move(fn);
#else
        (void)fn;
#endif
    }

    // Starts the runtime once. Returns true when the event thread was created.
    [[nodiscard]] bool initialize(void* parent_window, const rect& view, bool visible)
    {
        return start(static_cast<HWND>(parent_window), view, visible);
    }

    [[nodiscard]] bool initialize_offscreen(int width, int height)
    {
        return start(nullptr, {0, 0, width, height}, false);
    }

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
    void enqueue_event(callback fn) { event_queue_.post(std::move(fn)); }
    void enqueue_render(callback fn)
    {
        render_queue_.post([this, task = std::move(fn)]() mutable {
            task();
            redraw_.store(true);
            render_queue_.wake();
        });
    }

    void request_redraw()
    {
        redraw_.store(true);
        render_queue_.wake();
    }

    // View coordinates are relative to the parent client area; clip to the full view.
    void set_rect(const rect& view, const rect& clip);
    void set_visible(bool visible);

    // Only valid on the rendering thread and only during the current callback.
    [[nodiscard]] const frame_target& current_target() const noexcept { return target_; }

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

inline bool runtime_visualizer::start(HWND parent, rect view, bool visible)
{
    if (view.width <= 0 || view.height <= 0)
        return false;
    if (started_.exchange(true))
        return false;
    parent_ = parent;
    view_ = view;
    clip_ = {0, 0, view.width, view.height};
    shown_ = visible;
    try
    {
        event_thread_ = std::thread([this] { event_main(); });
        return true;
    }
    catch (...)
    {
        started_.store(false);
        return false;
    }
}

inline void runtime_visualizer::request_stop() noexcept
{
    stopping_.store(true);
    SetEvent(ready_.get());
    event_queue_.wake();
    render_queue_.wake();
}

inline void runtime_visualizer::fail_thread() noexcept
{
    {
        std::lock_guard lock(error_mutex_);
        if (!error_)
        {
            error_ = std::current_exception();
            if (!error_)
                error_ = std::make_exception_ptr(std::runtime_error("runtime thread failed"));
        }
    }
    request_stop();
}

inline bool runtime_visualizer::wait_ready(std::chrono::milliseconds timeout) const
{
    if (!started_.load() || current_ == this)
        return false;
    const auto count = timeout.count();
    const DWORD wait = count <= 0 ? 0 : static_cast<DWORD>((std::min)(count, static_cast<long long>(INFINITE - 1)));
    WaitForSingleObject(ready_.get(), wait);
    return WaitForSingleObject(ready_.get(), 0) == WAIT_OBJECT_0 && !stopping_.load() && !failure();
}

inline std::exception_ptr runtime_visualizer::failure() const
{
    std::lock_guard lock(error_mutex_);
    return error_;
}

inline void runtime_visualizer::rethrow_if_failed() const
{
    if (const auto error = failure())
        std::rethrow_exception(error);
}

inline void runtime_visualizer::destroy()
{
    if (!started_.load())
        return;
    request_stop();
    if (current_ != this)
        wait_exit();
}

inline void runtime_visualizer::wait_exit()
{
    if (!started_.load() || current_ == this)
        return;
    std::lock_guard lock(join_mutex_);
    if (event_thread_.joinable())
    {
        WaitForSingleObject(exited_.get(), INFINITE);
        event_thread_.join();
    }
}

inline void runtime_visualizer::event_main() noexcept
{
    current_ = this;
    std::thread render_thread;
    try
    {
        inputs_.closed = [this] { request_stop(); };
        inputs_.redraw = [this] { request_redraw(); };
        inputs_.failed = [this] { fail_thread(); };
        window_ = std::make_unique<platform::window>(parent_, inputs_);
        platform::prepare_pixel_format(window_->handle());
        window_->geometry(view_, clip_, shown_);
        {
            std::lock_guard lock(state_mutex_);
            present_area_ = shown_ ? clip_ : rect{};
        }
        render_thread = std::thread([this, initial = view_] { render_main(initial); });
        while (!stopping_.load())
        {
            const HANDLE wake = event_queue_.event();
            const DWORD status = MsgWaitForMultipleObjectsEx(1, &wake, INFINITE, QS_ALLINPUT, MWMO_INPUTAVAILABLE);
            if (status == WAIT_FAILED)
                throw std::system_error(static_cast<int>(GetLastError()), std::system_category(), "MsgWaitForMultipleObjectsEx");
            if (stopping_.load())
                break;
            if (status == WAIT_OBJECT_0)
                event_queue_.drain();
            MSG message{};
            while (!stopping_.load() && PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE))
            {
                if (message.message == WM_QUIT)
                {
                    request_stop();
                    break;
                }
                TranslateMessage(&message);
                DispatchMessageW(&message);
            }
        }
    }
    catch (...)
    {
        fail_thread();
    }
    render_queue_.wake();
    if (render_thread.joinable())
        render_thread.join();
#if GUIPROBE_ENABLE
    server_.reset();
#endif
    window_.reset();
    event_queue_.close();
    render_queue_.close();
    SetEvent(exited_.get());
    current_ = nullptr;
}

inline void runtime_visualizer::render_main(rect initial) noexcept
{
    current_ = this;
    bool initialized = false;
    try
    {
        surface_ = std::make_unique<platform::surface>(window_->handle());
        surface_->resize(initial.width, initial.height);
        surface_->bind();
        target_ = {surface_->framebuffer(), initial.width, initial.height};
        width_.store(initial.width);
        height_.store(initial.height);
        initialized = true;
        if (init_)
            init_();
        if (resize_)
            resize_(initial.width, initial.height);
#if GUIPROBE_ENABLE
        if (!stopping_.load() && !options_.application.empty())
            start_probe();
#endif
        if (!stopping_.load())
            SetEvent(ready_.get());
        request_redraw();
        while (!stopping_.load())
        {
            const DWORD status = WaitForSingleObject(render_queue_.event(), INFINITE);
            if (status != WAIT_OBJECT_0)
                throw std::system_error(static_cast<int>(GetLastError()), std::system_category(), "WaitForSingleObject");
            if (stopping_.load())
                break;
            render_queue_.drain();
            if (stopping_.load())
                break;
            if (redraw_.exchange(false))
            {
                draw_frame();
                present();
            }
        }
    }
    catch (...)
    {
        fail_thread();
    }
    if (initialized && cleanup_)
    {
        try
        {
            cleanup_();
        }
        catch (...)
        {
            fail_thread();
        }
    }
    surface_.reset();
    target_ = {};
    width_.store(0);
    height_.store(0);
    request_stop();
    current_ = nullptr;
}

inline void runtime_visualizer::resize_target(int width, int height)
{
    if (target_.width == width && target_.height == height)
        return;
    surface_->resize(width, height);
    target_ = {surface_->framebuffer(), width, height};
    width_.store(width);
    height_.store(height);
    surface_->bind();
    if (resize_)
        resize_(width, height);
}

inline void runtime_visualizer::draw_frame()
{
    surface_->bind();
    if (draw_)
        draw_(target_);
    surface_->bind();
    frame_id_.fetch_add(1);
}

inline void runtime_visualizer::present()
{
    rect area;
    {
        std::lock_guard lock(state_mutex_);
        area = present_area_;
    }
    if (parent_ && area.width > 0 && area.height > 0)
        surface_->present(area.x, area.y, area.width, area.height);
    if (ready_frame_)
        ready_frame_();
}

inline void runtime_visualizer::update_geometry(rect view, rect clip, bool visible)
{
    if (!window_)
        return;
    clip.x = std::clamp(clip.x, 0, (std::max)(view.width, 0));
    clip.y = std::clamp(clip.y, 0, (std::max)(view.height, 0));
    const int right = static_cast<int>(std::clamp<long long>(static_cast<long long>(clip.x) + clip.width, clip.x, (std::max)(view.width, 0)));
    const int bottom = static_cast<int>(std::clamp<long long>(static_cast<long long>(clip.y) + clip.height, clip.y, (std::max)(view.height, 0)));
    clip.width = right - clip.x;
    clip.height = bottom - clip.y;
    {
        std::lock_guard lock(state_mutex_);
        view_ = view;
        clip_ = clip;
        shown_ = visible;
        present_area_ = visible ? clip : rect{};
    }
    window_->geometry(view, clip, visible);
    enqueue_render([this, view] {
        if (view.width > 0 && view.height > 0)
            resize_target(view.width, view.height);
    });
}

inline void runtime_visualizer::set_rect(const rect& view, const rect& clip)
{
    enqueue_event([this, view, clip] { update_geometry(view, clip, shown_); });
}

inline void runtime_visualizer::set_visible(bool visible)
{
    enqueue_event([this, visible] { update_geometry(view_, clip_, visible); });
}
}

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
