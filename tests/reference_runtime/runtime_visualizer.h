// 通用渲染运行时的参考实现，公开接口见 docs/runtime_visualizer.md 第二节

#pragma once

#include <cstdint>
#include <functional>
#include <memory>
#include <string>

struct runtime_visualizer
{
    // 初始化时选定，运行中不切换
    enum class surface_mode
    {
        window,   // 独立窗口或嵌入式子窗口
        texture,  // 宿主上下文共享的离屏纹理
        offscreen // 隐藏窗口载体，仅渲染到内部 FBO
    };

    enum class cursor_shape
    {
        arrow,       // 默认箭头
        text_input,  // 文本输入
        crosshair,   // 十字
        hand,        // 手形
        resize_all,  // 全方向移动
        resize_ns,   // 上下缩放
        resize_ew,   // 左右缩放
        resize_nesw, // 右上左下缩放
        resize_nwse, // 左上右下缩放
        not_allowed, // 禁止
        hidden       // 隐藏
    };

    // 只在本实例的渲染上下文中使用，不假定默认帧缓冲为渲染目标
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

    runtime_visualizer();
    ~runtime_visualizer();
    runtime_visualizer(const runtime_visualizer&) = delete;
    runtime_visualizer& operator=(const runtime_visualizer&) = delete;

    // ---- 生命周期 ----

    // 纹理模式要求调用线程已绑定宿主 OpenGL 上下文；离屏模式不需要宿主上下文
    // 同步等待时返回初始化结果；异步时返回启动结果，后续失败记录日志
    bool initialize(surface_mode mode = surface_mode::window, bool sync_wait = true);

    // 主动停止并等待内部线程退出，可重复调用
    void destroy();

    // 仅等待自然退出，不主动停止
    void wait_exit();

    // 运行中不等于初始化已完成
    bool running() const;

    // ---- 窗口与渲染区域 ----
    // 父窗口、矩形、显隐可在初始化前设置，运行中异步生效

    // 仅窗口模式：传入 HWND 或 X11 窗口标识，空指针表示独立窗口
    void set_parent_window(void* parent_window);

    // 单位为物理像素，独立窗口使用屏幕坐标，子窗口使用父客户区坐标
    // 宽高为渲染区域尺寸，纹理模式忽略位置，宽高非正时暂停出帧
    void set_rect(int x, int y, int width, int height);

    // 隐藏时暂停出帧，纹理模式保留最后一帧
    void set_visible(bool visible);

    // 仅独立窗口，返回前拷贝 UTF-8 标题
    void set_title(const char* title);

    // 仅窗口模式，请求键盘焦点
    void set_focus();

    // 所有模式都会通知宿主；窗口模式同时更新系统光标
    void set_cursor_shape(cursor_shape shape);

    // 所有模式可设置；窗口/离屏的系统缩放变化会覆盖手动值
    void set_display_scale(float scale);

    // 开启后每帧完成后自动继续渲染
    void set_continuous_render(bool auto_render);

    // ---- 任务与重绘 ----
    // 以下接口可从任意线程调用；同步执行接口不能在目标线程内调用

    // 多次请求可合并，立即请求一帧
    void request_redraw();

    // 投递到事件线程执行，不等待；不用于耗时工作
    void enqueue_event(std::function<void()> func);

    // 投递到渲染线程，在下一次绘制前执行，不等待
    void enqueue_render(std::function<void()> func);

    // 在事件线程同步执行并等待完成；不能在事件线程内调用
    // 运行中调用；未运行或空函数直接跳过，回调异常会传播到调用线程
    void execture_event(std::function<void()> func);

    // 在渲染线程同步执行并等待完成；不能在渲染线程内调用
    // 运行中调用；未运行或空函数直接跳过，回调异常会传播到调用线程
    void execture_render(std::function<void()> func);

    // ---- 生命周期与渲染回调 ----
    // 所有回调在初始化前注册，运行中不得再注册
    // 同一类回调可注册多个，按注册顺序依次调用；空函数忽略
    // 回调异常会跳过本次剩余的同类型回调并停止运行时；destroy 回调的异常仅记录日志
    // initialize/render/destroy/resize/frame_ready 在渲染线程执行

    // 上下文及内部资源就绪后调用
    void register_initialize(std::function<void()> func);

    // 开启 ImGui 时在 NewFrame 和 Render 之间调用
    void register_render(std::function<void(const frame_target& target)> func);

    // 释放上下文之前调用，允许清理用户的 OpenGL 资源
    void register_destroy(std::function<void()> func);

    // 窗口交换缓冲或共享纹理发布后通知，不表示宿主已消费
    void register_frame_ready(std::function<void()> func);

    // 渲染尺寸已由内部更新，回调仅作通知
    void register_resize(std::function<void(int width, int height)> func);

    // 在事件线程执行，通知宿主更新光标
    void register_cursor_shape(std::function<void(cursor_shape shape)> func);

    // ---- 输入回调 ----
    // 在事件线程执行
    // 坐标原点在渲染区域左上角，单位为物理像素
    // 按键、鼠标按钮、动作和修饰键取值与 GLFW 一致，不依赖 GLFW
    // 动作：0 释放，1 按下，2 重复；鼠标：0 左键，1 右键，2 中键

    void register_mouse_button(std::function<void(int button, int action, double x, double y, int mods)> func);
    void register_cursor_pos(std::function<void(double x, double y)> func);
    void register_cursor_enter(std::function<void(bool entered)> func);
    void register_scroll(std::function<void(double dx, double dy, int mods)> func);
    void register_key(std::function<void(int key, int scancode, int action, int mods)> func);

    // 字符为 Unicode 码点
    void register_char(std::function<void(unsigned int codepoint)> func);
    void register_focus(std::function<void(bool focused)> func);

    // 路径使用 UTF-8，指针仅在回调期间有效
    void register_drop(std::function<void(int count, const char* const* paths, double x, double y)> func);

    // ---- 输入投递 ----
    // 所有模式均支持任意线程异步投递，纹理/离屏模式由宿主转发

    void post_mouse_button(int button, int action, double x, double y, int mods);
    void post_cursor_pos(double x, double y);
    void post_cursor_enter(bool entered);
    void post_scroll(double dx, double dy, int mods);
    void post_key(int key, int scancode, int action, int mods);
    void post_char(unsigned int codepoint);
    void post_focus(bool focused);

    // 返回前拷贝全部路径字符串
    void post_drop(int count, const char* const* paths, double x, double y);

    // ---- 状态查询 ----

    // 任意线程查询；纹理/离屏模式或窗口无效时返回空指针
    void* native_window() const;
    float display_scale() const;

    // 仅渲染线程访问，最近一次使用的目标
    const frame_target& current_target() const;

    // ---- 共享纹理 ----

    // 静态工具，不存储帧数据。共享存储只有一个 64 位无符号整数
    struct frame_slot
    {
        static constexpr std::uint64_t texture_mask = 0xFFFFFFFFull;
        static constexpr std::uint64_t size_mask = 0x7FFFull;

        static constexpr int width_shift = 32;
        static constexpr int height_shift = 47;
        static constexpr int state_shift = 62;

        static constexpr std::uint64_t state_mask = 3ull << state_shift;
        static constexpr std::uint64_t idle = 0;
        static constexpr std::uint64_t current = 1ull << state_shift;
        static constexpr std::uint64_t previous = 2ull << state_shift;

        // 检查帧槽地址对齐及无锁 64 位原子操作支持
        static bool supported(std::uint64_t* address) noexcept;

        // 原子取得并占用最新帧，失败时不修改输出参数
        static bool acquire(std::uint64_t* address, unsigned int& texture, int& width, int& height);

        // 每次成功取得后恰好归还一次，调用前须确认 GPU 已用完纹理
        static void release(std::uint64_t* address);
    };

    // 仅纹理模式，窗口/离屏模式返回空指针
    // 位 0~31 为纹理名，32~46 为宽，47~61 为高，62~63 为消费状态
    // 地址在对象析构前稳定；宿主只通过上述工具取得和归还帧
    std::uint64_t* frame_slot_address() const;

    // ---- 运行时探针 ----

    // 在 initialize 之前开启本机探针；只支持 main 表面。
    void enable_probe(probe_options options);

    // 渲染完成后同步读取 UTF-8 JSON 对象字符串。
    void register_probe_state(std::function<std::string()> func);

    // 返回最后一次点击命中的业务路径，空字符串表示确认未命中。
    void register_click_result(std::function<std::string()> func);

private:
    struct impl_t;
    std::unique_ptr<impl_t> impl;
};

#include <glad/glad.h>
#include <spdlog/spdlog.h>
#include <tbb/concurrent_queue.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <exception>
#include <latch>
#include <mutex>
#include <stdexcept>
#include <string>
#include <string_view>
#include <thread>
#include <unordered_map>
#include <utility>
#include <vector>

#ifdef _WIN32
    #ifndef NOMINMAX
        #define NOMINMAX
    #endif
    #include <windows.h>

    #include <dwmapi.h>
    #include <shellapi.h>

    #include <windowsx.h>
#else
    #include <GL/glx.h>

    #include <X11/XKBlib.h>
    #include <X11/Xatom.h>
    #include <X11/Xutil.h>
    #include <X11/cursorfont.h>
    #include <X11/keysym.h>

    #include <sys/eventfd.h>

    #include <cerrno>
    #include <cstdlib>
    #include <poll.h>
    #include <unistd.h>
#endif

inline bool runtime_visualizer::frame_slot::supported(std::uint64_t* p) noexcept
{
    if (!p || reinterpret_cast<std::uintptr_t>(p) % std::atomic_ref<std::uint64_t>::required_alignment)
        return false;
    return std::atomic_ref<std::uint64_t>::is_always_lock_free || std::atomic_ref<std::uint64_t>(*p).is_lock_free();
}

inline bool runtime_visualizer::frame_slot::acquire(std::uint64_t* p, unsigned int& texture, int& width, int& height)
{
    // 只接受已经通过初始化检查、且仍在有效期内的帧槽地址
    if (!p)
        return false;
    std::atomic_ref<std::uint64_t> word(*p);
    auto v = word.load(std::memory_order_acquire);
    while ((v & texture_mask) != 0 && (v & state_mask) == idle)
    {
        if (word.compare_exchange_weak(v, v | current, std::memory_order_acq_rel, std::memory_order_acquire))
        {
            texture = static_cast<unsigned int>(v & texture_mask);
            width = static_cast<int>((v >> width_shift) & size_mask);
            height = static_cast<int>((v >> height_shift) & size_mask);
            return true;
        }
    }
    return false;
}

inline void runtime_visualizer::frame_slot::release(std::uint64_t* p)
{
    // 必须与成功的取得一一配对；这里只清状态，不写回旧纹理名
    if (p)
        std::atomic_ref<std::uint64_t>(*p).fetch_and(~state_mask, std::memory_order_release);
}

struct platform_window_state
{
    void* parent = nullptr;
    int x = 0, y = 0, w = 800, h = 600;
    bool visible = true;
    std::string title = "OpenGL";
    runtime_visualizer::cursor_shape cursor = runtime_visualizer::cursor_shape::arrow;
    float scale = 1.0f;

    bool shown() const { return visible && w > 0 && h > 0; }
};

struct platform_detail
{
    platform_window_state state;
    runtime_visualizer::surface_mode mode = runtime_visualizer::surface_mode::window;
    std::atomic<void*> native_handle{ nullptr };

    std::function<void(int, int, bool)> on_size;
    std::function<void(float)> on_dpi;
    std::function<void()> on_close;
    std::function<void()> on_stop;
    std::function<void()> on_redraw;

    std::function<void(int, int, double, double, int)> on_mouse_button;
    std::function<void(double, double)> on_cursor_pos;
    std::function<void(bool)> on_cursor_enter;
    std::function<void(double, double, int)> on_scroll;
    std::function<void(int, int, int, int)> on_key;
    std::function<void(unsigned int)> on_char;
    std::function<void(bool)> on_focus;
    std::function<void(std::vector<std::string>, double, double)> on_drop;
    std::function<void(bool)> on_cancel_input;

    static void require(bool ok, const char* message)
    {
        if (!ok)
            throw std::runtime_error(message);
    }

    void* native_window() const { return native_handle.load(std::memory_order_acquire); }

#ifdef _WIN32
    HANDLE signal = nullptr;
    HWND hwnd = nullptr;
    HDC dc = nullptr;
    HGLRC context = nullptr;
    PIXELFORMATDESCRIPTOR format{};
    int pixel_format = 0;
    std::wstring class_name;
    bool tracking = false;
    unsigned held = 0, surrogate = 0;

    ~platform_detail()
    {
        if (signal)
            CloseHandle(signal);
    }

    void make_signal()
    {
        signal = CreateEventW(nullptr, FALSE, FALSE, nullptr);
        require(signal != nullptr, "创建事件线程唤醒对象失败");
    }
    void wake_event()
    {
        if (signal)
            SetEvent(signal);
    }

    static void* proc(const char* name)
    {
        auto p = wglGetProcAddress(name);
        auto n = reinterpret_cast<std::intptr_t>(p);
        if (n >= -1 && n <= 3)
            p = GetProcAddress(GetModuleHandleW(L"opengl32.dll"), name);
        return reinterpret_cast<void*>(p);
    }

    static HGLRC create_gl(HDC device, HGLRC shared)
    {
        using create_fn = HGLRC(WINAPI*)(HDC, HGLRC, const int*);
        auto create = reinterpret_cast<create_fn>(proc("wglCreateContextAttribsARB"));
        if (!create)
            return nullptr;
        // 主版本、次版本、核心配置
        const int attrs[] = { 0x2091, 4, 0x2092, 3, 0x9126, 1, 0 };
        return create(device, shared, attrs);
    }

    void share()
    {
        HDC host = wglGetCurrentDC();
        HGLRC gl = wglGetCurrentContext();
        require(host && gl, "当前线程未绑定宿主 WGL 上下文");
        pixel_format = GetPixelFormat(host);
        require(pixel_format && DescribePixelFormat(host, pixel_format, sizeof(format), &format), "读取宿主像素格式失败");
        context = create_gl(host, gl);
        require(context != nullptr, "创建 WGL 共享上下文失败");
    }

    static std::wstring wide(const std::string& text)
    {
        if (text.empty())
            return {};
        int n = MultiByteToWideChar(CP_UTF8, 0, text.data(), int(text.size()), nullptr, 0);
        std::wstring out(n, L'\0');
        MultiByteToWideChar(CP_UTF8, 0, text.data(), int(text.size()), out.data(), n);
        return out;
    }

    void create_surface(runtime_visualizer::surface_mode surface)
    {
        mode = surface;
        const bool shared = mode == runtime_visualizer::surface_mode::texture;
        const bool hidden = mode == runtime_visualizer::surface_mode::offscreen;
        const bool off = shared || hidden;
        auto parent = hidden ? nullptr : static_cast<HWND>(state.parent);
        require(off || !parent || IsWindow(parent), "父窗口无效");
        class_name = L"rv_" + std::to_wstring(reinterpret_cast<std::uintptr_t>(this));
        WNDCLASSW wc{};
        wc.style = CS_OWNDC;
        wc.hInstance = GetModuleHandleW(nullptr);
        wc.lpfnWndProc = off ? DefWindowProcW : wndproc;
        wc.lpszClassName = class_name.c_str();
        require(RegisterClassW(&wc) != 0, "注册窗口类失败");
        DWORD style = WS_OVERLAPPEDWINDOW;
        HWND owner_window = parent;
        DWORD ex_style = WS_EX_NOPARENTNOTIFY;
        if (shared)
        {
            style = WS_POPUP;
            owner_window = HWND_MESSAGE;
        }
        else if (hidden)
        {
            style = WS_OVERLAPPEDWINDOW;
            owner_window = nullptr;
            ex_style |= WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW;
        }
        else if (parent != nullptr)
        {
            style = WS_CHILD;
        }
        hwnd = CreateWindowExW(ex_style, wc.lpszClassName, L"", style | WS_CLIPSIBLINGS | WS_CLIPCHILDREN, 0, 0, 1, 1, owner_window, nullptr, wc.hInstance, this);
        require(hwnd != nullptr, "创建原生窗口失败");
        dc = GetDC(hwnd);
        require(dc != nullptr, "获取窗口设备上下文失败");
        if (!shared)
        {
            format.nSize = sizeof(format);
            format.nVersion = 1;
            format.dwFlags = PFD_DRAW_TO_WINDOW | PFD_SUPPORT_OPENGL | PFD_DOUBLEBUFFER;
            format.iPixelType = PFD_TYPE_RGBA;
            format.cColorBits = 32;
            format.cAlphaBits = 8;
            pixel_format = ChoosePixelFormat(dc, &format);
        }
        require(pixel_format && SetPixelFormat(dc, pixel_format, &format), "设置像素格式失败");
        if (shared)
        {
            on_size(state.w, state.h, state.shown());
            return;
        }

        HGLRC temp = wglCreateContext(dc);
        require(temp != nullptr, "创建临时 WGL 上下文失败");
        if (wglMakeCurrent(dc, temp))
        {
            context = create_gl(dc, nullptr);
            wglMakeCurrent(nullptr, nullptr);
        }
        wglDeleteContext(temp);
        require(context != nullptr, "创建 OpenGL 4.3 核心上下文失败");
        if (hidden)
        {
            on_dpi(float(GetDpiForWindow(hwnd)) / 96.0f);
            on_size(state.w, state.h, state.shown());
            return;
        }
        native_handle.store(hwnd, std::memory_order_release);
        DragAcceptFiles(hwnd, TRUE);
        apply_title();
        apply_rect();
    }

    void bind()
    {
        require(wglMakeCurrent(dc, context) != FALSE, "绑定 WGL 上下文失败");
        using interval_fn = BOOL(WINAPI*)(int);
        if (native_handle.load())
            if (auto interval = reinterpret_cast<interval_fn>(proc("wglSwapIntervalEXT")))
                interval(0);
    }
    void unbind() { wglMakeCurrent(nullptr, nullptr); }
    void swap() { require(SwapBuffers(dc) != FALSE, "窗口交换缓冲失败"); }

    void dispose()
    {
        native_handle.store(nullptr, std::memory_order_release);
        if (context)
            wglDeleteContext(context);
        context = nullptr;
        if (hwnd && IsWindow(hwnd))
        {
            if (dc)
                ReleaseDC(hwnd, dc);
            ShowWindow(hwnd, SW_HIDE);
            if (mode != runtime_visualizer::surface_mode::texture && GetParent(hwnd))
                SetParent(hwnd, nullptr);
            DestroyWindow(hwnd);
        }
        dc = nullptr;
        hwnd = nullptr;
        if (!class_name.empty())
            UnregisterClassW(class_name.c_str(), GetModuleHandleW(nullptr));
    }

    void cursor()
    {
        // 系统光标资源编号按公开枚举顺序排列
        static constexpr int ids[] = { 32512, 32513, 32515, 32649, 32646, 32645, 32644, 32643, 32642, 32648, 0 };
        int id = ids[static_cast<unsigned>(state.cursor)];
        SetCursor(id ? LoadCursorW(nullptr, MAKEINTRESOURCEW(id)) : nullptr);
    }
    void focus_window()
    {
        if (native_handle.load())
            SetFocus(hwnd);
    }

    void report_size()
    {
        RECT r{};
        if (!GetClientRect(hwnd, &r))
            return;
        on_dpi(float(GetDpiForWindow(hwnd)) / 96.0f);
        on_size(r.right, r.bottom, state.shown() && !IsIconic(hwnd));
    }

    void apply_title()
    {
        if (!native_handle.load())
            return;
        if (!state.parent)
            SetWindowTextW(hwnd, wide(state.title).c_str());
    }

    void apply_rect()
    {
        if (native_handle.load())
            apply_position();
        else
            on_size(state.w, state.h, state.shown());
    }

    void apply_visible()
    {
        if (!native_handle.load())
        {
            on_size(state.w, state.h, state.shown());
            return;
        }
        ShowWindow(hwnd, state.shown() ? SW_SHOWNOACTIVATE : SW_HIDE);
        report_size();
    }

    void apply_parent()
    {
        if (!native_handle.load())
            return;
        auto parent_hwnd = static_cast<HWND>(state.parent);
        require(!parent_hwnd || IsWindow(parent_hwnd), "切换目标父窗口无效");
        ShowWindow(hwnd, SW_HIDE);
        const DWORD style = (state.parent ? WS_CHILD : WS_OVERLAPPEDWINDOW) | WS_CLIPSIBLINGS | WS_CLIPCHILDREN;
        if (parent_hwnd)
            SetWindowLongPtrW(hwnd, GWL_STYLE, style);
        SetLastError(0);
        auto old = SetParent(hwnd, parent_hwnd);
        require(old || GetLastError() == 0, "切换父窗口失败");
        if (!parent_hwnd)
            SetWindowLongPtrW(hwnd, GWL_STYLE, style);
        apply_title();
        apply_position();
    }

    void apply_cursor()
    {
        if (!native_handle.load())
            return;
        if (tracking)
            cursor();
    }

    void apply_position()
    {
        const DWORD style = (state.parent ? WS_CHILD : WS_OVERLAPPEDWINDOW) | WS_CLIPSIBLINGS | WS_CLIPCHILDREN;
        RECT r{ 0, 0, std::max(state.w, 1), std::max(state.h, 1) };
        if (!state.parent)
            AdjustWindowRectExForDpi(&r, style, FALSE, WS_EX_NOPARENTNOTIFY, GetDpiForWindow(hwnd));
        SetWindowPos(hwnd, nullptr, state.x, state.y, r.right - r.left, r.bottom - r.top, SWP_NOZORDER | SWP_NOACTIVATE | SWP_FRAMECHANGED | (state.shown() ? SWP_SHOWWINDOW : SWP_HIDEWINDOW));
        report_size();
    }

    static int mods()
    {
        auto down = [](int v) { return (GetKeyState(v) & 0x8000) != 0; };
        return down(VK_SHIFT) | (down(VK_CONTROL) << 1) | (down(VK_MENU) << 2) | ((down(VK_LWIN) || down(VK_RWIN)) << 3);
    }

    static int keycode(int v, int scan)
    {
        if ((v >= 'A' && v <= 'Z') || (v >= '0' && v <= '9') || v == ' ')
            return v;
        if (v >= VK_F1 && v <= VK_F24)
            return 290 + v - VK_F1;
        if (v >= VK_NUMPAD0 && v <= VK_NUMPAD9)
            return 320 + v - VK_NUMPAD0;
        bool ext = (scan & 256) != 0;
        if (v == VK_RETURN && ext)
            return 335;
        if (v == VK_SHIFT)
            return (scan & 255) == 54 ? 344 : 340;
        if (v == VK_CONTROL)
            return ext ? 345 : 341;
        if (v == VK_MENU)
            return ext ? 346 : 342;
        static constexpr int map[][2] = { { VK_ESCAPE, 256 },   { VK_RETURN, 257 },   { VK_TAB, 258 },      { VK_BACK, 259 },      { VK_INSERT, 260 }, { VK_DELETE, 261 },  { VK_RIGHT, 262 },
                                          { VK_LEFT, 263 },     { VK_DOWN, 264 },     { VK_UP, 265 },       { VK_PRIOR, 266 },     { VK_NEXT, 267 },   { VK_HOME, 268 },    { VK_END, 269 },
                                          { VK_CAPITAL, 280 },  { VK_SCROLL, 281 },   { VK_NUMLOCK, 282 },  { VK_SNAPSHOT, 283 },  { VK_PAUSE, 284 },  { VK_DECIMAL, 330 }, { VK_DIVIDE, 331 },
                                          { VK_MULTIPLY, 332 }, { VK_SUBTRACT, 333 }, { VK_ADD, 334 },      { VK_LWIN, 343 },      { VK_RWIN, 347 },   { VK_APPS, 348 },    { VK_OEM_1, 59 },
                                          { VK_OEM_PLUS, 61 },  { VK_OEM_COMMA, 44 }, { VK_OEM_MINUS, 45 }, { VK_OEM_PERIOD, 46 }, { VK_OEM_2, 47 },   { VK_OEM_3, 96 },    { VK_OEM_4, 91 },
                                          { VK_OEM_5, 92 },     { VK_OEM_6, 93 },     { VK_OEM_7, 39 } };
        for (auto [vk, code] : map)
            if (vk == v)
                return code;
        return -1;
    }

    void dropped(HDROP handle)
    {
        struct guard
        {
            HDROP h;
            ~guard() { DragFinish(h); }
        } release{ handle };
        POINT pt{};
        DragQueryPoint(handle, &pt);
        std::vector<std::string> paths;
        UINT count = DragQueryFileW(handle, 0xffffffffu, nullptr, 0);
        for (UINT i = 0; i < count; ++i)
        {
            UINT n = DragQueryFileW(handle, i, nullptr, 0);
            std::wstring path(n + 1, L'\0');
            DragQueryFileW(handle, i, path.data(), n + 1);
            int len = WideCharToMultiByte(CP_UTF8, 0, path.data(), n, nullptr, 0, nullptr, nullptr);
            std::string utf8(len, '\0');
            WideCharToMultiByte(CP_UTF8, 0, path.data(), n, utf8.data(), len, nullptr, nullptr);
            paths.push_back(std::move(utf8));
        }
        on_drop(std::move(paths), pt.x, pt.y);
    }

    static LRESULT CALLBACK wndproc(HWND h, UINT msg, WPARAM w, LPARAM l)
    {
        if (msg == WM_NCCREATE)
            SetWindowLongPtrW(h, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(reinterpret_cast<CREATESTRUCTW*>(l)->lpCreateParams));
        auto* s = reinterpret_cast<platform_detail*>(GetWindowLongPtrW(h, GWLP_USERDATA));
        if (s && s->hwnd)
        {
            try
            {
                return s->message(h, msg, w, l);
            }
            catch (...)
            {
                SPDLOG_ERROR("窗口消息处理失败");
                s->on_stop();
                return 0;
            }
        }
        return DefWindowProcW(h, msg, w, l);
    }

    LRESULT message(HWND h, UINT msg, WPARAM w, LPARAM l)
    {
        switch (msg)
        {
            case WM_ERASEBKGND: return 1;
            case WM_PAINT:
                ValidateRect(h, nullptr);
                on_redraw();
                return 0;
            case WM_CLOSE: on_close(); return 0;
            case WM_DESTROY:
                on_stop();
                native_handle.store(nullptr, std::memory_order_release);
                return 0;
            case WM_SIZE: report_size(); return 0;
            case WM_DPICHANGED:
                if (!state.parent)
                {
                    auto r = reinterpret_cast<RECT*>(l);
                    SetWindowPos(h, nullptr, r->left, r->top, r->right - r->left, r->bottom - r->top, SWP_NOACTIVATE | SWP_NOZORDER);
                }
                report_size();
                return 0;
            case WM_SETCURSOR:
                if (LOWORD(l) == HTCLIENT)
                {
                    cursor();
                    return TRUE;
                }
                break;
            case WM_SETFOCUS: on_focus(true); return 0;
            case WM_KILLFOCUS:
                surrogate = held = 0;
                if (GetCapture() == h)
                    ReleaseCapture();
                on_focus(false);
                return 0;
            case WM_MOUSEMOVE:
                if (!tracking)
                {
                    TRACKMOUSEEVENT t{ sizeof(t), TME_LEAVE, h, 0 };
                    tracking = TrackMouseEvent(&t) != FALSE;
                    on_cursor_enter(true);
                }
                on_cursor_pos(GET_X_LPARAM(l), GET_Y_LPARAM(l));
                return 0;
            case WM_MOUSELEAVE:
                tracking = false;
                on_cursor_enter(false);
                return 0;
            case WM_LBUTTONDOWN:
            case WM_LBUTTONUP:
            case WM_RBUTTONDOWN:
            case WM_RBUTTONUP:
            case WM_MBUTTONDOWN:
            case WM_MBUTTONUP:
            case WM_XBUTTONDOWN:
            case WM_XBUTTONUP:
                {
                    int b = msg <= WM_LBUTTONUP ? 0 : msg <= WM_RBUTTONUP ? 1 : msg <= WM_MBUTTONUP ? 2 : (GET_XBUTTON_WPARAM(w) == XBUTTON1 ? 3 : 4);
                    bool down = msg == WM_LBUTTONDOWN || msg == WM_RBUTTONDOWN || msg == WM_MBUTTONDOWN || msg == WM_XBUTTONDOWN;
                    if (down)
                    {
                        SetFocus(h);
                        if (!held)
                            SetCapture(h);
                        held |= 1u << b;
                    }
                    else
                        held &= ~(1u << b);
                    on_mouse_button(b, down, GET_X_LPARAM(l), GET_Y_LPARAM(l), mods());
                    if (!held && GetCapture() == h)
                        ReleaseCapture();
                    return b >= 3 ? TRUE : 0;
                }
            case WM_CAPTURECHANGED:
                if (held)
                    on_cancel_input(false);
                held = 0;
                return 0;
            case WM_MOUSEWHEEL:
            case WM_MOUSEHWHEEL:
                {
                    double step = double(GET_WHEEL_DELTA_WPARAM(w)) / WHEEL_DELTA;
                    on_scroll(msg == WM_MOUSEHWHEEL ? step : 0, msg == WM_MOUSEWHEEL ? step : 0, mods());
                    return 0;
                }
            case WM_KEYDOWN:
            case WM_SYSKEYDOWN:
            case WM_KEYUP:
            case WM_SYSKEYUP:
                {
                    int scan = (l >> 16) & 511;
                    int a = (msg == WM_KEYUP || msg == WM_SYSKEYUP) ? 0 : (l & (1u << 30)) ? 2 : 1;
                    on_key(keycode(int(w), scan), scan, a, mods());
                    break;
                }
            case WM_CHAR:
                {
                    unsigned c = unsigned(w);
                    if (c >= 0xd800 && c <= 0xdbff)
                    {
                        surrogate = c;
                        return 0;
                    }
                    if (c >= 0xdc00 && c <= 0xdfff && surrogate)
                        c = 0x10000 + ((surrogate - 0xd800) << 10) + c - 0xdc00;
                    surrogate = 0;
                    on_char(c);
                    return 0;
                }
            case WM_DROPFILES: dropped(reinterpret_cast<HDROP>(w)); return 0;
        }
        return DefWindowProcW(h, msg, w, l);
    }

    void pump()
    {
        require(MsgWaitForMultipleObjectsEx(1, &signal, INFINITE, QS_ALLINPUT, MWMO_INPUTAVAILABLE) != WAIT_FAILED, "等待窗口消息失败");
        MSG msg{};
        for (int i = 0; i < 256 && PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE); ++i)
        {
            if (msg.message == WM_QUIT)
                on_stop();
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
    }

    static void dispatch_sent()
    {
        MSG msg{};
        PeekMessageW(&msg, nullptr, 0, 0, PM_NOREMOVE | PM_QS_SENDMESSAGE);
    }

    void wait_initialized(std::latch& latch)
    {
        if (IsGUIThread(FALSE))
        {
            while (!latch.try_wait())
            {
                MsgWaitForMultipleObjectsEx(0, nullptr, 10, QS_SENDMESSAGE, MWMO_INPUTAVAILABLE);
                dispatch_sent();
            }
        }
    }

    void wait_worker(std::thread& worker)
    {
    #if defined(_MSC_VER)
        if (IsGUIThread(FALSE))
        {
            HANDLE handle = worker.native_handle();
            while (MsgWaitForMultipleObjectsEx(1, &handle, INFINITE, QS_SENDMESSAGE, MWMO_INPUTAVAILABLE) == WAIT_OBJECT_0 + 1)
                dispatch_sent();
        }
    #else
        (void)worker;
    #endif
    }

    void pace()
    {
        if (FAILED(DwmFlush()))
            std::this_thread::sleep_for(std::chrono::milliseconds(16));
    }

#else
    Display* x = nullptr;
    Display* gl = nullptr;
    GLXContext context = nullptr;
    GLXFBConfig config_id = nullptr;
    GLXDrawable drawable = 0;
    Window win = 0;
    Colormap cmap = 0;
    XIM im = nullptr;
    XIC ic = nullptr;
    int signal = -1, screen = 0;
    bool mapped = false;
    bool swap_sync = false;
    int client_w = 0, client_h = 0;
    std::array<bool, 256> pressed{};
    Atom wm_delete = 0, wm_protocols = 0;
    struct drag_state
    {
        Atom enter, position, status, drop, finished, selection, uri, copy, property;
        Window source = 0;
        int x = 0, y = 0;
    } drag{};

    ~platform_detail()
    {
        if (signal >= 0)
            ::close(signal);
    }

    void make_signal()
    {
        signal = eventfd(0, EFD_CLOEXEC | EFD_NONBLOCK);
        require(signal >= 0, "创建事件线程唤醒描述符失败");
    }
    void wake_event()
    {
        if (signal < 0)
            return;
        std::uint64_t one = 1;
        while (::write(signal, &one, sizeof(one)) < 0 && errno == EINTR) {}
    }

    static void* proc(const char* name) { return reinterpret_cast<void*>(glXGetProcAddressARB(reinterpret_cast<const GLubyte*>(name))); }
    bool extension(std::string_view name)
    {
        const char* ext = glXQueryExtensionsString(gl, screen);
        if (!ext)
            return false;
        return (" " + std::string(ext) + " ").find(" " + std::string(name) + " ") != std::string::npos;
    }

    void create_gl(GLXContext shared)
    {
        using fn = GLXContext (*)(Display*, GLXFBConfig, GLXContext, Bool, const int*);
        auto create = reinterpret_cast<fn>(proc("glXCreateContextAttribsARB"));
        require(create && extension("GLX_ARB_create_context") && extension("GLX_ARB_create_context_profile"), "缺少 GLX 核心上下文扩展");
        const int attrs[] = { 0x2091, 4, 0x2092, 3, 0x9126, 1, None };
        context = create(gl, config_id, shared, True, attrs);
        require(context != nullptr, "创建 OpenGL 4.3 核心上下文失败");
    }

    void share()
    {
        gl = glXGetCurrentDisplay();
        auto host = glXGetCurrentContext();
        require(gl && host, "当前线程未绑定宿主 GLX 上下文");
        int id = 0;
        require(glXQueryContext(gl, host, GLX_SCREEN, &screen) == Success && glXQueryContext(gl, host, GLX_FBCONFIG_ID, &id) == Success && id > 0, "读取宿主 GLX 配置失败");
        int count = 0;
        auto list = glXGetFBConfigs(gl, screen, &count);
        for (int i = 0; list && i < count; ++i)
        {
            int number = 0, types = 0;
            glXGetFBConfigAttrib(gl, list[i], GLX_FBCONFIG_ID, &number);
            glXGetFBConfigAttrib(gl, list[i], GLX_DRAWABLE_TYPE, &types);
            if (number == id && (types & GLX_PBUFFER_BIT))
                config_id = list[i];
        }
        if (list)
            XFree(list);
        require(config_id != nullptr, "宿主 GLX 配置不支持离屏缓冲");
        create_gl(host);
    }

    Atom atom(const char* name) { return XInternAtom(x, name, False); }
    Window parent_id() const { return state.parent ? static_cast<Window>(reinterpret_cast<std::uintptr_t>(state.parent)) : RootWindow(x, screen); }

    void create_surface(runtime_visualizer::surface_mode surface)
    {
        mode = surface;
        const bool hidden = mode == runtime_visualizer::surface_mode::offscreen;
        if (mode == runtime_visualizer::surface_mode::texture)
        {
            const int attrs[] = { GLX_PBUFFER_WIDTH, 1, GLX_PBUFFER_HEIGHT, 1, None };
            drawable = glXCreatePbuffer(gl, config_id, attrs);
            require(drawable != 0, "创建离屏缓冲失败");
            on_size(state.w, state.h, state.shown());
            return;
        }
        x = XOpenDisplay(nullptr);
        require(x != nullptr, "打开事件连接失败");
        screen = DefaultScreen(x);
        gl = XOpenDisplay(DisplayString(x));
        require(gl != nullptr, "打开渲染连接失败");
        const int attrs[] = { GLX_X_RENDERABLE,
                              True,
                              GLX_DRAWABLE_TYPE,
                              GLX_WINDOW_BIT,
                              GLX_RENDER_TYPE,
                              GLX_RGBA_BIT,
                              GLX_DOUBLEBUFFER,
                              True,
                              GLX_RED_SIZE,
                              8,
                              GLX_GREEN_SIZE,
                              8,
                              GLX_BLUE_SIZE,
                              8,
                              GLX_SAMPLE_BUFFERS,
                              0,
                              None };
        int count = 0;
        auto list = glXChooseFBConfig(gl, screen, attrs, &count);
        if (list && count)
            config_id = list[0];
        if (list)
            XFree(list);
        require(config_id != nullptr, "没有可用的 GLX 窗口配置");
        create_gl(nullptr);
        auto vi = glXGetVisualFromFBConfig(gl, config_id);
        require(vi != nullptr, "找不到 GLX 窗口视觉格式");
        XVisualInfo query{};
        query.visualid = vi->visualid;
        XFree(vi);
        vi = XGetVisualInfo(x, VisualIDMask, &query, &count);
        require(vi != nullptr, "事件连接无法匹配窗口视觉格式");
        cmap = XCreateColormap(x, RootWindow(x, screen), vi->visual, AllocNone);
        XSetWindowAttributes a{};
        a.colormap = cmap;
        a.border_pixel = 0;
        a.event_mask =
            hidden
                ? 0
                : (ExposureMask | StructureNotifyMask | FocusChangeMask | PointerMotionMask | ButtonPressMask | ButtonReleaseMask | KeyPressMask | KeyReleaseMask | EnterWindowMask | LeaveWindowMask);
        win = XCreateWindow(x, hidden ? RootWindow(x, screen) : parent_id(), hidden ? 0 : state.x, hidden ? 0 : state.y, std::max(state.w, 1), std::max(state.h, 1), 0, vi->depth, InputOutput,
                            vi->visual, CWColormap | CWBorderPixel | CWEventMask, &a);
        XFree(vi);
        require(win != 0, "创建 X11 窗口失败");
        drawable = win;
        if (auto value = XGetDefault(x, "Xft", "dpi"))
        {
            double scale = std::strtod(value, nullptr) / 96.0;
            if (scale > 0 && std::isfinite(scale))
                on_dpi(float(scale));
        }
        if (hidden)
        {
            XSync(x, False);
            on_size(state.w, state.h, state.shown());
            return;
        }
        wm_delete = atom("WM_DELETE_WINDOW");
        wm_protocols = atom("WM_PROTOCOLS");
        XSetWMProtocols(x, win, &wm_delete, 1);
        drag = { atom("XdndEnter"),     atom("XdndPosition"),  atom("XdndStatus"),     atom("XdndDrop"), atom("XdndFinished"),
                 atom("XdndSelection"), atom("text/uri-list"), atom("XdndActionCopy"), atom("_RV_DROP") };
        unsigned long version = 5;
        XChangeProperty(x, win, atom("XdndAware"), XA_ATOM, 32, PropModeReplace, reinterpret_cast<unsigned char*>(&version), 1);
        Bool detectable = False;
        XkbSetDetectableAutoRepeat(x, True, &detectable);
        im = XOpenIM(x, nullptr, nullptr, nullptr);
        if (im)
            ic = XCreateIC(im, XNInputStyle, XIMPreeditNothing | XIMStatusNothing, XNClientWindow, win, XNFocusWindow, win, nullptr);
        native_handle.store(reinterpret_cast<void*>(std::uintptr_t(win)), std::memory_order_release);
        apply_title();
        apply_cursor();
        apply_rect();
        XSync(x, False);
    }

    void bind()
    {
        require(glXMakeContextCurrent(gl, drawable, drawable, context) == True, "绑定 GLX 上下文失败");
        if (!native_handle.load())
            return;
        using ext_fn = void (*)(Display*, GLXDrawable, int);
        using mesa_fn = int (*)(unsigned);
        using sgi_fn = int (*)(int);
        auto ext = reinterpret_cast<ext_fn>(proc("glXSwapIntervalEXT"));
        auto mesa = reinterpret_cast<mesa_fn>(proc("glXSwapIntervalMESA"));
        auto sgi = reinterpret_cast<sgi_fn>(proc("glXSwapIntervalSGI"));
        if (extension("GLX_EXT_swap_control") && ext)
        {
            ext(gl, drawable, 1);
            swap_sync = true;
        }
        else if (extension("GLX_MESA_swap_control") && mesa && mesa(1) == 0)
        {
            swap_sync = true;
        }
        else if (extension("GLX_SGI_swap_control") && sgi && sgi(1) == 0)
        {
            swap_sync = true;
        }
        else
        {
            SPDLOG_WARN("无法设置 GLX 交换间隔，退回固定休眠限速");
        }
    }
    void unbind() { glXMakeContextCurrent(gl, None, None, nullptr); }
    void swap() { glXSwapBuffers(gl, drawable); }

    void dispose()
    {
        native_handle.store(nullptr, std::memory_order_release);
        if (gl && context)
            glXDestroyContext(gl, context);
        if (gl && mode == runtime_visualizer::surface_mode::texture && drawable)
            glXDestroyPbuffer(gl, drawable);
        if (gl && mode != runtime_visualizer::surface_mode::texture)
            XCloseDisplay(gl);
        if (ic)
            XDestroyIC(ic);
        if (im)
            XCloseIM(im);
        if (x && win)
            XDestroyWindow(x, win);
        if (x && cmap)
            XFreeColormap(x, cmap);
        if (x)
            XCloseDisplay(x);
        context = nullptr;
        gl = x = nullptr;
        drawable = win = 0;
        ic = nullptr;
        im = nullptr;
    }

    void focus_window()
    {
        if (native_handle.load() && mapped)
        {
            XSetInputFocus(x, win, RevertToParent, CurrentTime);
            XFlush(x);
        }
    }
    void report_size() { on_size(client_w, client_h, mapped && state.shown()); }
    void apply_title()
    {
        if (!native_handle.load())
            return;
        XChangeProperty(x, win, atom("_NET_WM_NAME"), atom("UTF8_STRING"), 8, PropModeReplace, reinterpret_cast<const unsigned char*>(state.title.data()), int(state.title.size()));
        XFlush(x);
    }

    void apply_rect()
    {
        if (native_handle.load())
            apply_geometry(true);
        else
            on_size(state.w, state.h, state.shown());
    }

    void apply_visible()
    {
        if (native_handle.load())
            apply_geometry(false);
        else
            on_size(state.w, state.h, state.shown());
    }

    void apply_parent()
    {
        if (!native_handle.load())
            return;
        XUnmapWindow(x, win);
        mapped = false;
        XReparentWindow(x, win, parent_id(), state.x, state.y);
        apply_geometry(true);
    }

    void apply_cursor()
    {
        if (!native_handle.load())
            return;
        static constexpr unsigned shapes[] = {
            XC_left_ptr, XC_xterm, XC_crosshair, XC_hand2, XC_fleur, XC_sb_v_double_arrow, XC_sb_h_double_arrow, XC_top_right_corner, XC_top_left_corner, XC_X_cursor
        };
        Cursor c;
        if (state.cursor == runtime_visualizer::cursor_shape::hidden)
        {
            char bit = 0;
            XColor black{};
            auto mask = XCreateBitmapFromData(x, win, &bit, 1, 1);
            c = XCreatePixmapCursor(x, mask, mask, &black, &black, 0, 0);
            XFreePixmap(x, mask);
        }
        else
            c = XCreateFontCursor(x, shapes[static_cast<unsigned>(state.cursor)]);
        XDefineCursor(x, win, c);
        XFreeCursor(x, c);
        XFlush(x);
    }

    void apply_geometry(bool update_extent)
    {
        if (update_extent)
        {
            client_w = std::max(1, state.w);
            client_h = std::max(1, state.h);
            XMoveResizeWindow(x, win, state.x, state.y, client_w, client_h);
        }
        if (state.shown())
            XMapWindow(x, win);
        else
            XUnmapWindow(x, win);
        report_size();
        XFlush(x);
    }

    static int mods(unsigned mask) { return ((mask & ShiftMask) ? 1 : 0) | ((mask & ControlMask) ? 2 : 0) | ((mask & Mod1Mask) ? 4 : 0) | ((mask & Mod4Mask) ? 8 : 0); }
    static int keycode(KeySym k)
    {
        if (k >= XK_a && k <= XK_z)
            return int(k - XK_a) + 'A';
        if (k >= 32 && k <= 126)
            return int(k);
        if (k >= XK_F1 && k <= XK_F25)
            return 290 + int(k - XK_F1);
        if (k >= XK_KP_0 && k <= XK_KP_9)
            return 320 + int(k - XK_KP_0);
        static constexpr int map[][2] = { { XK_Escape, 256 },   { XK_Return, 257 },     { XK_Tab, 258 },       { XK_BackSpace, 259 },   { XK_Insert, 260 },      { XK_Delete, 261 },
                                          { XK_Right, 262 },    { XK_Left, 263 },       { XK_Down, 264 },      { XK_Up, 265 },          { XK_Page_Up, 266 },     { XK_Page_Down, 267 },
                                          { XK_Home, 268 },     { XK_End, 269 },        { XK_Caps_Lock, 280 }, { XK_Scroll_Lock, 281 }, { XK_Num_Lock, 282 },    { XK_Print, 283 },
                                          { XK_Pause, 284 },    { XK_KP_Decimal, 330 }, { XK_KP_Divide, 331 }, { XK_KP_Multiply, 332 }, { XK_KP_Subtract, 333 }, { XK_KP_Add, 334 },
                                          { XK_KP_Enter, 335 }, { XK_KP_Equal, 336 },   { XK_Shift_L, 340 },   { XK_Control_L, 341 },   { XK_Alt_L, 342 },       { XK_Super_L, 343 },
                                          { XK_Shift_R, 344 },  { XK_Control_R, 345 },  { XK_Alt_R, 346 },     { XK_Super_R, 347 },     { XK_Menu, 348 } };
        for (auto [sym, code] : map)
            if (k == KeySym(sym))
                return code;
        return -1;
    }

    void characters(XKeyEvent& e)
    {
        std::string text(64, '\0');
        int n;
        if (ic)
        {
            Status status;
            KeySym sym;
            n = Xutf8LookupString(ic, &e, text.data(), int(text.size()), &sym, &status);
            if (status == XBufferOverflow)
            {
                text.resize(n);
                n = Xutf8LookupString(ic, &e, text.data(), int(text.size()), &sym, &status);
            }
            if (status != XLookupChars && status != XLookupBoth)
                return;
        }
        else
            n = XLookupString(&e, text.data(), int(text.size()), nullptr, nullptr);
        for (int i = 0; i < n;)
        {
            unsigned c = static_cast<unsigned char>(text[i++]);
            if (!ic || c < 128)
            {
                on_char(c);
                continue;
            }
            if (c < 0xc2 || c > 0xf4)
                continue;
            int extra = c < 0xe0 ? 1 : c < 0xf0 ? 2 : 3;
            if (i + extra > n)
                break;
            c &= 0x7f >> (extra + 1);
            while (extra--)
                c = (c << 6) | (text[i++] & 63);
            on_char(c);
        }
    }

    void reply(Atom type, bool ok)
    {
        if (!drag.source)
            return;
        XEvent out{};
        auto& m = out.xclient;
        m.type = ClientMessage;
        m.window = drag.source;
        m.message_type = type;
        m.format = 32;
        m.data.l[0] = long(win);
        m.data.l[1] = ok ? 1 : 0;
        m.data.l[type == drag.status ? 4 : 2] = ok ? long(drag.copy) : 0;
        XSendEvent(x, drag.source, False, NoEventMask, &out);
        XFlush(x);
    }

    void client_message(const XClientMessageEvent& m)
    {
        auto* data = m.data.l;
        if (m.message_type == wm_protocols && Atom(data[0]) == wm_delete)
            on_close();
        else if (m.message_type == drag.enter)
            drag.source = Window(data[0]);
        else if (m.message_type == drag.position && Window(data[0]) == drag.source)
        {
            Window child;
            XTranslateCoordinates(x, RootWindow(x, screen), win, std::int16_t(data[2] >> 16), std::int16_t(data[2]), &drag.x, &drag.y, &child);
            reply(drag.status, true);
        }
        else if (m.message_type == drag.drop && Window(data[0]) == drag.source)
        {
            XConvertSelection(x, drag.selection, drag.uri, drag.property, win, Time(data[2]));
            XFlush(x);
        }
    }

    void selection(const XSelectionEvent& e)
    {
        if (e.selection != drag.selection)
            return;
        unsigned char* bytes = nullptr;
        unsigned long n = 0, left = 0;
        int format = 0;
        Atom type = None;
        std::vector<std::string> paths;
        if (e.property == drag.property && XGetWindowProperty(x, win, e.property, 0, 262144, True, drag.uri, &type, &format, &n, &left, &bytes) == Success && bytes && !left && type == drag.uri &&
            format == 8)
        {
            std::string_view lines(reinterpret_cast<char*>(bytes), n);
            constexpr std::string_view hex = "0123456789ABCDEF";
            while (!lines.empty())
            {
                auto end = lines.find_first_of("\r\n");
                auto line = lines.substr(0, end);
                lines.remove_prefix(end == lines.npos ? lines.size() : end + 1);
                if (line.starts_with("file://localhost/"))
                    line.remove_prefix(16);
                else if (line.starts_with("file:///"))
                    line.remove_prefix(7);
                else
                    continue;
                std::string path;
                for (std::size_t i = 0; i < line.size(); ++i)
                {
                    if (line[i] == '%' && i + 2 < line.size())
                    {
                        auto digit = [&](char c) { return hex.find(c >= 'a' && c <= 'f' ? char(c - 32) : c); };
                        auto a = digit(line[i + 1]), b = digit(line[i + 2]);
                        if (a < 16 && b < 16)
                        {
                            path.push_back(char(a * 16 + b));
                            i += 2;
                            continue;
                        }
                    }
                    path.push_back(line[i]);
                }
                if (path.find('\0') == path.npos)
                    paths.push_back(std::move(path));
            }
        }
        if (bytes)
            XFree(bytes);
        reply(drag.finished, !paths.empty());
        drag.source = 0;
        if (!paths.empty())
            on_drop(std::move(paths), drag.x, drag.y);
    }

    void message(XEvent& e)
    {
        switch (e.type)
        {
            case ClientMessage: client_message(e.xclient); break;
            case SelectionNotify: selection(e.xselection); break;
            case DestroyNotify:
                on_stop();
                native_handle.store(nullptr, std::memory_order_release);
                win = 0;
                break;
            case Expose: on_redraw(); break;
            case ConfigureNotify:
                client_w = e.xconfigure.width;
                client_h = e.xconfigure.height;
                report_size();
                break;
            case MapNotify:
            case UnmapNotify:
                mapped = e.type == MapNotify;
                report_size();
                break;
            case FocusIn:
            case FocusOut:
                if (ic)
                {
                    if (e.type == FocusIn)
                        XSetICFocus(ic);
                    else
                        XUnsetICFocus(ic);
                }
                if (e.type == FocusOut)
                    pressed.fill(false);
                on_focus(e.type == FocusIn);
                break;
            case EnterNotify:
            case LeaveNotify: on_cursor_enter(e.type == EnterNotify); break;
            case MotionNotify: on_cursor_pos(e.xmotion.x, e.xmotion.y); break;
            case ButtonPress:
            case ButtonRelease:
                {
                    auto& m = e.xbutton;
                    int b = int(m.button), flags = mods(m.state);
                    bool down = e.type == ButtonPress;
                    if (b >= 4 && b <= 7)
                    {
                        if (down)
                            on_scroll((b == 7) - (b == 6), (b == 4) - (b == 5), flags);
                        break;
                    }
                    if (down)
                        focus_window();
                    on_mouse_button(b == 1 ? 0 : b == 2 ? 2 : b == 3 ? 1 : b - 5, down, m.x, m.y, flags);
                    break;
                }
            case KeyPress:
            case KeyRelease:
                {
                    auto& k = e.xkey;
                    bool down = e.type == KeyPress;
                    unsigned scan = k.keycode & 255;
                    int action = !down ? 0 : pressed[scan] ? 2 : 1;
                    pressed[scan] = down;
                    on_key(keycode(XLookupKeysym(&k, 0)), int(scan), action, mods(k.state));
                    if (down)
                        characters(k);
                    break;
                }
        }
    }

    void pump()
    {
        if (x == nullptr)
        {
            pollfd wake_fd{ signal, POLLIN, 0 };
            const int n = ::poll(&wake_fd, 1, -1);
            if (n < 0 && errno == EINTR)
                return;
            require(n >= 0, "等待唤醒描述符失败");
            if (wake_fd.revents & POLLIN)
            {
                std::uint64_t count;
                while (::read(signal, &count, sizeof(count)) < 0 && errno == EINTR) {}
            }
            return;
        }
        pollfd fds[] = { { ConnectionNumber(x), POLLIN, 0 }, { signal, POLLIN, 0 } };
        int n = ::poll(fds, 2, XPending(x) ? 0 : -1);
        if (n < 0 && errno == EINTR)
            return;
        require(n >= 0 && !(fds[0].revents & (POLLERR | POLLHUP | POLLNVAL)), "X11 连接失效");
        if (fds[1].revents & POLLIN)
        {
            std::uint64_t count;
            while (::read(signal, &count, sizeof(count)) < 0 && errno == EINTR) {}
        }
        for (int i = 0; i < 256 && win && XPending(x); ++i)
        {
            XEvent e{};
            XNextEvent(x, &e);
            if (!XFilterEvent(&e, None))
                message(e);
        }
    }
    void wait_initialized(std::latch&) {}
    void wait_worker(std::thread&) {}
    void pace()
    {
        if (!swap_sync)
            std::this_thread::sleep_for(std::chrono::milliseconds(16));
    }

#endif
};

struct frame_image
{
    GLuint fbo = 0, color = 0, depth = 0;
    int w = 0, h = 0;

    // 必须在上下文绑定期间析构
    ~frame_image()
    {
        if (fbo)
            glDeleteFramebuffers(1, &fbo);
        if (depth)
            glDeleteRenderbuffers(1, &depth);
        if (color)
            glDeleteTextures(1, &color);
    }

    static void require(bool ok, const char* message)
    {
        if (!ok)
            throw std::runtime_error(message);
    }

    void allocate(int x, int y)
    {
        w = x;
        h = y;
        glGenTextures(1, &color);
        glBindTexture(GL_TEXTURE_2D, color);
        glTexStorage2D(GL_TEXTURE_2D, 1, GL_RGBA8, w, h);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        glBindTexture(GL_TEXTURE_2D, 0);
        glGenRenderbuffers(1, &depth);
        glBindRenderbuffer(GL_RENDERBUFFER, depth);
        glRenderbufferStorage(GL_RENDERBUFFER, GL_DEPTH_COMPONENT24, w, h);
        glBindRenderbuffer(GL_RENDERBUFFER, 0);
        glGenFramebuffers(1, &fbo);
        glBindFramebuffer(GL_FRAMEBUFFER, fbo);
        glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, color, 0);
        glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_RENDERBUFFER, depth);
        require(fbo && color && depth && glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE, "创建渲染目标失败");
    }
};

// texture 模式使用的帧池与发布状态
struct frame_store
{
    frame_store() = default;
    frame_store(const frame_store&) = delete;
    frame_store& operator=(const frame_store&) = delete;

    // 帧槽地址会交给宿主，对象析构前保持不变
    alignas(std::atomic_ref<std::uint64_t>::required_alignment) std::uint64_t slot = 0;

    static void require(bool ok, const char* message)
    {
        if (!ok)
            throw std::runtime_error(message);
    }

    std::uint64_t* slot_address() { return &slot; }
    bool slot_supported() { return runtime_visualizer::frame_slot::supported(&slot); }

    // 前置条件：fits(w, h)；同一渲染线程且上下文已绑定
    frame_image& writable(int w, int h)
    {
        if (retained && (std::atomic_ref<std::uint64_t>(slot).load(std::memory_order_acquire) & runtime_visualizer::frame_slot::state_mask) != runtime_visualizer::frame_slot::previous)
            retained = nullptr;

        auto it = std::find_if(pool.begin(), pool.end(), [this](const auto& p) { return p.get() != published && p.get() != retained; });
        if (it == pool.end())
        {
            pool.emplace_back();
            it = pool.end() - 1;
        }
        if (!*it || (*it)->w != w || (*it)->h != h)
        {
            auto next = std::make_unique<frame_image>();
            next->allocate(w, h);
            *it = std::move(next);
        }
        return **it;
    }

    void publish(frame_image& next)
    {
        finish_writes();
        const auto payload =
            std::uint64_t(next.color) | (std::uint64_t(next.w) << runtime_visualizer::frame_slot::width_shift) | (std::uint64_t(next.h) << runtime_visualizer::frame_slot::height_shift);
        std::atomic_ref<std::uint64_t> word(slot);
        auto old = word.load(std::memory_order_acquire);
        for (;;)
        {
            const auto state = old & runtime_visualizer::frame_slot::state_mask;
            require(state != runtime_visualizer::frame_slot::state_mask, "帧槽状态非法");
            frame_image* keep = state == runtime_visualizer::frame_slot::current ? published : state == runtime_visualizer::frame_slot::previous ? retained : nullptr;
            require(state == runtime_visualizer::frame_slot::idle || keep, "帧槽与纹理资源不一致");
            const auto desired = payload | (keep ? runtime_visualizer::frame_slot::previous : runtime_visualizer::frame_slot::idle);
            if (word.compare_exchange_weak(old, desired, std::memory_order_acq_rel, std::memory_order_acquire))
            {
                retained = keep;
                published = &next;
                return;
            }
            // 可能刚好发生了取得或归还，用更新后的状态重新决定保留哪一张
        }
    }

    void retire()
    {
        std::atomic_ref<std::uint64_t> word(slot);
        auto old = word.load(std::memory_order_acquire);
        // 宿主应在 destroy 前归还占用帧；这里有限等待作为宽限，避免宿主异常时退出永久挂起
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(1);
        while (old)
        {
            if ((old & runtime_visualizer::frame_slot::state_mask) == runtime_visualizer::frame_slot::idle)
            {
                if (word.compare_exchange_weak(old, 0, std::memory_order_acq_rel, std::memory_order_acquire))
                    break;
                continue;
            }
            if (std::chrono::steady_clock::now() >= deadline)
            {
                // 超时仍不能删除宿主在用的纹理；放弃显式清理，随上下文销毁一并释放
                SPDLOG_WARN("宿主未在宽限期内归还帧槽，纹理将随上下文销毁释放");
                published = retained = nullptr;
                return;
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
            old = word.load(std::memory_order_acquire);
        }
        published = retained = nullptr;
        pool.clear();
    }

private:
    static void finish_writes()
    {
        GLsync fence = glFenceSync(GL_SYNC_GPU_COMMANDS_COMPLETE, 0);
        require(fence != nullptr, "创建生产端栅栏失败");
        glFlush();
        // 发布前必须确认 GPU 已写完；总超时上限把「无限重试」变成明确失败，而不是永久挂起
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(30);
        GLenum result = GL_TIMEOUT_EXPIRED;
        while (result == GL_TIMEOUT_EXPIRED && std::chrono::steady_clock::now() < deadline)
            result = glClientWaitSync(fence, 0, 5'000'000);
        glDeleteSync(fence);
        require(result == GL_ALREADY_SIGNALED || result == GL_CONDITION_SATISFIED, "等待生产端栅栏超时或失败");
    }

    std::vector<std::unique_ptr<frame_image>> pool;
    frame_image* published = nullptr;
    frame_image* retained = nullptr;
};

#include "runtime_probe.h"

struct runtime_visualizer::impl_t
{
    // =====================================================================
    // 线程与生命周期
    // =====================================================================
    std::mutex setup;
    bool started = false;
    std::atomic<bool> live{ false };
    std::atomic<bool> render_done{ false };
    std::thread worker;
    std::latch initialized{ 1 };
    std::atomic_flag signaled = ATOMIC_FLAG_INIT;
    bool init_ok = false;

    // =====================================================================
    // 队列
    // =====================================================================
    tbb::concurrent_queue<std::function<void()>> event_queue;
    tbb::concurrent_queue<std::function<void()>> render_queue;

    // =====================================================================
    // 回调
    // =====================================================================
    // 同类回调按注册顺序全部调用；参数以左值传给每个回调，避免多播时被提前移走
    // 注册仅在初始化前进行，运行期只读，无需加锁

    struct callbacks
    {
        template <class Fn> struct callback_queue
        {
            explicit operator bool() const noexcept { return !fns.empty(); }
            callback_queue& operator=(std::function<Fn>&& f)
            {
                if (f)
                    fns.emplace_back(std::move(f));
                return *this;
            }
            template <class... Args> void operator()(Args&&... args) const
            {
                for (const auto& f : fns)
                    f(args...);
            }

        private:
            std::vector<std::function<Fn>> fns;
        };

        callback_queue<void()> init, fini, ready;
        callback_queue<void(const frame_target&)> draw;
        callback_queue<void(int, int)> resize;
        callback_queue<void(cursor_shape)> shape;

        callback_queue<void(int, int, double, double, int)> button;
        callback_queue<void(double, double)> motion;
        callback_queue<void(bool)> enter, focus;
        callback_queue<void(double, double, int)> scroll;
        callback_queue<void(int, int, int, int)> key;
        callback_queue<void(unsigned int)> text;
        callback_queue<void(int, const char* const*, double, double)> drop;
    } cb;

    // =====================================================================
    // 跨线程状态
    // =====================================================================
    std::atomic<bool> pending{ false };
    std::atomic<bool> continuous{ false };
    std::atomic<float> dpi{ 1.0f };

    // =====================================================================
    // 事件线程状态
    // =====================================================================
    double mouse_x = 0, mouse_y = 0;
    std::unordered_map<int, int> keys;
    std::unordered_map<int, bool> buttons;
    bool closing = false;

    // =====================================================================
    // 渲染线程状态
    // =====================================================================
    int width = 0, height = 0;
    bool visible = false;
    frame_target target{};
    int max_extent = 0;

    std::unique_ptr<frame_image> single;
    frame_store frames;
    platform_detail platform;

#if PROBE_ENABLED
    probe_detail probe;
    std::atomic<int> client_width{ 0 };
    std::atomic<int> client_height{ 0 };
#endif

    explicit impl_t()
    {
        platform.on_size = [this](int width, int height, bool show) { update_size(width, height, show); };
        platform.on_dpi = [this](float value) { dpi.store(value, std::memory_order_release); };
        platform.on_close = [this] { close_request(); };
        platform.on_stop = [this] { stop(); };
        platform.on_redraw = [this] { wake(); };
        platform.on_mouse_button = [this](int button, int action, double x, double y, int mods) { post_mouse_button(button, action, x, y, mods); };
        platform.on_cursor_pos = [this](double x, double y) { post_cursor_pos(x, y); };
        platform.on_cursor_enter = [this](bool entered) { post_cursor_enter(entered); };
        platform.on_scroll = [this](double dx, double dy, int mods) { post_scroll(dx, dy, mods); };
        platform.on_key = [this](int key, int scan, int action, int mods) { post_key(key, scan, action, mods); };
        platform.on_char = [this](unsigned int codepoint) { post_char(codepoint); };
        platform.on_focus = [this](bool focused) { post_focus(focused); };
        platform.on_drop = [this](std::vector<std::string> paths, double x, double y) { files(std::move(paths), x, y); };
        platform.on_cancel_input = [this](bool keyboard) {
            event_queue.push([this, keyboard] {
                cancel_input(keyboard);
                wake();
            });
            platform.wake_event();
        };
#if PROBE_ENABLED
        probe.on_query = [this] {
            rvprobe::probe_state state;
            state.frame = probe.frame_number();
            state.width = client_width.load(std::memory_order_acquire);
            state.height = client_height.load(std::memory_order_acquire);
            state.scale = dpi.load(std::memory_order_relaxed);
            state.mouse = static_cast<bool>(cb.button);
            state.running = live.load(std::memory_order_relaxed);
            state.mode = platform.mode == surface_mode::window ? "window" : platform.mode == surface_mode::texture ? "texture" : "offscreen";
            return state;
        };
        probe.on_redraw = [this] { wake(); };
        probe.on_resize = [this](const std::shared_ptr<rvprobe::resize_job>& job) {
            event_queue.push([this, job] {
                platform.state.w = job->width;
                platform.state.h = job->height;
                platform.apply_rect();
                render_queue.push([this, job] {
                    job->width = client_width.load(std::memory_order_acquire);
                    job->height = client_height.load(std::memory_order_acquire);
                    rvprobe::finish(job->finished);
                });
                wake();
            });
            platform.wake_event();
        };
        probe.on_click = [this](const std::shared_ptr<rvprobe::click_job>& job) {
            event_queue.push([this, job] {
                mouse_x = job->x;
                mouse_y = job->y;
                if (cb.motion)
                    cb.motion(job->x, job->y);
                buttons[0] = true;
                if (cb.button)
                    cb.button(0, 1, job->x, job->y, 0);
                if (buttons.erase(0) && cb.button)
                    cb.button(0, 0, job->x, job->y, 0);
                wake();
                render_queue.push([this, job] {
                    try
                    {
                        if (job->result_provider && !job->result_provider(*job))
                            job->ok = false;
                    }
                    catch (...)
                    {
                        job->ok = false;
                    }
                    if (!job->ok && job->error.empty())
                        job->error = "the click result callback failed";
                    rvprobe::finish(job->finished);
                });
                wake();
            });
            platform.wake_event();
        };
        probe.on_stop = [this] { stop(); };
#endif
    }

    static void require(bool ok, const char* message)
    {
        if (!ok)
            throw std::runtime_error(message);
    }

    void complete(bool ok)
    {
        if (!signaled.test_and_set())
        {
            init_ok = ok;
            initialized.count_down();
        }
    }

    void wake()
    {
        pending.store(true, std::memory_order_release);
        pending.notify_one();
    }

    void stop()
    {
        live.store(false);
        wake();
        platform.wake_event();
    }

    // 事件线程投递尺寸/可见性事件，渲染线程应用
    void update_size(int w, int h, bool show)
    {
        render_queue.push([this, w, h, show] {
            visible = show && w > 0 && h > 0;
#if PROBE_ENABLED
            client_width.store(std::max(w, 0), std::memory_order_release);
            client_height.store(std::max(h, 0), std::memory_order_release);
#endif
            if (width == w && height == h)
                return;
            width = w;
            height = h;
            if (cb.resize)
                cb.resize(w, h);
        });
        wake();
    }

    void close_request()
    {
        if (platform.state.parent || closing)
            return;
        closing = true;
        stop();
    }

    void cancel_input(bool keyboard)
    {
        for (auto [button, down] : buttons)
            if (down && cb.button)
                cb.button(button, 0, mouse_x, mouse_y, 0);
        buttons.clear();
        if (!keyboard)
            return;
        for (auto [key, scan] : keys)
            if (cb.key)
                cb.key(key, scan, 0, 0);
        keys.clear();
    }

    void files(std::vector<std::string> paths, double x, double y)
    {
        event_queue.push([this, paths = std::move(paths), x, y] {
            if (cb.drop)
            {
                std::vector<const char*> pointers;
                for (const auto& path : paths)
                    pointers.push_back(path.c_str());
                cb.drop(static_cast<int>(pointers.size()), pointers.data(), x, y);
            }
            wake();
        });
        platform.wake_event();
    }

    frame_image& single_frame(int w, int h)
    {
        if (!single || single->w != w || single->h != h)
        {
            auto next = std::make_unique<frame_image>();
            next->allocate(w, h);
            single = std::move(next);
        }
        return *single;
    }

    // ---- mode 差异集中点（渲染线程）----

    // 帧存储选择：texture 用帧池，其余用单帧 FBO
    frame_image& acquire_frame(int w, int h) { return platform.mode == surface_mode::texture ? frames.writable(w, h) : single_frame(w, h); }

    // 帧出口：window 交换、texture 发布、offscreen 仅保留内部 FBO
    void present(frame_image& out)
    {
        switch (platform.mode)
        {
            case surface_mode::window:
                glBindFramebuffer(GL_DRAW_FRAMEBUFFER, 0);
                glReadBuffer(GL_COLOR_ATTACHMENT0);
                glDrawBuffer(GL_BACK);
                glBlitFramebuffer(0, 0, width, height, 0, 0, width, height, GL_COLOR_BUFFER_BIT, GL_NEAREST);
                platform.swap();
                break;
            case surface_mode::texture: frames.publish(out); break;
            case surface_mode::offscreen: break;
        }
    }

    // texture 的帧槽尺寸上限：渲染线程 bind 后取得 GL 上限再收紧
    void clamp_texture_limit()
    {
        if (platform.mode == surface_mode::texture)
            max_extent = std::min(max_extent, int(frame_slot::size_mask));
    }

    bool frame()
    {
        if (!visible)
            return false;
        if (width > max_extent || height > max_extent)
        {
            SPDLOG_ERROR("渲染尺寸 {}×{} 超出上限 {}", width, height, max_extent);
            return false;
        }
        platform.pace();
        frame_image& out = acquire_frame(width, height);
        target = { out.fbo, width, height };
        glBindFramebuffer(GL_FRAMEBUFFER, out.fbo);
        glViewport(0, 0, width, height);
        glDisable(GL_SCISSOR_TEST);
        glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
        glDepthMask(GL_TRUE);
        glClearColor(0, 0, 0, 1);
        glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
        if (cb.draw)
            cb.draw(target);
        if (!live)
            return false;
        glBindFramebuffer(GL_FRAMEBUFFER, out.fbo);
        glDisable(GL_SCISSOR_TEST);
        present(out);
        if (cb.ready)
            cb.ready();
        return true;
    }

    void request_redraw()
    {
        if (!live)
            return;
        wake();
    }

    void post_mouse_button(int b, int action, double x, double y, int mods)
    {
        event_queue.push([this, b, action, x, y, mods]() {
            mouse_x = x;
            mouse_y = y;
            if (action)
                buttons[b] = true;
            else if (!buttons.erase(b))
                return;
            if (cb.button)
                cb.button(b, action, x, y, mods);
            wake();
        });
        platform.wake_event();
    }

    void post_cursor_pos(double x, double y)
    {
        event_queue.push([this, x, y]() {
            mouse_x = x;
            mouse_y = y;
            if (cb.motion)
                cb.motion(x, y);
            wake();
        });
        platform.wake_event();
    }

    void post_cursor_enter(bool entered)
    {
        event_queue.push([this, entered]() {
            if (cb.enter)
                cb.enter(entered);
            wake();
        });
        platform.wake_event();
    }

    void post_scroll(double dx, double dy, int mods)
    {
        event_queue.push([this, dx, dy, mods]() {
            if (cb.scroll)
                cb.scroll(dx, dy, mods);
            wake();
        });
        platform.wake_event();
    }

    void post_key(int key, int scan, int action, int mods)
    {
        event_queue.push([this, key, scan, action, mods]() {
            if (action)
                keys[key] = scan;
            else if (!keys.erase(key))
                return;
            if (cb.key)
                cb.key(key, scan, action, mods);
            wake();
        });
        platform.wake_event();
    }

    void post_char(unsigned int codepoint)
    {
        if (codepoint > 0x10ffff || (codepoint >= 0xd800 && codepoint <= 0xdfff))
            return;
        event_queue.push([this, codepoint]() {
            if (cb.text)
                cb.text(codepoint);
            wake();
        });
        platform.wake_event();
    }

    void post_focus(bool focused)
    {
        event_queue.push([this, focused]() {
            if (!focused)
                cancel_input(true);
            if (cb.focus)
                cb.focus(focused);
            wake();
        });
        platform.wake_event();
    }

    void post_drop(int count, const char* const* paths, double x, double y)
    {
        if (!paths || count <= 0)
            return;
        std::vector<std::string> owned;
        owned.reserve(count);
        for (int i = 0; i < count; ++i)
            if (paths[i])
                owned.emplace_back(paths[i]);
        if (!owned.empty())
            files(std::move(owned), x, y);
    }

    static void load_gl()
    {
        static std::once_flag once;
        std::call_once(once, [] { require(gladLoadGLLoader(&platform_detail::proc) != 0 && GLAD_GL_VERSION_4_3, "需要支持 OpenGL 4.3 的加载器和驱动"); });
    }

    bool can_render() const noexcept
    {
        if (!visible || !cb.draw)
            return false;
        return width > 0 && height > 0 && width <= max_extent && height <= max_extent;
    }

    void render_loop()
    {
        wake();
        while (live)
        {
            pending.wait(false, std::memory_order_acquire);
            const bool woken = pending.exchange(false, std::memory_order_acq_rel);
            if (!live)
                break;
            if (!woken)
                continue;
            std::function<void()> f;
            while (render_queue.try_pop(f))
                if (f)
                    f();
            if (!live)
                break;
            const bool drawn = frame();
            if (!live)
                break;
#if PROBE_ENABLED
            probe.frame_attempt(drawn, visible, width, height, target.framebuffer);
#endif
            if (continuous.load(std::memory_order_acquire) && can_render())
                wake();
        }
    }

    void render_main() noexcept
    {
        bool bound = false, entered = false;
        try
        {
            platform.bind();
            bound = true;
            load_gl();
            GLint max_tex = 0, max_rbo = 0;
            glGetIntegerv(GL_MAX_TEXTURE_SIZE, &max_tex);
            glGetIntegerv(GL_MAX_RENDERBUFFER_SIZE, &max_rbo);
            max_extent = std::min(max_tex, max_rbo);
            clamp_texture_limit();
            require(max_extent > 0, "无法取得渲染目标尺寸上限");
            if (live)
            {
                entered = true;
                if (cb.init)
                    cb.init();
                std::function<void()> f;
                while (render_queue.try_pop(f))
                    if (f)
                        f();
#if PROBE_ENABLED
                probe.start();
#endif
                complete(live.load());
                render_loop();
            }
        }
        catch (const std::exception& e)
        {
            SPDLOG_ERROR("渲染线程错误：{}", e.what());
        }
        catch (...)
        {
            SPDLOG_ERROR("渲染线程遇到未知异常");
        }

        stop();
        complete(false);
        if (entered)
        {
            try
            {
                if (cb.fini)
                    cb.fini();
            }
            catch (...)
            {
                SPDLOG_ERROR("用户资源清理回调失败");
            }
            frames.retire();
            single.reset();
            target = {};
        }
        if (bound)
            platform.unbind();
        render_done.store(true);
        platform.wake_event();
    }

    void event_main() noexcept
    {
        std::thread renderer;
        try
        {
            std::function<void()> f;
            while (event_queue.try_pop(f))
                if (f)
                    f();
            platform.create_surface(platform.mode);
            renderer = std::thread([this] { render_main(); });
            // 收到停止请求后仍继续响应窗口消息，直到渲染线程解绑上下文
            while (!render_done)
            {
                if (live)
                {
                    while (event_queue.try_pop(f))
                        if (f)
                            f();
                }
                if (!render_done)
                    platform.pump();
            }
        }
        catch (const std::exception& e)
        {
            SPDLOG_ERROR("事件线程错误：{}", e.what());
        }
        catch (...)
        {
            SPDLOG_ERROR("事件线程遇到未知异常");
        }

        stop();
        complete(false);
        if (renderer.joinable())
            renderer.join();
#if PROBE_ENABLED
        probe.stop();
#endif
        platform.dispose();
    }

    // ---- mode 差异集中点（宿主线程，texture 专属）----

    // initialize 调用线程执行：texture 需要在此读宿主当前绑定的上下文
    void prepare_texture_host()
    {
        if (platform.mode != surface_mode::texture)
            return;
        require(frames.slot_supported(), "帧槽地址未对齐或不支持无锁 64 位原子操作");
        platform.share();
    }

    // start 失败时清理 texture 在宿主线程已建立的共享上下文
    void dispose_texture_host()
    {
        if (platform.mode != surface_mode::texture)
            return;
        platform.dispose();
    }

    bool start(surface_mode surface, bool wait)
    {
        {
            std::lock_guard lock(setup);
            if (started)
                return false;
            started = true;
            platform.mode = surface;
            try
            {
                prepare_texture_host();
                platform.make_signal();
                live.store(true);
                worker = std::thread([this] { event_main(); });
            }
            catch (const std::exception& e)
            {
                SPDLOG_ERROR("启动失败：{}", e.what());
                live.store(false);
                complete(false);
                dispose_texture_host();
                return false;
            }
        }
        if (!wait)
            return true;
        platform.wait_initialized(initialized);
        initialized.wait();
        return init_ok;
    }

    void join()
    {
        if (!worker.joinable())
            return;
        platform.wait_worker(worker);
        worker.join();
        // 停止时不再执行遗留任务，及时释放闭包持有的外部资源
        render_queue.clear();
        event_queue.clear();
    }

#if PROBE_ENABLED
    void enable_probe(probe_options options)
    {
        std::lock_guard lock(setup);
        if (started || options.application.empty() || options.surface != "main")
            throw std::invalid_argument("enable_probe 需要在 initialize 之前调用，并指定应用名和 main 表面");
        probe.enable(std::move(options));
    }
    void register_probe_state(std::function<std::string()> function) { probe.register_state(std::move(function)); }
    void register_probe_result(std::function<std::string()> function) { probe.register_click(std::move(function)); }
#endif
};

inline runtime_visualizer::runtime_visualizer() : impl(std::make_unique<impl_t>()) {}
inline runtime_visualizer::~runtime_visualizer()
{
    destroy();
}

inline bool runtime_visualizer::initialize(surface_mode mode, bool sync_wait)
{
    return impl->start(mode, sync_wait);
}
inline void runtime_visualizer::destroy()
{
    impl->stop();
    impl->join();
}
inline void runtime_visualizer::wait_exit()
{
    impl->join();
}
inline bool runtime_visualizer::running() const
{
    return impl->live.load();
}
inline void* runtime_visualizer::native_window() const
{
    return impl->platform.native_window();
}
inline float runtime_visualizer::display_scale() const
{
    return impl->dpi.load();
}
inline const runtime_visualizer::frame_target& runtime_visualizer::current_target() const
{
    return impl->target;
}
inline std::uint64_t* runtime_visualizer::frame_slot_address() const
{
    return impl->platform.mode == surface_mode::texture ? impl->frames.slot_address() : nullptr;
}

inline void runtime_visualizer::set_parent_window(void* parent)
{
    impl->event_queue.push([this, parent]() {
        impl->platform.state.parent = parent;
        impl->platform.apply_parent();
    });
    impl->platform.wake_event();
}
inline void runtime_visualizer::set_rect(int x, int y, int width, int height)
{
    impl->event_queue.push([this, x, y, width, height]() {
        impl->platform.state.x = x;
        impl->platform.state.y = y;
        impl->platform.state.w = width;
        impl->platform.state.h = height;
        impl->platform.apply_rect();
    });
    impl->platform.wake_event();
}
inline void runtime_visualizer::set_visible(bool visible)
{
    impl->event_queue.push([this, visible]() {
        impl->platform.state.visible = visible;
        impl->platform.apply_visible();
    });
    impl->platform.wake_event();
}
inline void runtime_visualizer::set_title(const char* title)
{
    std::string value = title ? title : "";
    impl->event_queue.push([this, value = std::move(value)]() {
        impl->platform.state.title = value;
        impl->platform.apply_title();
    });
    impl->platform.wake_event();
}
inline void runtime_visualizer::set_focus()
{
    impl->event_queue.push([this]() { impl->platform.focus_window(); });
    impl->platform.wake_event();
}
inline void runtime_visualizer::set_cursor_shape(cursor_shape shape)
{
    if (static_cast<unsigned>(shape) > static_cast<unsigned>(cursor_shape::hidden))
        return;
    impl->event_queue.push([this, shape]() {
        impl->platform.state.cursor = shape;
        impl->platform.apply_cursor();
        if (impl->cb.shape)
            impl->cb.shape(shape);
    });
    impl->platform.wake_event();
}
inline void runtime_visualizer::set_display_scale(float scale)
{
    if (!std::isfinite(scale) || scale <= 0)
        return;
    impl->event_queue.push([this, scale]() {
        impl->platform.state.scale = scale;
        impl->dpi.store(scale, std::memory_order_release);
    });
    impl->platform.wake_event();
}
inline void runtime_visualizer::set_continuous_render(bool auto_render)
{
    impl->continuous.store(auto_render, std::memory_order_release);
    if (auto_render && impl->live)
        impl->wake();
}
inline void runtime_visualizer::request_redraw()
{
    impl->request_redraw();
}
inline void runtime_visualizer::enqueue_event(std::function<void()> f)
{
    impl->event_queue.push(std::move(f));
    impl->platform.wake_event();
}
inline void runtime_visualizer::enqueue_render(std::function<void()> f)
{
    impl->render_queue.push(std::move(f));
    impl->wake();
}
inline void runtime_visualizer::execture_event(std::function<void()> f)
{
    if (!f || !impl->live)
        return;
    std::latch done(1);
    std::exception_ptr error;
    impl->event_queue.push([&done, &error, f = std::move(f)] {
        try
        {
            f();
        }
        catch (...)
        {
            error = std::current_exception();
        }
        done.count_down();
    });
    impl->platform.wake_event();
    done.wait();
    if (error)
        std::rethrow_exception(std::move(error));
}
inline void runtime_visualizer::execture_render(std::function<void()> f)
{
    if (!f || !impl->live)
        return;
    std::latch done(1);
    std::exception_ptr error;
    impl->render_queue.push([&done, &error, f = std::move(f)] {
        try
        {
            f();
        }
        catch (...)
        {
            error = std::current_exception();
        }
        done.count_down();
    });
    impl->wake();
    done.wait();
    if (error)
        std::rethrow_exception(std::move(error));
}
// 回调类型与内部存储使用同一个定义，注册阶段不跨线程写入
inline void runtime_visualizer::register_initialize(std::function<void()> f)
{
    impl->cb.init = std::move(f);
}
inline void runtime_visualizer::register_destroy(std::function<void()> f)
{
    impl->cb.fini = std::move(f);
}
inline void runtime_visualizer::register_render(std::function<void(const frame_target&)> f)
{
    impl->cb.draw = std::move(f);
}
inline void runtime_visualizer::register_frame_ready(std::function<void()> f)
{
    impl->cb.ready = std::move(f);
}
inline void runtime_visualizer::register_resize(std::function<void(int, int)> f)
{
    impl->cb.resize = std::move(f);
}
inline void runtime_visualizer::register_cursor_shape(std::function<void(cursor_shape)> f)
{
    impl->cb.shape = std::move(f);
}
inline void runtime_visualizer::register_mouse_button(std::function<void(int, int, double, double, int)> f)
{
    impl->cb.button = std::move(f);
}
inline void runtime_visualizer::register_cursor_pos(std::function<void(double, double)> f)
{
    impl->cb.motion = std::move(f);
}
inline void runtime_visualizer::register_cursor_enter(std::function<void(bool)> f)
{
    impl->cb.enter = std::move(f);
}
inline void runtime_visualizer::register_scroll(std::function<void(double, double, int)> f)
{
    impl->cb.scroll = std::move(f);
}
inline void runtime_visualizer::register_key(std::function<void(int, int, int, int)> f)
{
    impl->cb.key = std::move(f);
}
inline void runtime_visualizer::register_char(std::function<void(unsigned int)> f)
{
    impl->cb.text = std::move(f);
}
inline void runtime_visualizer::register_focus(std::function<void(bool)> f)
{
    impl->cb.focus = std::move(f);
}
inline void runtime_visualizer::register_drop(std::function<void(int, const char* const*, double, double)> f)
{
    impl->cb.drop = std::move(f);
}
inline void runtime_visualizer::enable_probe(probe_options options)
{
#if PROBE_ENABLED
    impl->enable_probe(std::move(options));
#else
    (void)options;
#endif
}
inline void runtime_visualizer::register_probe_state(std::function<std::string()> function)
{
#if PROBE_ENABLED
    impl->register_probe_state(std::move(function));
#else
    (void)function;
#endif
}
inline void runtime_visualizer::register_click_result(std::function<std::string()> function)
{
#if PROBE_ENABLED
    impl->register_probe_result(std::move(function));
#else
    (void)function;
#endif
}

inline void runtime_visualizer::post_mouse_button(int b, int action, double x, double y, int mods)
{
    impl->post_mouse_button(b, action, x, y, mods);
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
inline void runtime_visualizer::post_key(int key, int scan, int action, int mods)
{
    impl->post_key(key, scan, action, mods);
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
