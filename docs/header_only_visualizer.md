# 窗口接入指南

## 交付形式

业务端只需要复制整个 `source/interface/guiprobe/` 目录。它不要求编译 GuiProbe 的 `.cpp`、配置
GuiProbe 的静态库或 DLL，也不要求引入 GuiProbe 的 CMake 工程。第三方依赖由业务工程自己
通过 vcpkg 或其它方式提供；调试端仍然使用独立的 `guiprobe.exe`。

头文件按职责分成多个文件：`runtime_visualizer.h` 顶部只保留类定义与成员声明，类外实现
集中在 `runtime/visualizer.inl`，探针实现位于 `runtime/probe.inl`，平台和传输相关实现
分别放在各自目录中。也可以使用打包脚本把它们合并成单个 `guiprobe.h`，见下文
“单头文件形式”。

当前目标是 Windows x64、C++20、OpenGL 4.3 Core。所有翻译单元必须使用相同的
`GUIPROBE_ENABLE` 取值，MSVC 建议开启 `/utf-8`。入口类 `runtime_visualizer` 直接位于
全局命名空间，不需要额外的命名空间前缀；平台、传输等内部实现类型仍位于 `guiprobe`
命名空间。

## 业务工程依赖

| 配置 | 依赖 |
| --- | --- |
| 基础窗口/离屏渲染 | C++20、`glad::glad`（vcpkg `glad` 的 `gl-api-latest`、`extensions` 特性）、`TBB::tbb`、`spdlog::spdlog`、`opengl32`、`user32`、`gdi32` |
| 默认启用探针 | 基础依赖 + `meojson::meojson`、`PNG::PNG`、`ZLIB::ZLIB` |
| `GUIPROBE_ENABLE=0` | 只需基础依赖 |

如果直接从本仓库取用 CMake 目标，可以使用 `guiprobe.runtime`（完整运行时）和
`guiprobe.client`（客户端）；复制到其它工程时只需按照上表配置包含路径与链接库。

## 单头文件形式

在仓库根目录执行：

```powershell
cmake --build --preset win-x64-debug --target guiprobe_single_header
```

生成的单头文件位于 `build/win-x64-debug/generated/guiprobe.h`。也可以在仓库根目录直接
调用 CMake 脚本：

```powershell
cmake "-Damalgamate_entry=source/interface/guiprobe/runtime_visualizer.h" `
      "-Damalgamate_output=build/guiprobe.h" `
      -P cmake/amalgamate.cmake
```

脚本只依赖 CMake。它从入口头文件出发，把 `amalgamate_root`（默认是入口所在目录）内
被引用的头文件逐个展开到引用位置，并跳过已经合并过的文件；系统头文件和第三方库头文件
原样保留。生成的 `guiprobe.h` 可以单独复制到业务工程，用 `#include <guiprobe.h>` 包含，
包含路径指向它所在目录即可，其余依赖配置与多文件形式相同。

单头文件只打包运行时入口所需的代码（含探针实现），不包含调试端的 `client.h` 和
命令行；`GUIPROBE_ENABLE` 等开关保留。修改任何源头的
头文件后需要重新运行脚本生成，不要直接修改生成文件。单独的 `runtime_visualizer.h`
会保留所有 `.inl` 文件与相对路径，因此两条交付路径可以并存。

## 最小接入步骤

1. 复制 `source/interface/guiprobe/`，保留其中的 `.inl` 文件与相对目录。
2. 保留原有渲染后端和输入处理，在 `register_initialize`、`register_render`、
   `register_resize`、`register_destroy` 中注册原有回调。
3. 在初始化之前注册鼠标、光标、滚轮、键盘、字符、焦点和拖放回调；坐标相对完整视图
   左上角。
4. 只在需要调试时、初始化之前调用 `enable_probe`。
5. 设置父窗口（仅嵌入模式）、矩形和显隐，再调用 `initialize(mode, sync_wait)`；在父窗口
   销毁前调用 `destroy()`。

```cpp
#include <guiprobe/runtime_visualizer.h>

visualizer.register_initialize([&] { backend.create_resources(); });
visualizer.register_render([&](const runtime_visualizer::frame_target& target) {
    glBindFramebuffer(GL_FRAMEBUFFER, target.framebuffer);
    backend.resize(target.width, target.height);
    backend.render();
});
visualizer.register_resize([&](int width, int height) {
    layout.resize(width, height);
});
visualizer.register_mouse_button([&](int button, int action, double x, double y, int mods) {
    input.mouse_button(button, action, x, y, mods);
});

if (debug_requested)
    visualizer.enable_probe({.application = "MyViewer"});

visualizer.set_parent_window(parent_window); // 独立窗口或离屏模式不设置
visualizer.set_rect(0, 0, width, height);
if (!visualizer.initialize(runtime_visualizer::surface_mode::window, true))
    return 1;
// 独立离屏：visualizer.initialize(runtime_visualizer::surface_mode::offscreen, true);
```

启动成功后可以在调试端用 `guiprobe list --json` 找到 `application`、PID 对应的会话。
`initialize` 在 `sync_wait=true` 时等待内部初始化结束并返回结果；异步启动时它只返回
启动结果，后续失败通过 spdlog 记录日志。当前没有 `wait_ready`、`failure` 一类查询接口。

## 回调与线程约定

- `register_initialize`、`register_resize`、`register_render`、`register_destroy`、
  `register_frame_ready`、`register_close` 在渲染线程同步执行。`register_render` 收到的
  `frame_target` 只在当前回调期间借用，尺寸变化后会更换 FBO。
- `register_close` 用于独立窗口：事件线程把关闭决定交给渲染线程执行回调，返回 `true`
  允许关闭，返回 `false` 取消；未注册时默认允许。`register_cursor_shape` 是纹理模式的
  宿主光标通知，目前纹理模式未实现，回调不会被调用。
- 当前实现中的输入回调——`register_mouse_button`、`register_cursor_pos`、
  `register_cursor_enter`、`register_scroll`、`register_key`、`register_char`、
  `register_focus`、`register_drop`——以及 `post_*` 投递的任务仍在事件线程执行；设计稿中
  “输入回调统一在渲染线程”的目标尚未完成，后续再迁移。
- 鼠标按钮编号 0/1/2 分别表示左/右/中键，动作 1 表示按下、0 表示释放，修饰键位与
  GLFW 一致；滚轮回调参数为 `(dx, dy, mods)`，键盘回调为
  `(key, scancode, action, mods)`，字符回调使用 Unicode 码点。探针点击复用同一组输入
  回调，不移动系统鼠标、不抢焦点。
- `register_probe_state` 和 `register_click_result` 在渲染线程调用。前者必须返回 UTF-8
  JSON 对象字符串；不注册时截图中的 `state` 为 `{}`。后者返回释放事件命中的业务目标
  路径，空字符串表示未命中；不注册时响应中的 `hit_reported` 为 `false`，此时
  `hit:false` 和 `target:null` 不能当成真实未命中。
- `enqueue_event` 与 `enqueue_render` 可从任意线程调用。渲染队列中的任务在下一次绘制前
  执行；`request_redraw()` 只唤醒绘制，不重复播放动画。
- 回调在初始化前注册，捕获对象需要活到 `destroy()` 完成。不要在回调中析构
  `runtime_visualizer`；从运行时线程调用 `destroy()` 只会请求停止。

## 视图、尺寸与呈现

`set_rect(x, y, width, height)` 使用物理像素。嵌入模式下 `x`、`y` 相对父窗口客户区，
独立窗口下使用屏幕坐标，离屏模式忽略位置。宽高就是渲染区域尺寸，FBO 始终覆盖完整
尺寸；不再提供独立的裁剪矩形。`set_rect` 和 `set_visible` 可在初始化前设置，运行中
通过事件队列异步生效。`set_title`、`set_focus`、`set_cursor_shape` 主要服务于窗口
模式，离屏模式不影响渲染。`surface_mode::texture` 共享纹理模式目前只保留接口，调用
`initialize` 会返回 `false`。离屏模式不要求父窗口、不呈现、不抢焦点，仍然运行相同的
消息泵、渲染回调和探针逻辑。

## 探针配置

```cpp
struct probe_options
{
    std::string application;   // 必填，用于实例发现
    std::string surface = "main";
    bool allow_shutdown = false;
};
```

`enable_probe` 只能在 `initialize` 之前调用一次，`surface` 当前只接受 `"main"`。
`allow_shutdown` 默认为 `false`，真实业务实例默认不开放远程关闭；只有显式打开后，
`hello` 才会声明 `shutdown` 操作。

## 关闭探针

在整个宿主目标（包括所有翻译单元）上定义 `GUIPROBE_ENABLE=0`。此时：

- `enable_probe`、`register_probe_state`、`register_click_result` 不执行任何操作；
- 头文件不包含 `meojson`、`libpng`、`zlib`、管道与协议实现；
- 基础窗口、离屏 FBO、输入映射和渲染回调仍然可用，只需要基础依赖。

不能在同一进程的不同翻译单元中混用 `GUIPROBE_ENABLE=0/1`。不要为了关闭探针而引入
`client.h`；客户端只属于调试端。

## 已验证行为

测试中的独立翻译单元用例让两个 `.cpp` 同时包含入口并分别验证：

- 关闭探针时构建和离屏渲染成功，且不链接 JSON/PNG 库；
- 开启探针时通过命令行客户端完成实例发现、采集、状态读取和关闭。

当前示例只覆盖一个 `main` 表面。若要接入真实业务，建议先用同一个渲染回调验证
`enable_probe` 打开前后的产物一致，再逐步加入业务状态和命中目标。
