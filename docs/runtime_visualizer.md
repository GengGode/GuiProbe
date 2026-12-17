# runtime_visualizer 接口设计

这是通用渲染运行时的设计稿，不是现有 `runtime_visualizer.h` 的使用说明。目标是用同一套接口支持独立窗口、嵌入式子窗口和离屏共享纹理。

当前仓库已按第 2 节的公开声明和调用方式完成接口对齐，并在此基础上保留了 GuiProbe 的
`enable_probe`、`register_probe_state`、`register_click_result` 扩展方法。`surface_mode::texture`
目前只有接口占位；输入回调也仍在事件线程执行，尚未完成到渲染线程的迁移。

## 1. 线程与输入分发

**原生输入由事件线程接收，用户输入回调统一在渲染线程执行。** 线程分工取决于谁使用输入数据，而不是谁收到系统消息。

- **窗口模式**：既接收原生输入，也允许宿主通过 `post_*` 投递输入。事件线程拥有原生窗口，负责消息循环、窗口移动和显隐、焦点、鼠标捕获、系统光标及输入转换。它将输入按值入队并唤醒渲染线程，不等待用户回调返回。
- **纹理模式**：不创建事件线程。宿主换算坐标，通过 `post_*` 写入同一套输入队列。宿主负责系统焦点、鼠标捕获及光标更新。
- **渲染线程**：持有当前 OpenGL 上下文，按顺序分发输入、更新工具和相机、绘制场景及 ImGui，最后交换缓冲或发布纹理。

例如鼠标按下时，事件线程应立即捕获鼠标，保证拖出窗口后仍能收到释放消息。至于这次按下应该拖动 ImGui 控件、旋转相机还是开始测量，由渲染线程决定。这样工具和相机不需要与事件线程共享可变状态，纹理模式也不需要为了回调额外创建线程。

代价是长帧会延迟交互反馈。即使系统消息仍能及时处理，渲染线程被耗时任务占用时，工具也不能即时响应。文件读取、解压等耗时工作应放到工作线程，只把准备好的数据交给渲染线程。宿主 UI 更新应异步投递回宿主自己的 UI 线程。

### 输入顺序与捕获

1. 原生输入和 `post_*` 走相同的队列。`post_*` 只投递内部事件，不移动系统鼠标或改变系统焦点。多窗口联动时，转发方须避免循环转发。输入到达时唤醒渲染线程，隐藏时仍处理任务和必要的状态清理。
2. 开启 ImGui 时，在渲染线程将输入传给 ImGui，再按鼠标、键盘捕获状态决定是否分发给应用。ImGui 捕获鼠标时优先使用其光标形状，否则使用工具指定的形状。
3. 按下和释放要配对。例如工具收到按下，拖动中即使 ImGui 开始捕获鼠标，工具仍要收到对应的释放或取消。丢失焦点或鼠标捕获时清理按下状态，避免拖拽卡住。
4. 仅在业务允许时合并连续移动事件，不能跨越按下、释放、滚轮等事件合并。自由画笔等依赖完整轨迹的操作保留全部采样。
5. `register_close` 是异步关闭决策：事件线程暂缓关闭，渲染线程执行回调并将结果投回事件线程。事件线程不在窗口过程中同步等待渲染线程。

## 2. 建议的头文件声明

公开声明只依赖标准库。原生窗口、OpenGL 加载器、TBB 队列、`std::latch`、日志及 ImGui 均放在实现部分。以下是 `runtime_visualizer.h` 的声明部分，不含实现。

```cpp
#pragma once

#include <cstdint>
#include <functional>
#include <memory>

struct runtime_visualizer
{
    // 初始化时选定，运行中不切换
    enum class surface_mode
    {
        window,     // 独立窗口或嵌入式子窗口
        texture,     // 离屏共享纹理
        offscreen     // 离屏渲染，未提供共享纹理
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

    // 只在本实例的渲染上下文中使用，不假定默认帧缓冲为渲染目标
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

    // 纹理模式要求调用线程已绑定宿主 OpenGL 上下文
    // 同步等待时返回初始化结果；异步时返回启动结果，后续失败记录日志
    bool initialize(surface_mode mode = surface_mode::window,
                    bool sync_wait = true);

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

    // 纹理模式隐藏时暂停发布，保留最后一帧
    void set_visible(bool visible);

    // 仅独立窗口，返回前拷贝 UTF-8 标题
    void set_title(const char* title);

    // 仅窗口模式，请求键盘焦点
    void set_focus();

    // 窗口模式更新系统光标，纹理模式通知宿主
    void set_cursor_shape(cursor_shape shape);

    // 仅纹理模式；窗口模式自动获取系统缩放比例
    void set_display_scale(float scale);

    // ---- 任务与重绘 ----
    // 以下接口可从任意线程调用

    // 多次请求可合并，在渲染回调中再次请求可持续出帧
    void request_redraw();

    // 纹理模式的宿主帧信号，非阻塞，不强制重绘静止画面
    void host_frame();

    // 仅窗口模式，在事件线程执行，不用于耗时工作
    void enqueue_event(std::function<void()> func);

    // 投递任务并唤醒渲染线程
    void enqueue_render(std::function<void()> func);

    // ---- 生命周期与渲染回调 ----
    // 所有回调在初始化前注册，在渲染线程执行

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

    // 仅独立窗口：返回真允许关闭，返回假取消，默认允许
    void register_close(std::function<bool()> func);

    // 通知纹理模式宿主更新光标
    void register_cursor_shape(std::function<void(cursor_shape shape)> func);

    // ---- 输入回调 ----
    // 坐标原点在渲染区域左上角，单位为物理像素
    // 按键、鼠标按钮、动作和修饰键取值与 GLFW 一致，不依赖 GLFW
    // 动作：0 释放，1 按下，2 重复；鼠标：0 左键，1 右键，2 中键

    void register_mouse_button(
        std::function<void(int button, int action, double x, double y, int mods)> func);
    void register_cursor_pos(std::function<void(double x, double y)> func);
    void register_cursor_enter(std::function<void(bool entered)> func);
    void register_scroll(std::function<void(double dx, double dy, int mods)> func);
    void register_key(
        std::function<void(int key, int scancode, int action, int mods)> func);

    // 字符为 Unicode 码点
    void register_char(std::function<void(unsigned int codepoint)> func);
    void register_focus(std::function<void(bool focused)> func);

    // 路径使用 UTF-8，指针仅在回调期间有效
    void register_drop(
        std::function<void(int count, const char* const* paths, double x, double y)> func);

    // ---- 输入投递 ----
    // 两种模式均支持任意线程异步投递，纹理模式由宿主转发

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

    // 任意线程查询；纹理模式或窗口无效时返回空指针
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
        static bool acquire(std::uint64_t* address, unsigned int& texture,
                            int& width, int& height);

        // 每次成功取得后恰好归还一次，调用前须确认 GPU 已用完纹理
        static void release(std::uint64_t* address);
    };

    // 仅纹理模式，窗口模式返回空指针
    // 位 0~31 为纹理名，32~46 为宽，47~61 为高，62~63 为消费状态
    // 地址在对象析构前稳定；宿主只通过上述工具取得和归还帧
    std::uint64_t* frame_slot_address() const;

private:
    struct impl_t;
    std::unique_ptr<impl_t> impl;
};
```

## 3. 使用约定

### 初始化与退出

- 先注册回调、配置尺寸和可见性，再调用 `initialize`。窗口模式无父窗口即为独立窗口；运行中改变父窗口后，应按新坐标系重新设置矩形。不提供可见区域裁剪。
- `sync_wait = true` 用 `std::latch` 等待内部初始化和用户初始化回调完成。成功、失败和提前停止都必须使等待结束，且只能释放一次。无需公开 `future` 或额外的就绪接口。
- `sync_wait = false` 不等待渲染线程就绪。纹理模式仍须同步检查 `frame_slot::supported(&published_slot)` 并取得宿主当前上下文的共享信息；同步阶段失败直接返回 `false`。
- 不在内部线程或回调中调用 `destroy()`、`wait_exit()` 或析构实例，避免等待自身。纹理模式下，宿主先停止取帧并归还已占用的帧。随后在宿主侧调用 `destroy()`，先停止渲染、释放 GL 资源，再由事件线程销毁窗口（如有）。宿主须在销毁父窗口或共享上下文之前完成这一步。

### 渲染与帧节奏

- 两种模式都绘制到指定 FBO。窗口模式将结果复制到窗口并交换缓冲；纹理模式只共享颜色纹理，不传递 FBO 名称。
- Windows 使用 Win32 / WGL 和 `DwmFlush`。Linux 窗口使用 X11 / GLX，交换间隔设为 1。Linux 离屏纹理没有窗口交换提供的垂直同步，由宿主每帧调用 `host_frame()` 为连续渲染提供节奏。
- `request_redraw()` 表示画面需要更新，`host_frame()` 仅提供节奏。一次性更新可按需出帧；Linux 纹理模式下，渲染回调自请求的连续帧等待下一次宿主信号，避免空转。宿主信号不累计补帧。
- `RUNTIME_VISUALIZER_ENABLE_IMGUI` 只控制实现。启用后，在 `register_render` 回调内直接绘制 ImGui，回调结束后由实现叠加到同一 FBO。按需渲染时，活动控件、悬停计时等需要后续帧。多实例并发使用 ImGui 时需要隔离每个渲染线程的当前上下文。

### 三种启动方式

以下片段分别展示启动配置，实例由宿主持有。省略了业务渲染回调、错误处理和资源释放。

```cpp
// 独立窗口
runtime_visualizer demo;
demo.set_title("Demo");
demo.set_rect(100, 100, 1600, 900);
demo.set_visible(true);
demo.initialize();
demo.wait_exit();
```

```cpp
// 嵌入式子窗口
runtime_visualizer view;
view.set_parent_window(parent_hwnd);
view.set_rect(0, 0, 800, 600);
view.set_visible(true);
view.initialize(runtime_visualizer::surface_mode::window, false);
```

```cpp
// 离屏共享纹理：调用线程已绑定宿主 OpenGL 上下文
runtime_visualizer preview;
preview.set_rect(0, 0, 1024, 1024);
preview.set_visible(true);
if (preview.initialize(runtime_visualizer::surface_mode::texture, true))
{
    auto* slot = preview.frame_slot_address();
    // 宿主将输入坐标换算到纹理像素，显示时按第 4 节取得和归还帧
    preview.post_cursor_pos(100.0, 200.0);
}
```

## 4. 共享纹理：单个 `uint64_t` 发布与占用协议

适用于单生产者、单消费者，消费者同时最多持有一帧。`frame_slot_address()` 指向唯一的共享变量，`frame_slot` 只是静态工具。宿主不需要知道缓冲区编号或数量。生产者可以复用纹理池，也可以每帧创建新纹理，不要求三缓冲或固定轮换顺序。

### 位布局

从最低位开始，**32 + 15 + 15 + 2 = 64 位**，无预留位。全零表示没有可用帧。

- 位 0～31：当前发布的 OpenGL 纹理 ID，必须非零。
- 位 32～46：宽度，15 位。
- 位 47～61：高度，15 位。
- 位 62～63：消费状态，`00` 空闲、`01` 占用当前帧、`10` 占用旧帧。`11` 是非法组合，不允许写入。

宽高各可编码 1～32767，实际尺寸还受 OpenGL 实现限制。打包前校验尺寸，超限时拒绝发布并记录日志，不得截断。移位前将各字段转为 `std::uint64_t`。

### 初始化时检测无锁原子操作支持

纹理模式要求对实际帧槽执行无锁 64 位原子操作。初始化时检查一次即可，不必每帧检测。地址为空、对齐不满足要求或操作不是无锁时，记录原因并让 `initialize` 返回 `false`，不回退到内部锁。窗口模式跳过此检查。

实现使用 C++20 的 `<atomic>`。生产者在 `impl_t` 中按 `required_alignment` 声明帧槽：

```cpp
alignas(std::atomic_ref<std::uint64_t>::required_alignment)
std::uint64_t published_slot = 0;
```

`is_always_lock_free` 表示编译目标是否保证始终无锁。值为 `false` 不代表当前环境不支持，因此不以全局 `static_assert` 拒绝编译，而是对实际帧槽调用 `is_lock_free()`。构造 `atomic_ref` 之前必须先检查地址对齐，即使编译目标保证无锁也不例外。

```cpp
inline bool runtime_visualizer::frame_slot::supported(std::uint64_t* address) noexcept
{
    using atomic_slot = std::atomic_ref<std::uint64_t>;
    if (!address || reinterpret_cast<std::uintptr_t>(address) % atomic_slot::required_alignment != 0)
        return false;

    if constexpr (atomic_slot::is_always_lock_free)
        return true;
    return atomic_slot(*address).is_lock_free();
}
```

调用方须保证非空地址指向仍在生命周期内的 `std::uint64_t` 对象。检测只验证本端的对齐和无锁能力。跨 DLL 或语言使用时，宿主也须确认其原子操作与生产端兼容，不能用普通读写访问共享值。

### 消费者：取得与归还

`acquire` 读取完整的 64 位值。地址为空、没有有效帧或状态不是 `idle` 时返回 `false`。否则用比较交换（CAS）把同一个值的状态从 `idle` 改为 `current`。若发布值已经变化，重新检查并重试。只从 CAS 成功的那一帧解码纹理 ID 和尺寸，不能先读取 ID 再单独设置占用位。

```cpp
using frame_slot = runtime_visualizer::frame_slot;
unsigned int texture = 0;
int width = 0, height = 0;
if (frame_slot::acquire(slot, texture, width, height))
{
    // 在宿主共享上下文中重新绑定纹理，提交所有采样该纹理的绘制命令
    // 确认 GPU 已执行完这些命令；若异步检测，则将归还推迟到确认完成时
    frame_slot::release(slot);
}
```

`release` 使用 `fetch_and(~state_mask, std::memory_order_release)` 清除最高两位，保留最新发布的纹理 ID 和尺寸。无论生产者是否已发布新帧，归还操作都相同。只对成功取得的帧归还一次，归还后不得继续采样；协议不含凭证，重复归还可能误清下一次占用。

### 生产者：发布与资源回收

生产者在内部持有当前发布的纹理，另可保留一张消费者仍在使用的旧纹理 `retained`。二者都不能作为写入目标，也不能在调整尺寸时原地重建。新帧完成后，生产者按 CAS 比较的旧状态决定如何发布：

- `idle`：新帧以 `idle` 发布。替换成功后，原发布纹理和已归还的 `retained` 均可回收。
- `current`：新帧以 `previous` 发布。替换成功后，将原发布纹理保留为 `retained`。若此前还保留着更早的纹理，说明宿主已归还它并取得了当前帧，更早的纹理可以回收。
- `previous`：新帧仍以 `previous` 发布。继续保护同一张 `retained`，只回收刚被替换的、未被占用的发布纹理。

整个 64 位值必须一次 CAS 替换，不能先判断状态再直接 `store`。CAS 失败时按最新状态重新计算，成功前不得回收原资源。生产者若观察到 `previous` 已变为 `idle` 或 `current`，即可回收旧的 `retained`，不必等待下一次发布。

例如宿主取得 A 后，生产者发布 B，状态从 `current` 变为 `previous`，A 留在生产者内部。随后发布 C、D 时，B、C 都可回收，A 始终不被覆盖。宿主归还时只清除状态位，最新发布的 D 不变，A 才可复用。

### 原子访问与 GPU 完成条件

- 共享变量满足 `std::atomic_ref<std::uint64_t>::required_alignment`，运行期间双方通过 `std::atomic_ref` 访问。读取使用 `acquire`，取得和发布的 CAS 成功使用 `acq_rel`、失败使用 `acquire`。
- **发布前**：生产者在绘制后插入 GPU 栅栏并提交命令，确认写入完成后再发布。消费端只会取得已完成的纹理。
- **归还前**：宿主在最后一次实际采样命令后插入 `glFenceSync` 并 `glFlush()`，可在后续帧用 `glClientWaitSync` 检测完成后再调用 `release`。栅栏由宿主自行管理，不写入共享变量。`ImGui::Image()` 只记录绘制请求，不能在其返回后立即归还。
- **退出时**：宿主停止取帧、确认消费完成并归还，生产者停止发布、将共享值置零后再回收资源。`frame_ready` 和 `host_frame()` 均不表示消费完成。

两位状态只表示消费者持有哪一代纹理，不表示 GPU 进度。安全复用的前提是双方分别遵守发布和归还的完成条件。
