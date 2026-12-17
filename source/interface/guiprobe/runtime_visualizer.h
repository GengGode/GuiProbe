#pragma once

// 整个宿主工程使用同一个开关。为 0 时不编译探针及 JSON、PNG、通信实现。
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

#include <cstdint>
#include <functional>
#include <memory>
#include <string>

// 通用渲染运行时。初始化时选择窗口、离屏或共享纹理模式。
// 当前实现支持窗口、嵌入与离屏模式；共享纹理模式只保留接口，
// 输入回调和 post_* 暂时仍在事件线程分发，尚未迁到渲染线程。
struct runtime_visualizer
{
    // 初始化时选定，运行中不切换。
    enum class surface_mode
    {
        window,     // 独立窗口或嵌入式子窗口
        texture,    // 离屏共享纹理
        offscreen   // 离屏渲染，不提供共享纹理
    };

    enum class cursor_shape
    {
        arrow,          // 默认箭头
        text_input,     // 文本输入
        crosshair,      // 十字
        hand,           // 手形
        resize_all,     // 全方向移动
        resize_ns,      // 上下缩放
        resize_ew,      // 左右缩放
        resize_nesw,    // 右上左下缩放
        resize_nwse,    // 左上右下缩放
        not_allowed,    // 禁止
        hidden          // 隐藏
    };

    // 只在本实例的渲染上下文中使用，不假定默认帧缓冲为渲染目标。
    struct frame_target
    {
        unsigned int framebuffer = 0;
        int width = 0;
        int height = 0;
    };

    runtime_visualizer();
    ~runtime_visualizer();
    runtime_visualizer(const runtime_visualizer&) = delete;
    runtime_visualizer& operator=(const runtime_visualizer&) = delete;

    // ---- 生命周期 ----

    // 纹理模式要求调用线程已经绑定宿主 OpenGL 上下文。
    // 同步等待时返回初始化结果；异步时返回启动结果，后续失败记录日志。
    bool initialize(surface_mode mode = surface_mode::window, bool sync_wait = true);

    // 主动停止并等待内部线程退出，可重复调用。
    void destroy();

    // 只等待自然退出，不主动停止。
    void wait_exit();

    // 运行中不代表初始化已经完成。
    bool running() const;

    // ---- 窗口与渲染区域 ----
    // 以下配置可在初始化前设置，运行中异步生效。

    // 仅窗口模式：传入 HWND 或 X11 窗口标识，空指针表示独立窗口。
    void set_parent_window(void* parent_window);

    // 单位为物理像素。独立窗口使用屏幕坐标，子窗口使用父客户区坐标。
    // 宽高是渲染区域尺寸；纹理模式忽略位置，宽高非正时暂停出帧。
    void set_rect(int x, int y, int width, int height);

    // 纹理模式隐藏时暂停发布，保留最后一帧。
    void set_visible(bool visible);

    // 仅独立窗口，返回前拷贝 UTF-8 标题。
    void set_title(const char* title);

    // 仅窗口模式，请求键盘焦点。
    void set_focus();

    // 窗口模式更新系统光标，纹理模式通知宿主。
    void set_cursor_shape(cursor_shape shape);

    // 仅纹理模式；窗口模式自动获取系统缩放比例。
    void set_display_scale(float scale);

    // ---- 任务与重绘 ----
    // 以下接口可从任意线程调用。

    // 多次请求可合并，在渲染回调中再次请求可以持续出帧。
    void request_redraw();

    // 纹理模式的宿主帧信号，非阻塞，不强制重绘静止画面。
    void host_frame();

    // 仅窗口模式，在事件线程执行，不用于耗时工作。
    void enqueue_event(std::function<void()> func);

    // 投递任务并唤醒渲染线程。
    void enqueue_render(std::function<void()> func);

    // ---- 生命周期与渲染回调 ----
    // 所有回调都在初始化前注册，在渲染线程执行。

    // 上下文及内部资源就绪后调用。
    void register_initialize(std::function<void()> func);

    // 开启 ImGui 时在 NewFrame 和 Render 之间调用。
    void register_render(std::function<void(const frame_target& target)> func);

    // 释放上下文之前调用，允许清理用户的 OpenGL 资源。
    void register_destroy(std::function<void()> func);

    // 窗口交换缓冲或共享纹理发布后通知，不表示宿主已经消费。
    void register_frame_ready(std::function<void()> func);

    // 渲染尺寸已经由内部更新，回调仅作通知。
    void register_resize(std::function<void(int width, int height)> func);

    // 仅独立窗口：返回真允许关闭，返回假取消，默认允许。
    void register_close(std::function<bool()> func);

    // 通知纹理模式宿主更新光标。
    void register_cursor_shape(std::function<void(cursor_shape shape)> func);

    // ---- 输入回调 ----
    // 坐标原点在渲染区域左上角，单位为物理像素。
    // 按键、鼠标按钮、动作和修饰键取值与 GLFW 一致，不依赖 GLFW。
    // 动作：0 释放，1 按下，2 重复；鼠标：0 左键，1 右键，2 中键。

    void register_mouse_button(
        std::function<void(int button, int action, double x, double y, int mods)> func);
    void register_cursor_pos(std::function<void(double x, double y)> func);
    void register_cursor_enter(std::function<void(bool entered)> func);
    void register_scroll(std::function<void(double dx, double dy, int mods)> func);
    void register_key(
        std::function<void(int key, int scancode, int action, int mods)> func);

    // 字符为 Unicode 码点。
    void register_char(std::function<void(unsigned int codepoint)> func);
    void register_focus(std::function<void(bool focused)> func);

    // 路径使用 UTF-8，指针仅在回调期间有效。
    void register_drop(
        std::function<void(int count, const char* const* paths, double x, double y)> func);

    // ---- 输入投递 ----
    // 两种模式都支持任意线程异步投递，纹理模式由宿主转发。

    void post_mouse_button(int button, int action, double x, double y, int mods);
    void post_cursor_pos(double x, double y);
    void post_cursor_enter(bool entered);
    void post_scroll(double dx, double dy, int mods);
    void post_key(int key, int scancode, int action, int mods);
    void post_char(unsigned int codepoint);
    void post_focus(bool focused);

    // 返回前拷贝全部路径字符串。
    void post_drop(int count, const char* const* paths, double x, double y);

    // ---- 状态查询 ----

    // 任意线程查询；纹理模式或窗口无效时返回空指针。
    void* native_window() const;
    float display_scale() const;

    // 仅供渲染线程访问，返回最近一次使用的目标。
    const frame_target& current_target() const;

    // ---- 共享纹理 ----

    // 静态工具，不存储帧数据。共享存储只有一个 64 位无符号整数。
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

        // 检查帧槽地址对齐及无锁 64 位原子操作支持。
        static bool supported(std::uint64_t* address) noexcept;

        // 原子取得并占用最新帧，失败时不修改输出参数。
        static bool acquire(std::uint64_t* address, unsigned int& texture,
                            int& width, int& height);

        // 每次成功取得后恰好归还一次，调用前须确认 GPU 已经用完纹理。
        static void release(std::uint64_t* address);
    };

    // 仅纹理模式，窗口模式返回空指针。
    // 位 0~31 为纹理名，32~46 为宽度，47~61 为高度，62~63 为消费状态。
    // 地址在对象析构前保持稳定；宿主只通过上述工具取得和归还帧。
    std::uint64_t* frame_slot_address() const;

    // ---- GuiProbe 探针扩展 ----

    struct probe_options
    {
        std::string application;
        std::string surface = "main";
        bool allow_shutdown = false;
    };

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

#include "runtime/visualizer.inl"

#pragma pop_macro("NOMINMAX")
#pragma pop_macro("WIN32_LEAN_AND_MEAN")
#pragma pop_macro("max")
#pragma pop_macro("min")
