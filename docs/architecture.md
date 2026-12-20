# 架构设计

## 一、目标

GuiProbe 让已经拥有自己窗口、渲染线程和 OpenGL 上下文的应用，只增加少量接入代码就能被
AI 或自动化测试观察和操作。调试端运行在独立进程中，通过本机命名管道与应用通信：

```text
AI / 自动化脚本
       │  guiprobe.exe
       ▼
本机命名管道（长度前缀帧：JSON + PNG）
       │
       ▼
业务进程内的 runtime_visualizer
  ├─ 事件线程：载体窗口、消息泵、宿主回调投递
  ├─ 渲染线程：OpenGL 4.3 Core 上下文、FBO、业务渲染回调
  └─ 探针服务：会话登记、监听、命令序列化、同帧采集
```

调试能力是可选的：没有调用 `enable_probe` 时不会登记实例、创建监听或执行编码；
`GUIPROBE_ENABLE=0` 时相关实现完全不参与编译。

## 二、目录与构建

工程沿用模板式 CMake 结构：

- 根 `CMakeLists.txt` 在 `project()` 之前加载 `cmake/vcpkg_env.cmake`，配置 vcpkg 工具链、
  本地 `.vcpkg-root`/triplet 文件和依赖安装缓存。
- `cmake/project_setting.cmake` 统一 C++20、输出目录、公共头文件搜索路径、编译选项与
  `auto_add_all_subdirectory()` 宏。
- `source/` 通过 `auto_add_all_subdirectory()` 收集子目录。`interface/` 既是业务端要复制的
  纯头文件目录（`guiprobe/`），也是仓库内接口目标（`guiprobe.interface`、`guiprobe.runtime`、
  `guiprobe.client`）的定义位置；`cli/` 生成独立的 `guiprobe.exe`。
- `runtime_visualizer.h` 顶部只保留类定义与成员声明，方法实现放在
  `runtime/visualizer.inl`，探针实现放在 `runtime/probe.inl`。`cmake/amalgamate.cmake`
  按引用关系展开项目内头文件，生成单个自包含的运行时头文件，并保留条件编译分支。
- `tests/` 与 `examples/` 是可选的子目录，由 `BUILD_TESTING` 与 `BUILD_EXAMPLES` 控制。
- 顶层 `CMakeLists.txt` 使用通用的 `cmake/auto_increment_version.cmake`：配置时比较 Git
  提交与 `.build_version`，工作区干净且提交变化时递增 `.version` 的补丁号并更新
  `.build_version`，子目录通过编译定义使用解析出的版本号；`cmake/` 只存放与具体项目无关的通用脚本。

## 三、运行时边界

`runtime_visualizer` 拥有两类线程：

- 事件线程创建 `CS_OWNDC` 载体窗口并运行消息泵。嵌入模式下它是父窗口的子窗口，负责
  输入回调与可见区域；离屏模式下它是隐藏的顶层窗口，只作为 GL 载体。
- 渲染线程创建 WGL 4.3 Core 上下文、承载颜色/深度的 FBO 和 OpenGL 资源，并同步执行
  业务的 `register_initialize`、`register_resize`、`register_render` 与 `register_destroy`。

渲染目标始终是运行时自己的 FBO；业务回调收到 `frame_target{framebuffer, width, height}` 后
可以继续使用自己的后端。每次绘制完成后帧号递增；采集时在同一渲染线程内绘制、读取
业务状态、读回 FBO 像素并编码 PNG，因此元数据与图片来自同一帧。

跨线程任务通过基于 TBB 并发队列和 Win32 事件唤醒的任务队列传递：`enqueue_event` 由
事件线程处理，`enqueue_render` 由渲染线程在下一次绘制前处理。探针命令与业务回调共享
同一套队列，不额外创建线程去调用业务代码。输入回调在事件线程执行。

## 四、本机进程通信

每个实例创建唯一会话 ID 并写入会话文件，同时在命名管道
`\\.\pipe\guiprobe-<session_id>` 上监听；管道拒绝远程客户端。调试端先读取会话目录
（默认 `%LOCALAPPDATA%\GuiProbe\sessions`，可用 `GUIPROBE_REGISTRY_DIR` 覆盖），再连接对应
会话。会话文件包含 `session_id`、`application`、`pid`、`process_start` 和 `started_at`；
发现实例时会清理进程已退出或进程创建时间不匹配的残留文件。

连接上的消息是 24 字节固定头和紧随其后的载荷。具体字节布局、请求/响应字段与错误码见
[本机协议](protocol.md)。服务端对同一实例的命令处理做序列化，多个连接可以同时存在。
超时、断线或客户端关闭只结束当前连接或请求，不撤销已经生效的点击和尺寸调整。

## 五、模块

| 头文件 | 职责 |
| --- | --- |
| `wire/wire.h` | 帧头编码解码与长度/类型校验 |
| `capture/png.h` | libpng 简化 API 的 RGBA8 编解码封装 |
| `transport/io.h` | 带截止时间的重叠命名管道读写 |
| `transport/registry.h/.inl` | 会话目录、登记文件、存活检查、管道命名 |
| `platform/window.h` | 载体窗口、消息泵、输入映射 |
| `platform/surface.h` | WGL 上下文、FBO、读回、窗口呈现 |
| `runtime/task_queue.h` | 事件线程/渲染线程任务队列 |
| `runtime/visualizer.inl` | `runtime_visualizer` 的窗口、渲染、输入投递实现 |
| `runtime_visualizer.h` | 运行时公开声明与 `frame_slot` 帧槽接口 |
| `runtime/server.h` | 实例登记、管道监听、连接工作线程与错误响应 |
| `runtime/probe.inl` | `hello/resize/click/capture/shutdown` 语义 |
| `client.h/.inl` | 同步客户端、请求编号与二进制图像读取 |

## 六、依赖与裁剪

基础运行时依赖 `glad::glad`、`TBB::tbb`、`spdlog::spdlog`、`opengl32`、`user32`、`gdi32`
和标准 C++20。启用探针还需要 `meojson::meojson`、`PNG::PNG`、`ZLIB::ZLIB`。
`GUIPROBE_ENABLE=0` 必须对整个宿主的所有翻译单元保持一致；此时探针相关入口变成空操作，
头文件不再包含 JSON、PNG 或通信实现。

当前不提供跨平台抽象、ImGui 自动识别、共享纹理或远程监听；`surface_mode::texture` 仅保留
接口，初始化会返回 `false`。调试命令只操作 `main` 表面，不合成外层宿主窗口。
