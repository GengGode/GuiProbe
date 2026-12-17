#pragma once

#include "../platform/handle.h"
#include "../platform/surface.h"
#include "../platform/window.h"
#include "task_queue.h"
#if GUIPROBE_ENABLE
#include "server.h"
#endif

#include <spdlog/spdlog.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <exception>
#include <memory>
#include <mutex>
#include <stdexcept>
#include <string>
#include <thread>
#include <utility>
#include <vector>

namespace
{
inline HCURSOR cursor_handle_for(runtime_visualizer::cursor_shape shape)
{
    LPCWSTR id = nullptr;
    switch (shape)
    {
    case runtime_visualizer::cursor_shape::arrow:
        id = MAKEINTRESOURCEW(32512);
        break;
    case runtime_visualizer::cursor_shape::text_input:
        id = MAKEINTRESOURCEW(32513);
        break;
    case runtime_visualizer::cursor_shape::crosshair:
        id = MAKEINTRESOURCEW(32515);
        break;
    case runtime_visualizer::cursor_shape::hand:
        id = MAKEINTRESOURCEW(32649);
        break;
    case runtime_visualizer::cursor_shape::resize_all:
        id = MAKEINTRESOURCEW(32646);
        break;
    case runtime_visualizer::cursor_shape::resize_ns:
        id = MAKEINTRESOURCEW(32645);
        break;
    case runtime_visualizer::cursor_shape::resize_ew:
        id = MAKEINTRESOURCEW(32644);
        break;
    case runtime_visualizer::cursor_shape::resize_nesw:
        id = MAKEINTRESOURCEW(32643);
        break;
    case runtime_visualizer::cursor_shape::resize_nwse:
        id = MAKEINTRESOURCEW(32642);
        break;
    case runtime_visualizer::cursor_shape::not_allowed:
        id = MAKEINTRESOURCEW(32648);
        break;
    case runtime_visualizer::cursor_shape::hidden:
        return nullptr;
    }
    return id ? LoadCursorW(nullptr, id) : nullptr;
}
}

struct runtime_visualizer::impl_t
{
    using rect = guiprobe::platform::rect;
    using frame_target = runtime_visualizer::frame_target;
    using cursor_shape = runtime_visualizer::cursor_shape;
    using surface_mode = runtime_visualizer::surface_mode;
    using callback = std::function<void()>;

    struct config_t
    {
        void* parent_window = nullptr;
        int x = 0;
        int y = 0;
        int width = 800;
        int height = 600;
        bool visible = true;
        cursor_shape cursor = cursor_shape::arrow;
        std::string title = "OpenGL";
    };

    // ---- 宿主配置 ----
    std::mutex setup_mutex_;
    config_t cfg_;
    std::atomic<float> display_scale_{1.0f};
    std::atomic_bool focus_pending_{false};

    // ---- 线程与任务 ----
    std::atomic_bool started_{false};
    std::atomic_bool running_{false};
    std::atomic_bool stopping_{false};
    std::atomic_bool redraw_{false};
    std::atomic_bool init_ok_{false};
    std::atomic<std::uint64_t> frame_id_{0};
    std::atomic<std::uint64_t> applied_{0};
    std::atomic<int> width_{0};
    std::atomic<int> height_{0};
    mutable std::mutex error_mutex_;
    std::exception_ptr error_;
    std::mutex join_mutex_;
    guiprobe::handle ready_{CreateEventW(nullptr, TRUE, FALSE, nullptr)};
    guiprobe::handle exited_{CreateEventW(nullptr, TRUE, FALSE, nullptr)};
    guiprobe::runtime_detail::task_queue event_queue_;
    guiprobe::runtime_detail::task_queue render_queue_;
    std::thread event_thread_;
    guiprobe::platform::window_events inputs_;
    callback init_;
    callback cleanup_;
    callback ready_frame_;
    std::function<void(int, int)> resize_;
    std::function<void(const frame_target&)> draw_;
    std::function<bool()> close_;
    std::function<void(cursor_shape)> cursor_shape_callback_;

    // ---- 窗口与渲染状态 ----
    HWND parent_ = nullptr;
    surface_mode mode_ = surface_mode::window;
    bool window_mode_ = false;
    bool standalone_ = false;
    inline static thread_local impl_t* current_ = nullptr;
    std::mutex state_mutex_;
    rect view_{};
    rect clip_{};
    rect present_area_{};
    bool shown_ = false;
    std::unique_ptr<guiprobe::platform::window> window_;
    std::unique_ptr<guiprobe::platform::surface> surface_;
    frame_target target_{};
    std::atomic<void*> native_window_{nullptr};

#if GUIPROBE_ENABLE
    std::unique_ptr<guiprobe::runtime_detail::probe_server> server_;
    probe_options options_;
    std::function<std::string()> snapshot_;
    std::function<std::string()> hit_;
#endif

    void register_initialize(callback fn) { init_ = std::move(fn); }
    void register_destroy(callback fn) { cleanup_ = std::move(fn); }
    void register_render(std::function<void(const frame_target&)> fn) { draw_ = std::move(fn); }
    void register_frame_ready(callback fn) { ready_frame_ = std::move(fn); }
    void register_resize(std::function<void(int, int)> fn) { resize_ = std::move(fn); }
    void register_close(std::function<bool()> fn) { close_ = std::move(fn); }
    void register_cursor_shape(std::function<void(cursor_shape)> fn) { cursor_shape_callback_ = std::move(fn); }

    void register_mouse_button(std::function<void(int, int, double, double, int)> fn)
    {
        inputs_.mouse_button = std::move(fn);
    }
    void register_cursor_pos(std::function<void(double, double)> fn) { inputs_.cursor_pos = std::move(fn); }
    void register_cursor_enter(std::function<void(bool)> fn) { inputs_.cursor_enter = std::move(fn); }
    void register_scroll(std::function<void(double, double, int)> fn) { inputs_.scroll = std::move(fn); }
    void register_key(std::function<void(int, int, int, int)> fn) { inputs_.key = std::move(fn); }
    void register_char(std::function<void(unsigned int)> fn) { inputs_.character = std::move(fn); }
    void register_focus(std::function<void(bool)> fn) { inputs_.focus = std::move(fn); }
    void register_drop(std::function<void(int, const char* const*, double, double)> fn)
    {
        inputs_.drop = std::move(fn);
    }

    void enable_probe(probe_options options)
    {
#if GUIPROBE_ENABLE
        if (started_.load() || options.application.empty() || options.surface != "main")
            throw std::invalid_argument("enable_probe 需要在 initialize 之前调用，并指定应用名和 main 表面");
        options_ = std::move(options);
#else
        (void)options;
#endif
    }

    void register_probe_state(std::function<std::string()> fn)
    {
#if GUIPROBE_ENABLE
        snapshot_ = std::move(fn);
#else
        (void)fn;
#endif
    }

    void register_click_result(std::function<std::string()> fn)
    {
#if GUIPROBE_ENABLE
        hit_ = std::move(fn);
#else
        (void)fn;
#endif
    }

    // ---- 窗口与渲染区域 ----

    void set_parent_window(void* parent_window)
    {
        std::lock_guard lock(setup_mutex_);
        if (started_.load())
        {
            spdlog::warn("runtime_visualizer: 运行中不支持更换父窗口");
            return;
        }
        cfg_.parent_window = parent_window;
    }

    void set_rect(int x, int y, int width, int height)
    {
        {
            std::lock_guard lock(setup_mutex_);
            cfg_.x = x;
            cfg_.y = y;
            cfg_.width = width;
            cfg_.height = height;
        }
        if (started_.load())
            event_queue_.post([this] { apply_config_geometry(); });
    }

    void set_visible(bool visible)
    {
        {
            std::lock_guard lock(setup_mutex_);
            cfg_.visible = visible;
        }
        if (started_.load())
            event_queue_.post([this] { apply_config_geometry(); });
    }

    void set_title(const char* title)
    {
        std::string text = title ? title : "";
        {
            std::lock_guard lock(setup_mutex_);
            cfg_.title = text;
        }
        if (started_.load())
        {
            event_queue_.post([this, text = std::move(text)] {
                if (window_)
                    window_->set_title(text);
            });
        }
    }

    void set_focus()
    {
        if (started_.load())
        {
            event_queue_.post([this] {
                if (window_)
                    window_->focus();
            });
        }
        else
        {
            focus_pending_.store(true);
        }
    }

    void set_cursor_shape(cursor_shape shape)
    {
        {
            std::lock_guard lock(setup_mutex_);
            cfg_.cursor = shape;
        }
        if (started_.load() && window_mode_)
        {
            event_queue_.post([this, shape] {
                if (window_)
                    window_->set_cursor(cursor_handle_for(shape));
            });
        }
    }

    void set_display_scale(float scale)
    {
        display_scale_.store(scale > 0.0f ? scale : 1.0f);
    }

    // ---- 任务与重绘 ----

    void request_redraw()
    {
        redraw_.store(true);
        render_queue_.wake();
    }

    void host_frame()
    {
        // 纹理模式尚未实现，这里保留接口，不强制重绘静止画面。
    }

    void enqueue_event(callback fn)
    {
        event_queue_.post(std::move(fn));
    }

    void enqueue_render(callback fn)
    {
        render_queue_.post([this, task = std::move(fn)]() mutable {
            task();
            redraw_.store(true);
            render_queue_.wake();
        });
    }

    // ---- 输入投递 ----
    // 目前输入回调仍在事件线程执行，纹理模式落地后再统一迁到渲染线程。

    void post_mouse_button(int button, int action, double x, double y, int mods)
    {
        event_queue_.post([this, button, action, x, y, mods] {
            if (inputs_.mouse_button)
                inputs_.mouse_button(button, action, x, y, mods);
        });
    }

    void post_cursor_pos(double x, double y)
    {
        event_queue_.post([this, x, y] {
            if (inputs_.cursor_pos)
                inputs_.cursor_pos(x, y);
        });
    }

    void post_cursor_enter(bool entered)
    {
        event_queue_.post([this, entered] {
            if (inputs_.cursor_enter)
                inputs_.cursor_enter(entered);
        });
    }

    void post_scroll(double dx, double dy, int mods)
    {
        event_queue_.post([this, dx, dy, mods] {
            if (inputs_.scroll)
                inputs_.scroll(dx, dy, mods);
        });
    }

    void post_key(int key, int scancode, int action, int mods)
    {
        event_queue_.post([this, key, scancode, action, mods] {
            if (inputs_.key)
                inputs_.key(key, scancode, action, mods);
        });
    }

    void post_char(unsigned int codepoint)
    {
        event_queue_.post([this, codepoint] {
            if (inputs_.character)
                inputs_.character(codepoint);
        });
    }

    void post_focus(bool focused)
    {
        event_queue_.post([this, focused] {
            if (inputs_.focus)
                inputs_.focus(focused);
        });
    }

    void post_drop(int count, const char* const* paths, double x, double y)
    {
        std::vector<std::string> copied;
        if (paths)
        {
            copied.reserve(static_cast<std::size_t>((std::max)(count, 0)));
            for (int i = 0; i < count; ++i)
                copied.emplace_back(paths[i] ? paths[i] : "");
        }
        event_queue_.post([this, copied = std::move(copied), x, y] {
            if (!inputs_.drop)
                return;
            std::vector<const char*> pointers;
            pointers.reserve(copied.size());
            for (const auto& path : copied)
                pointers.push_back(path.c_str());
            inputs_.drop(static_cast<int>(pointers.size()), pointers.data(), x, y);
        });
    }

    // ---- 状态查询 ----

    void* native_window() const noexcept { return native_window_.load(); }
    float display_scale() const noexcept { return display_scale_.load(); }
    const frame_target& current_target() const noexcept { return target_; }
    std::uint64_t* frame_slot_address() const noexcept { return nullptr; }

    // ---- 内部实现 ----

    bool initialize(surface_mode mode, bool sync_wait);
    void destroy();
    void wait_exit();
    bool running() const noexcept { return running_.load(); }

    void request_stop() noexcept
    {
        stopping_.store(true);
        SetEvent(ready_.get());
        event_queue_.wake();
        render_queue_.wake();
    }

    void fail_thread() noexcept
    {
        {
            std::lock_guard lock(error_mutex_);
            if (!error_)
            {
                error_ = std::current_exception();
                if (!error_)
                    error_ = std::make_exception_ptr(std::runtime_error("runtime_visualizer 线程失败"));
                try
                {
                    std::rethrow_exception(error_);
                }
                catch (const std::exception& error)
                {
                    try
                    {
                        spdlog::error("runtime_visualizer: {}", error.what());
                    }
                    catch (...)
                    {
                    }
                }
                catch (...)
                {
                    try
                    {
                        spdlog::error("runtime_visualizer: 未知线程错误");
                    }
                    catch (...)
                    {
                    }
                }
            }
        }
        init_ok_.store(false);
        SetEvent(ready_.get());
        request_stop();
    }

    void handle_close_request()
    {
        if (!close_)
        {
            request_stop();
            return;
        }
        render_queue_.post([this] {
            bool allow = false;
            try
            {
                allow = close_();
            }
            catch (const std::exception& error)
            {
                try
                {
                    spdlog::error("runtime_visualizer 关闭回调失败: {}", error.what());
                }
                catch (...)
                {
                }
            }
            if (allow)
                request_stop();
        });
    }

    void apply_config_geometry()
    {
        if (!window_)
            return;
        config_t cfg;
        {
            std::lock_guard lock(setup_mutex_);
            cfg = cfg_;
        }
        const rect view = window_mode_ ? rect{cfg.x, cfg.y, cfg.width, cfg.height}
                                       : rect{0, 0, cfg.width, cfg.height};
        const rect clip{0, 0, (std::max)(cfg.width, 0), (std::max)(cfg.height, 0)};
        update_geometry(view, clip, cfg.visible && cfg.width > 0 && cfg.height > 0);
    }

    void update_geometry(rect view, rect clip, bool visible);
    void resize_target(int width, int height);
    void draw_frame();
    void present();
    void event_main() noexcept;
    void render_main(rect initial) noexcept;

#if GUIPROBE_ENABLE
    void start_probe();
    void handle_request(const json::value& request, json::value& response, std::string& binary);
#endif
};

inline bool runtime_visualizer::impl_t::initialize(surface_mode mode, bool sync_wait)
{
    if (mode == surface_mode::texture)
    {
        try
        {
            spdlog::error("runtime_visualizer: texture 模式尚未实现");
        }
        catch (...)
        {
        }
        return false;
    }
    bool expected = false;
    if (!started_.compare_exchange_strong(expected, true))
        return false;

    ResetEvent(ready_.get());
    ResetEvent(exited_.get());
    stopping_.store(false);
    redraw_.store(false);
    init_ok_.store(false);
    error_ = nullptr;
    mode_ = mode;
    window_mode_ = mode == surface_mode::window;

    config_t cfg;
    {
        std::lock_guard lock(setup_mutex_);
        cfg = cfg_;
    }
    if (cfg.width <= 0 || cfg.height <= 0)
    {
        started_.store(false);
        try
        {
            spdlog::error("runtime_visualizer: 渲染区域尺寸必须为正数");
        }
        catch (...)
        {
        }
        return false;
    }
    parent_ = window_mode_ && cfg.parent_window ? static_cast<HWND>(cfg.parent_window) : nullptr;
    standalone_ = window_mode_ && parent_ == nullptr;
    view_ = window_mode_ ? rect{cfg.x, cfg.y, cfg.width, cfg.height} : rect{0, 0, cfg.width, cfg.height};
    clip_ = rect{0, 0, cfg.width, cfg.height};
    shown_ = cfg.visible;
    {
        std::lock_guard lock(state_mutex_);
        present_area_ = (window_mode_ && shown_) ? clip_ : rect{};
    }

    running_.store(true);
    try
    {
        event_thread_ = std::thread([this] { event_main(); });
    }
    catch (const std::exception& error)
    {
        running_.store(false);
        started_.store(false);
        try
        {
            spdlog::error("runtime_visualizer: 无法启动事件线程: {}", error.what());
        }
        catch (...)
        {
        }
        return false;
    }
    if (sync_wait)
    {
        WaitForSingleObject(ready_.get(), INFINITE);
        return init_ok_.load();
    }
    return true;
}

inline void runtime_visualizer::impl_t::destroy()
{
    if (!started_.load())
        return;
    request_stop();
    if (current_ != this)
        wait_exit();
}

inline void runtime_visualizer::impl_t::wait_exit()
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

inline void runtime_visualizer::impl_t::resize_target(int width, int height)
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

inline void runtime_visualizer::impl_t::draw_frame()
{
    surface_->bind();
    if (draw_)
        draw_(target_);
    surface_->bind();
    frame_id_.fetch_add(1);
}

inline void runtime_visualizer::impl_t::present()
{
    rect area;
    {
        std::lock_guard lock(state_mutex_);
        area = present_area_;
    }
    if (window_mode_ && area.width > 0 && area.height > 0)
        surface_->present(area.x, area.y, area.width, area.height);
    if (ready_frame_)
        ready_frame_();
}

inline void runtime_visualizer::impl_t::update_geometry(rect view, rect clip, bool visible)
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
        shown_ = visible && view.width > 0 && view.height > 0;
        present_area_ = (window_mode_ && shown_) ? clip : rect{};
    }
    if (window_mode_)
        window_->geometry(view, clip, shown_);
    enqueue_render([this, view] {
        if (view.width > 0 && view.height > 0)
            resize_target(view.width, view.height);
    });
}

inline void runtime_visualizer::impl_t::event_main() noexcept
{
    current_ = this;
    std::thread render_thread;
    try
    {
        inputs_.closed = [this] { request_stop(); };
        inputs_.redraw = [this] { request_redraw(); };
        inputs_.failed = [this] { fail_thread(); };
        inputs_.close_request = [this] { handle_close_request(); };
        window_ = std::make_unique<guiprobe::platform::window>(parent_, standalone_, inputs_);
        guiprobe::platform::prepare_pixel_format(window_->handle());
        {
            std::lock_guard lock(setup_mutex_);
            window_->set_title(cfg_.title);
            window_->set_cursor(cursor_handle_for(cfg_.cursor));
        }
        window_->geometry(view_, clip_, shown_);
        if (window_mode_)
            native_window_.store(window_->handle());
        if (focus_pending_.exchange(false))
            window_->focus();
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
    native_window_.store(nullptr);
    event_queue_.close();
    render_queue_.close();
    running_.store(false);
    SetEvent(ready_.get());
    SetEvent(exited_.get());
    current_ = nullptr;
}

inline void runtime_visualizer::impl_t::render_main(rect initial) noexcept
{
    current_ = this;
    bool initialized = false;
    try
    {
        surface_ = std::make_unique<guiprobe::platform::surface>(window_->handle());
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
        init_ok_.store(true);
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

// ---- 共享纹理帧槽静态工具 ----

inline bool runtime_visualizer::frame_slot::supported(std::uint64_t* address) noexcept
{
    using atomic_slot = std::atomic_ref<std::uint64_t>;
    if (!address || reinterpret_cast<std::uintptr_t>(address) % atomic_slot::required_alignment != 0)
        return false;
    if constexpr (atomic_slot::is_always_lock_free)
        return true;
    else
        return atomic_slot(*address).is_lock_free();
}

inline bool runtime_visualizer::frame_slot::acquire(std::uint64_t* address, unsigned int& texture,
                                                    int& width, int& height)
{
    if (!address)
        return false;
    std::atomic_ref<std::uint64_t> word(*address);
    auto value = word.load(std::memory_order_acquire);
    while ((value & texture_mask) != 0 && (value & state_mask) == idle)
    {
        if (word.compare_exchange_weak(value, value | current, std::memory_order_acq_rel, std::memory_order_acquire))
        {
            texture = static_cast<unsigned int>(value & texture_mask);
            width = static_cast<int>((value >> width_shift) & size_mask);
            height = static_cast<int>((value >> height_shift) & size_mask);
            return true;
        }
    }
    return false;
}

inline void runtime_visualizer::frame_slot::release(std::uint64_t* address)
{
    if (address)
        std::atomic_ref<std::uint64_t>(*address).fetch_and(~state_mask, std::memory_order_release);
}

// ---- 公开接口转发 ----

inline runtime_visualizer::runtime_visualizer() : impl(std::make_unique<impl_t>()) {}

inline runtime_visualizer::~runtime_visualizer()
{
    if (impl)
        impl->destroy();
}

inline bool runtime_visualizer::initialize(surface_mode mode, bool sync_wait)
{
    return impl->initialize(mode, sync_wait);
}

inline void runtime_visualizer::destroy()
{
    impl->destroy();
}

inline void runtime_visualizer::wait_exit()
{
    impl->wait_exit();
}

inline bool runtime_visualizer::running() const
{
    return impl->running();
}

inline void runtime_visualizer::set_parent_window(void* parent_window)
{
    impl->set_parent_window(parent_window);
}

inline void runtime_visualizer::set_rect(int x, int y, int width, int height)
{
    impl->set_rect(x, y, width, height);
}

inline void runtime_visualizer::set_visible(bool visible)
{
    impl->set_visible(visible);
}

inline void runtime_visualizer::set_title(const char* title)
{
    impl->set_title(title);
}

inline void runtime_visualizer::set_focus()
{
    impl->set_focus();
}

inline void runtime_visualizer::set_cursor_shape(cursor_shape shape)
{
    impl->set_cursor_shape(shape);
}

inline void runtime_visualizer::set_display_scale(float scale)
{
    impl->set_display_scale(scale);
}

inline void runtime_visualizer::request_redraw()
{
    impl->request_redraw();
}

inline void runtime_visualizer::host_frame()
{
    impl->host_frame();
}

inline void runtime_visualizer::enqueue_event(std::function<void()> func)
{
    impl->enqueue_event(std::move(func));
}

inline void runtime_visualizer::enqueue_render(std::function<void()> func)
{
    impl->enqueue_render(std::move(func));
}

inline void runtime_visualizer::register_initialize(std::function<void()> func)
{
    impl->register_initialize(std::move(func));
}

inline void runtime_visualizer::register_render(std::function<void(const frame_target& target)> func)
{
    impl->register_render(std::move(func));
}

inline void runtime_visualizer::register_destroy(std::function<void()> func)
{
    impl->register_destroy(std::move(func));
}

inline void runtime_visualizer::register_frame_ready(std::function<void()> func)
{
    impl->register_frame_ready(std::move(func));
}

inline void runtime_visualizer::register_resize(std::function<void(int width, int height)> func)
{
    impl->register_resize(std::move(func));
}

inline void runtime_visualizer::register_close(std::function<bool()> func)
{
    impl->register_close(std::move(func));
}

inline void runtime_visualizer::register_cursor_shape(std::function<void(cursor_shape shape)> func)
{
    impl->register_cursor_shape(std::move(func));
}

inline void runtime_visualizer::register_mouse_button(
    std::function<void(int button, int action, double x, double y, int mods)> func)
{
    impl->register_mouse_button(std::move(func));
}

inline void runtime_visualizer::register_cursor_pos(std::function<void(double x, double y)> func)
{
    impl->register_cursor_pos(std::move(func));
}

inline void runtime_visualizer::register_cursor_enter(std::function<void(bool entered)> func)
{
    impl->register_cursor_enter(std::move(func));
}

inline void runtime_visualizer::register_scroll(std::function<void(double dx, double dy, int mods)> func)
{
    impl->register_scroll(std::move(func));
}

inline void runtime_visualizer::register_key(std::function<void(int key, int scancode, int action, int mods)> func)
{
    impl->register_key(std::move(func));
}

inline void runtime_visualizer::register_char(std::function<void(unsigned int codepoint)> func)
{
    impl->register_char(std::move(func));
}

inline void runtime_visualizer::register_focus(std::function<void(bool focused)> func)
{
    impl->register_focus(std::move(func));
}

inline void runtime_visualizer::register_drop(
    std::function<void(int count, const char* const* paths, double x, double y)> func)
{
    impl->register_drop(std::move(func));
}

inline void runtime_visualizer::post_mouse_button(int button, int action, double x, double y, int mods)
{
    impl->post_mouse_button(button, action, x, y, mods);
}

inline void runtime_visualizer::post_cursor_pos(double x, double y)
{
    impl->post_cursor_pos(x, y);
}

inline void runtime_visualizer::post_cursor_enter(bool entered)
{
    impl->post_cursor_enter(entered);
}

inline void runtime_visualizer::post_scroll(double dx, double dy, int mods)
{
    impl->post_scroll(dx, dy, mods);
}

inline void runtime_visualizer::post_key(int key, int scancode, int action, int mods)
{
    impl->post_key(key, scancode, action, mods);
}

inline void runtime_visualizer::post_char(unsigned int codepoint)
{
    impl->post_char(codepoint);
}

inline void runtime_visualizer::post_focus(bool focused)
{
    impl->post_focus(focused);
}

inline void runtime_visualizer::post_drop(int count, const char* const* paths, double x, double y)
{
    impl->post_drop(count, paths, x, y);
}

inline void* runtime_visualizer::native_window() const
{
    return impl->native_window();
}

inline float runtime_visualizer::display_scale() const
{
    return impl->display_scale();
}

inline const runtime_visualizer::frame_target& runtime_visualizer::current_target() const
{
    return impl->current_target();
}

inline std::uint64_t* runtime_visualizer::frame_slot_address() const
{
    return impl->frame_slot_address();
}

inline void runtime_visualizer::enable_probe(probe_options options)
{
    impl->enable_probe(std::move(options));
}

inline void runtime_visualizer::register_probe_state(std::function<std::string()> func)
{
    impl->register_probe_state(std::move(func));
}

inline void runtime_visualizer::register_click_result(std::function<std::string()> func)
{
    impl->register_click_result(std::move(func));
}

#if GUIPROBE_ENABLE
#include "probe.inl"
#endif
