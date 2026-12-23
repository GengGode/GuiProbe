# GuiProbe

GuiProbe 是面向 AI 和自动化测试的原生 Windows GUI 调试工具。应用通过一个可选启用的
Header-Only 窗口运行时开放调试入口，调试端使用独立的 `guiprobe.exe` 经本机命名管道
发现实例、发送输入、调整视图尺寸，并取回同一渲染帧的 PNG 与业务状态。它不接管系统
鼠标、不采集桌面，也不依赖桌面自动化。

## 组成

| 路径 | 内容 |
| --- | --- |
| `source/interface/` | 业务端复制的纯头文件运行时、客户端与服务端实现，以及仓库内 CMake 接口目标 |
| `source/cli/` | 独立的 `guiprobe.exe` 命令行工具 |
| `examples/demo.cpp` | 可被命令行驱动的示例程序 |
| `tests/` | 单元测试、跨进程验收和独立翻译单元测试 |
| `cmake/amalgamate.cmake` | 将运行时入口递归合并为单个头文件的 CMake 打包脚本 |
| `docs/` | 架构、接入、协议与命令行说明 |

CMake 工程组织参考了
[cpp-cmake-project-template](https://github.com/GengGode/cpp-cmake-project-template)
（`cmake/` 配置脚本、`source/` 自动子目录、vcpkg 清单、版本生成与统一编译选项）。

## 环境与依赖

- Windows 10 x64、Visual Studio 2022 的 C++ 工具链（MSVC 19.44）、Windows SDK 10.0.26100。
- CMake 3.25+、vcpkg，以及支持 OpenGL 4.3 Core 的桌面驱动。
- vcpkg 清单依赖：`meojson` 5.1.2、`libpng` 1.6.58、`zlib` 1.3.2、`glad` 0.1.36
  （`gl-api-latest`、`extensions` 特性）、`tbb`（关闭默认特性）和 `spdlog`，默认
  triplet 为 `x64-windows-static-md`。
- 构建、单头文件打包和 C++ 测试只需要 CMake。可选的端到端验收脚本
  `tests/e2e.py` 需要 Python 3.10+ 与 Pillow，不参与 CTest 注册。

## 构建与测试

在仓库根目录准备本机专用的 `.vcpkg-root`（已忽略，不提交），内容只有一行 vcpkg 根目录；
也可以设置环境变量 `VCPKG_ROOT`。

```powershell
cmake --preset win-x64-debug
cmake --build --preset win-x64-debug
ctest --preset win-x64-debug --output-on-failure
```

首次配置会按 `vcpkg.json` 自动安装依赖到 `build/win-x64-debug/vcpkg_installed`。已安装
状态存在且 `vcpkg.json` 内容未变化时，配置会输出 `vcpkg 依赖未变化，跳过安装`
并跳过安装；overlay 内容变化不会单独触发重装，需要重新安装时直接删除对应的 `build`
目录即可。未设置 `VCPKG_ROOT` 或 `.vcpkg-root` 时不会强制使用 vcpkg，可在外部工具链或
系统依赖下自行配置。vcpkg 清单默认位于仓库根目录，也可通过 `-DVCPKG_MANIFEST_DIR=<目录>`
指定其它位置。Release 使用 `win-x64-release` 预设。版本号由 `.version` 管理：配置时
`cmake/auto_increment_version.cmake` 比较 Git 提交与 `.build_version`，在工作区干净且
提交变化时自动增加补丁版本并写回这两个文件；命令行通过编译定义获取解析出的版本号。
这两个版本文件的改动需要随代码一起提交；工作区有未提交修改时不会自动改版本号。

`e2e` 验收脚本不注册到 CTest，配置阶段也不会查找 Python。需要时先完成构建，再手动运行
（Python 3.10+ 且安装 Pillow）：

```powershell
python tests/e2e.py `
    build/win-x64-debug/bin/Debug/guiprobe_demo.exe `
    build/win-x64-debug/bin/Debug/guiprobe.exe `
    build/win-x64-debug/tests/evidence
```

单头文件验证测试由 CMake 生成，不依赖 Python。

测试包括协议帧、PNG、实例登记与管道、真实 OpenGL 离屏表面、持久会话、
“两个翻译单元同时包含入口”、“关闭探针后不链接 JSON/PNG 依赖”的独立构建，
以及将头文件打包成单个 `guiprobe.h` 后在打开/关闭探针两种配置下的编译和运行。
没有可用 OpenGL 4.3 Core 时，部分测试会以退出码 77 跳过，其余测试会直接失败；跳过
不能视为通过。

## 运行样例

终端 A 从仓库根目录启动：

```powershell
.\build\win-x64-debug\bin\Debug\guiprobe_demo.exe --offscreen --ipc
```

终端 B 指定会话操作。示例中假定只有一个示例实例；存在多个实例时按 `list` 返回的
`session_id` 和 PID 明确选择。

```powershell
$probe = '.\build\win-x64-debug\bin\Debug\guiprobe.exe'
$items = @((& $probe list --json | ConvertFrom-Json).instances | Where-Object application -eq GuiProbeDemo)
if ($items.Count -ne 1) { throw '请选择唯一的示例会话' }
$sid = $items[0].session_id
& $probe --session $sid hello --json
& $probe --session $sid capture --json
$press = & $probe --session $sid click 704 64 --json | ConvertFrom-Json
if (!$press.ok -or !$press.hit) { throw '按钮未命中' }
& $probe --session $sid capture --after-command $press.command_id --json
& $probe --session $sid shutdown --json
```

`capture` 默认将结果写到 `artifacts/<session_id>/<snapshot_id>/frame.png` 和同目录的
`snapshot.json`，不会覆盖已有文件。`GUIPROBE_ARTIFACT_ROOT` 可以指定产物根目录。
`GUIPROBE_REGISTRY_DIR` 可以覆盖实例登记目录，默认是
`%LOCALAPPDATA%\GuiProbe\sessions`，便于在受限环境中运行测试。

## 性能测试记录

2026-12-23 使用 `guiprobe_color_game` 做了一次 AI 读图/操作效率测试。被测会话为 DSH
`0.3.0-rc.4` 中的 `deepseek-flash`，由 AI 通过 GuiProbe 的 `capture` 截图、`read_image`
读图，再调用 `click` 点击完成，没有用脚本扫描像素。固定配置为 `seed=20261223`、
`rounds=10`、`960×640`、`block-size=72`、`margin=32`；旧上下文和全新子对话两次运行的
目标序列哈希一致，均为 `0x2bfcc1d78166da01`。

测试方式：

- **旧上下文**：在同一会话中先完成游戏实现，再执行 10 轮测试；
- **全新子对话**：启动独立上下文的子代理，只给它测试任务说明。每轮通过一次 `read_image`
  读图，再用一次合并的 `pwsh` 调用执行 `click` 和 `capture --after-command`，避免人为
  增加一次模型往返；
- 另一次流程未对齐的新子对话把 click 和 capture 拆成两个模型步骤，第 3–10 轮平均反应
  约 3.99s、最佳 3.613s；它用来说明额外一次模型往返的影响，未计入下表。

### 结果

| 指标 | 旧上下文 | 全新子对话 | 变化 |
| --- | ---: | ---: | ---: |
| 命中 / 点击 | 10 / 10 | 10 / 10 | 准确率均为 100% |
| 最佳单轮反应 | 2.525 s | 2.225 s | -11.9% |
| 第 3–10 轮平均反应 | 3.304 s | 2.685 s | -18.7% |
| 每轮模型阶段（第 3–10 轮） | 2.869 s | 2.273 s | -20.8% |
| 每轮工具阶段（第 3–10 轮） | 0.420 s | 0.396 s | -5.7% |
| 每次模型请求 cacheRead | 约 22.3 万 tokens | 约 2.5 万 tokens | -88.8% |
| 整个测试 turn 总时长 | 111.397 s | 50.172 s | -55.0% |
| 整个 turn 审批等待 | 7.127 s | 0 s | 消除 |
| 整个 turn 总 tokens | 7.502M | 0.698M | -90.7% |

旧上下文和新子对话的整 turn 时长差异还包含启动阶段：旧上下文的 111.4s 中有 34.2s 是
临时目录、沙箱探测和启动重试，而新子对话的准备阶段约 6.3s。因此比较读图效率时，应主要
看第 3–10 轮的稳态数值。

### 耗时定义

单轮 `reaction_ms` 来自游戏 `stats.json`，含义是目标所在帧可见到命中点击的时间。按 DSH
会话日志对同一时间窗口分类：

- **模型**：`step/start` 到 `assistant/message`，包含请求排队、首 token 和流式输出；
- **工具**：`assistant/message` 到 `step/end`，扣除审批等待，包含 PowerShell、GuiProbe、
  `read_image` 执行；
- **审批**：`approval/asked` 到 `approval/decided`；
- **间隙**：窗口内未被以上阶段覆盖的调度时间。

全新子对话第 3–10 轮每轮平均 2.685s，拆分是模型 2.273s + 工具 0.396s + 间隙 0.016s。
每轮实际有两次模型调用：

| 每轮模型调用 | 平均模型耗时 | 首 token 等待 | 流式输出 | 平均输出 token | cacheRead/次 | 工具执行 |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| 请求并读取下一张截图 | 0.921 s | 0.643 s | 0.278 s | 95 | 24.7k | 17 ms |
| 看图后 click + capture | 1.352 s | 0.687 s | 0.665 s | 280 | 25.2k | 398 ms |

### 结论

- 全新子对话中模型阶段占测试 turn 的约 87%（旧上下文约 81%），是绝对主开销；游戏窗口、
  渲染和点击处理是毫秒级，不是瓶颈。
- 新对话把每次模型请求的上下文从约 22 万 token 降到约 2.5 万 token，总 token 用量下降
  约 90%，稳态每轮反应下降约 19%；但每次模型调用仍有约 0.64–0.69s 的首 token 固定等待，
  流式生成仍占约 0.28–0.67s。
- 每轮两次模型往返是结构性成本；把 click 和 capture 拆成额外一步，会让稳态反应从
  2.685s 退到约 3.99s，影响大于上下文长度。
- 审批只在旧上下文的前两轮出现，属于一次性配置成本；提前设置审批策略可消除。
- 若继续优化耗时，优先把“点击并返回下一帧图片”合并到一次工具结果，减少模型调用次数；
  其次是压缩上下文和输出 token，工具侧可用常驻终端减少 PowerShell 启动开销。

测试使用的游戏说明和复现参数见[色块反应游戏](docs/color_block_game.md)。

## 接入自己的窗口

1. 把整个 `source/interface/guiprobe/` 目录复制到业务工程，保留 `.inl` 文件与相对路径。
2. 保留原有的初始化、渲染、尺寸和输入回调；只通过运行时提供的入口注册它们。
3. 在启动调试时、`initialize` 之前调用 `enable_probe`，并提供应用名。
4. 需要让 AI 理解业务状态或点击结果时，再注册 `register_probe_state` 和
   `register_click_result`；这些能力不是必需的。

```cpp
#include <guiprobe/runtime_visualizer.h>

runtime_visualizer visualizer;
visualizer.register_render([&](const runtime_visualizer::frame_target& target) {
    glBindFramebuffer(GL_FRAMEBUFFER, target.framebuffer);
    backend.resize(target.width, target.height);
    backend.render();
});
visualizer.register_mouse_button([&](int button, int action, double x, double y, int mods) {
    backend.pointer(button, action, x, y, mods);
});
visualizer.register_probe_state([&] {
    return camera_state_json(); // 返回 UTF-8 JSON 对象字符串
});
visualizer.enable_probe({.application = "MyViewer"});
visualizer.set_parent_window(parent_window); // 独立窗口或离屏模式不设置
visualizer.set_rect(0, 0, view_width, view_height);
if (!visualizer.initialize(runtime_visualizer::surface_mode::window, true))
    return 1;
// 离屏：visualizer.initialize(runtime_visualizer::surface_mode::offscreen, true);
```

业务工程需要提供 `glad::glad`、`TBB::tbb`、`spdlog::spdlog`、`opengl32`、`user32`、
`gdi32`；开启探针时还需要 `meojson::meojson`、`PNG::PNG`、`ZLIB::ZLIB`。不需要编译
或链接 GuiProbe 自身的库。全工程设置 `GUIPROBE_ENABLE=0` 可以在编译期完全移除探针及
JSON、PNG、通信实现，但基础运行时仍需要 TBB 和 spdlog。详细步骤和线程约定见
[窗口接入指南](docs/header_only_visualizer.md)。

## 单头文件打包

`source/interface/guiprobe/` 按职责拆分为多个头文件和实现文件；其中
`runtime_visualizer.h` 顶部只保留类声明，运行时实现位于 `runtime/visualizer.inl`，
探针实现位于 `runtime/probe.inl`。需要单文件分发时，可以用 `cmake/amalgamate.cmake`
把整个运行时入口递归合并成一个头文件。构建目标会生成
`build/<preset>/generated/guiprobe.h`：

```powershell
cmake --build --preset win-x64-debug --target guiprobe_single_header
```

也可以在仓库根目录直接调用：

```powershell
cmake "-Damalgamate_entry=source/interface/guiprobe/runtime_visualizer.h" `
      "-Damalgamate_output=build/guiprobe.h" `
      -P cmake/amalgamate.cmake
```

生成的文件包含 `runtime_visualizer` 的声明、实现，以及平台、传输、探针等运行时依赖，
不包含调试端的 `client.h` 与命令行。第三方依赖仍需业务工程提供；`GUIPROBE_ENABLE`
开关也保留在单头文件中。把它作为 `#include <guiprobe.h>` 使用，并把生成目录加入包含
路径即可。脚本只展开 `amalgamate_root`（默认入口所在目录）内的相对包含，系统与第三方
头文件保持原样；重复包含只合并一次。

## 文档

- [CMake 与 vcpkg 工程约定及经验总结](docs/cmake_notes.md)
- [设计理念](docs/design_philosophy.md)
- [AI 应用指南](docs/ai_usage.md)
- [架构与本机传输层设计](docs/architecture.md)
- [runtime_visualizer 接口设计](docs/runtime_visualizer.md)
- [窗口接入指南](docs/header_only_visualizer.md)
- [本机协议](docs/protocol.md)
- [命令行与产物](docs/cli.md)
- [WSL / Linux 下验证参考运行时](docs/wsl_linux_testing.md)
- [色块反应游戏](docs/color_block_game.md)

## 当前范围

目前只支持 Windows x64、OpenGL 4.3 Core 和一个名为 `main` 的最终表面；一次采样只覆盖
该表面，不包含外层宿主窗口。ImGui 自动识别、MCP、共享纹理、远程接入和其它平台的适配
尚未实现。真实业务实例默认不开放远程关闭能力，需要显式设置
`probe_options::allow_shutdown`。

当前实现按上述接口声明完成了窗口、嵌入和离屏模式的调用方式迁移；`surface_mode::texture`
共享纹理模式暂时只保留接口，初始化返回 `false`。输入回调和 `post_*` 在事件线程执行，
与设计文档的线程分工一致。

## 说明

本仓库的重新实现与文档由 DeepSeek 协助完成。
