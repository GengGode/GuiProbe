# AI 应用指南

这份文档面向使用 GuiProbe 调试应用的 AI 代理和自动化脚本，说明如何发现实例、执行
操作、阅读结果并把观察转化为可复核的调试结论。命令行参数和产物目录的完整说明见
[命令行与产物](cli.md)，协议字段和错误码见[本机协议](protocol.md)。

## 一、AI 在调试中的位置

在 GuiProbe 的结构里，AI 是应用外部的调试者：

```text
AI 代理 / 脚本
    │  执行 guiprobe.exe，读取 JSON 和 PNG
    ▼
实例登记 + 本机命名管道
    │
    ▼
业务进程：runtime_visualizer + 可选探针
    │
    ▼
业务自己的窗口、OpenGL 渲染、输入回调、业务状态
```

AI 不需要嵌入业务进程，业务进程也不需要知道调用它的是哪个 AI 产品。只要 AI 能执行
终端命令、解析 JSON、查看图片并阅读业务源码，就可以使用 GuiProbe。

前提是应用已经接入并开启了探针：

- 使用 `runtime_visualizer` 作为窗口/渲染载体；
- 在调试启动路径上调用 `enable_probe`；
- 需要理解业务状态时注册 `register_probe_state`；
- 需要报告点击命中时注册 `register_click_result`；
- 需要由 AI 发送点击时注册 `register_mouse_button`。

## 二、标准工作循环

一次可靠的调试操作按下面的顺序进行：

1. **发现**：运行 `guiprobe list --json`，根据 `application`、PID 或启动时间选择唯一
   的 `session_id`。同一个应用可能启动多个实例，不要默认取第一条。
2. **确认能力**：运行 `--session <id> hello --json`。检查 `ok`、`client_size`、
   `last_applied_command_id` 和 `actions`；如果 `actions` 中没有 `click`，后续不要尝试
   点击。
3. **取基线**：执行一次 `capture --json`，记录 `frame_id`、
   `last_applied_command_id`、`state`、`image.path`，再查看生成的 `frame.png`。
4. **执行操作**：用 `resize` 或 `click` 改变状态。成功响应会给出本次的 `command_id`。
5. **验证结果**：用 `capture --after-command <command_id>` 采集操作后的新帧，比较
   前后 `state` 和像素。`capture` 每次都会触发一次新的绘制，不需要额外休眠或空等。
6. **结束或继续**：如果任务结束且应用开放了 `shutdown`，可以发送 `shutdown`；否则
   保持实例运行，交给下一次观察。

PowerShell 形式的完整循环：

```powershell
$probe = '.\build\win-x64-debug\bin\Debug\guiprobe.exe'
$items = @((& $probe list --json | ConvertFrom-Json).instances | Where-Object application -eq MyViewer)
if ($items.Count -ne 1) { throw '请根据清单选择唯一的会话' }
$sid = $items[0].session_id

$hello = & $probe --session $sid hello --json | ConvertFrom-Json
if (!$hello.ok) { throw '实例未就绪' }
if ($hello.actions -notcontains 'click') { throw '实例未开放点击' }

$before = & $probe --session $sid capture --json | ConvertFrom-Json
if (!$before.ok) { throw '基线采集失败' }

$press = & $probe --session $sid click 120 80 --json | ConvertFrom-Json
if (!$press.ok) { throw '点击请求被拒绝' }

$after = & $probe --session $sid capture --after-command $press.command_id --json | ConvertFrom-Json
if (!$after.ok) { throw '结果采集失败' }

# 对比 $before.state / $after.state、$before.image.path / $after.image.path
# 并查看两张 frame.png 的像素变化。
```

## 三、理解返回结果

### 响应的关键字段

| 字段 | 含义 |
| --- | --- |
| `ok` | 请求是否成功；业务失败时配合 `error.code` 判断 |
| `actions` | 实例当前支持的操作白名单；`hello` 中返回 |
| `client_size` | 当前表面尺寸，单位为物理像素 |
| `frame_id` | 完成绘制的帧号，每次绘制递增 |
| `last_applied_command_id` | 当前帧实际包含到的命令进度 |
| `command_id` | `resize`/`click` 成功应用后得到的新命令编号 |
| `snapshot_id` | 本次采集的标识，当前为 `snap_<frame_id>` |
| `state` | 业务 `register_probe_state` 返回的 JSON 对象；未注册为 `{}` |
| `image.path` | 命令行写入的 PNG 相对路径，相对产物根目录 |
| `metadata.path` | 本次 `snapshot.json` 的相对路径 |

`frame_id` 与 `last_applied_command_id` 是两个进度，不要互换：一帧可能包含多个命令，
一次命令也可能跨越多次绘制；只有 `resize` 和成功的 `click` 才消耗命令编号。

### 图像读取方式

- PNG 以左上角为原点，RGBA8；写入 PNG 时 alpha 会被强制为 255；
- 颜色比较建议允许每通道 ±1 的量化误差，不要把 PNG 字节直接当作稳定输出；
- 需要检查某个控件时，使用 `state` 给出的业务矩形或控件路径，不要仅凭像素猜坐标；
- `click` 的坐标以完整视图左上角为原点，向右、向下为正，范围是
  `0 <= x < width`、`0 <= y < height`。嵌入父窗口时的裁剪区域不会缩小截图坐标系；
- `image.path` 指向的文件由命令行在响应成功后写出；只有看到响应和文件都存在，才能
  把这次采集当作本地成功。

### 命中报告的含义

`hit_reported` 为 `true` 时，`hit` 和 `target` 来自业务回调，可以据此判断命中了
`main/toggle` 之类的业务路径。`hit_reported` 为 `false` 时，说明应用没有提供命中结果：
此时 `hit:false`、`target:null` 只是兼容字段，**不能**当成“确实没有命中”。

## 四、按错误类型处理

| 错误码 | 常见原因 | 建议动作 |
| --- | --- | --- |
| `invalid_argument` | 参数缺失、类型不对或坐标越界 | 重新读取 `client_size` 后修正参数；尺寸变化后旧坐标不能再用 |
| `unknown_command` | `after_command` 引用了尚未应用的编号 | 这是事实而不是等待信号；重新 `hello`/`capture` 观察当前进度 |
| `timeout` | 采集条件在超时前没有满足 | 查看 `error.details.unmet` 和 `client_size`；不要假设已生效的命令被回滚 |
| `session_mismatch` | 会话已失效或参数错误 | 重新 `list`，按 PID/应用重新选择实例，不要复用旧会话 |
| `unsupported_action` | 应用没有开放 `click` 或 `shutdown` | 查看 `hello.actions`，不要绕过能力检查 |
| `unknown_surface` | 引用了不存在的表面 | 当前只支持 `main` |
| `resource_limit` | 尺寸、内存或编号空间超过限制 | 降低尺寸或简化场景；查看业务日志 |
| `render_failed` / `capture_failed` | 业务渲染回调、读回或编码失败 | 查看业务日志和 `state`；不要盲目重试同一请求 |
| `io_error` | 管道断开、实例正在关闭或找不到实例 | 重新 `list` 确认实例；变更操作失联时先查询进度，不自动重发 |

超时和断线不会撤销已经成功的点击或尺寸调整。重新观察永远比“再点一次试试”更可靠。

## 五、给 AI 准备业务信息

### 推荐的状态字段

`register_probe_state` 在渲染线程同步调用，应返回一个较短的 UTF-8 JSON 对象。建议
包含与当前画面直接相关的信息，例如：

```json
{
  "view": "main",
  "camera": {"position": [0, 0, 500], "target": [0, 0, 0]},
  "selected": "toggle",
  "toggle": true,
  "toggle_rect": [480, 32, 128, 64],
  "render_mode": "volume",
  "parameters": {"opacity": 0.68, "enhance": 4}
}
```

字段名和结构由业务决定，没有运行时强制的 schema；重要的是稳定、可序列化，并与当前
帧保持一致。不要在这个回调里做耗时计算、网络访问或阻塞操作，因为它会拖慢每一帧
绘制。也不要把密钥、本机路径或与调试无关的敏感数据放进去；采集结果会写成
`snapshot.json`，并随截图一起被保存和阅读。

### 命中路径

`register_click_result` 返回实际命中的业务路径，未命中时返回空字符串。路径建议能对应
源码或状态结构，例如 `main/toggle`、`panel/render/opacity`。如果同一个 `state` 里有
控件矩形，AI 就可以先读状态、再算坐标、点击、核对 `target`，避免只靠猜像素位置。

### 当前可操作范围

当前 AI 能做的调试操作只有三种：调整完整视图尺寸、向视图投递一次左键点击、采集新帧；
如果实例开放了 `shutdown`，还可以请求它有序退出。
应用可以通过输入回调把点击转成自己的业务操作，例如切换开关、选择对象或调整滑块。
当前版本**没有**通用的“按名字调用业务操作”或“按控件路径设置值”的命令；如果业务参数
无法通过鼠标交互改变，需要业务自己在输入回调中提供入口，等运行时扩展出相应能力后再
接入。

## 六、典型调试任务

### 任务一：画面黑屏或空白

1. `hello` 确认实例存活、尺寸正常、目标表面是 `main`。
2. `capture` 取新帧，确认 `frame_id` 确实增长；如果增长失败，问题更可能在渲染回调
   或帧就绪链路，而不是“画面不好看”。
3. 读取 `state`：数据是否加载、相机朝向什么、渲染模式是否启用、参数是否合法。
4. 查看 `frame.png`，对照源码中的绘制路径和业务日志。
5. 如果状态正常但像素仍不对，再检查 FBO 尺寸、裁剪、颜色清零和渲染顺序。不要在没有
   新帧的情况下反复分析旧截图。

### 任务二：点击没有预期效果

1. 检查 `hello.actions` 是否包含 `click`；不包含说明业务没有注册鼠标回调。
2. 读取当前 `client_size` 和 `state` 中的控件矩形，重新计算坐标。
3. 发送 `click`，记录 `command_id`；查看 `hit_reported`、`hit`、`target`。如果
   `hit_reported` 为 `false`，需要业务补充 `register_click_result`，否则无法判断是否
   命中。
4. 用 `capture --after-command <id>` 取新帧，对比 `state` 和像素。若命令成功但画面
   没有变化，检查业务回调是否真的修改了状态并触发了重绘。

### 任务三：布局或尺寸相关的问题

1. 发送 `resize`，确认响应中的 `client_size` 与请求一致。
2. 用 `capture --until-size <w> <h> --until-layout-ready` 等待并验证条件。
3. 如果超时，读取 `details.unmet` 和 `details.client_size`，确认业务是否在
   `register_resize` 中完成了布局；超时不会撤销已经生效的尺寸。
4. 检查裁剪和完整视图的坐标差异。裁剪只影响嵌入窗口的实际显示区域，不影响截图。

### 任务四：向用户呈现可复查的证据

调试结论最好同时包含：

- 会话 ID、应用名和 PID；
- 操作前后的 `command_id`、`frame_id` 和 `last_applied_command_id`；
- 操作前后的 `state` 关键字段；
- 两张截图路径（`image.path`）以及具体检查的像素坐标和期望颜色；
- 失败时的 `error.code`、`error.details` 和业务日志位置。

这样即使画面被后来覆盖，结论仍然可以从产物和 `snapshot.json` 中复核。

## 七、自动化脚本模板

下面的 Python 片段展示一个最小的“选实例—采集—点击—验证—关闭”流程。它假定调用者
已经设置了正确的 `GUIPROBE_ARTIFACT_ROOT`，并按需设置 `GUIPROBE_REGISTRY_DIR`。

```python
import json
import subprocess
import sys

PROBE = r".\build\win-x64-debug\bin\Debug\guiprobe.exe"

def run(*args):
    result = subprocess.run(
        [PROBE, *args, "--json"],
        capture_output=True, text=True, encoding="utf-8",
    )
    if result.stdout.strip():
        return json.loads(result.stdout.strip().splitlines()[-1]), result.returncode
    raise RuntimeError(result.stderr or "no output")

instances = run("list")[0]["instances"]
app = [item for item in instances if item["application"] == "MyViewer"]
if len(app) != 1:
    sys.exit("请按应用名和 PID 选择唯一实例")
session = app[0]["session_id"]

hello, _ = run("--session", session, "hello")
if "click" not in hello["actions"]:
    sys.exit("实例未开放点击")

before, _ = run("--session", session, "capture")
press, code = run("--session", session, "click", "120", "80")
if code != 0 or not press["ok"]:
    sys.exit(press.get("error"))
after, _ = run(
    "--session", session, "capture",
    "--after-command", str(press["command_id"]),
)
print("before:", before["state"], before["image"]["path"])
print("after :", after["state"], after["image"]["path"])
```

脚本中不要使用固定 `sleep` 代替采集和命令确认；用 `command_id` 与
`last_applied_command_id` 判断进度。变更操作发送后如果连接中断，先重新 `list` 并
查询当前状态，而不是自动重发。

## 八、常见问题速查

| 现象 | 首先检查 |
| --- | --- |
| `list` 没有实例 | 应用是否调用 `enable_probe`、是否启动成功、登记目录环境变量是否一致 |
| 找不到会话或 `io_error` | 实例是否已退出、会话是否过期、管道名是否对应同一个登记目录 |
| 点击返回 `invalid_argument` | 当前 `client_size` 是否已变化，坐标是否越界 |
| 点击成功但无业务变化 | 输入回调是否真正处理了事件；点击结果是否报告；是否触发了重绘 |
| 采集超时 | `details.unmet`、`details.client_size`；业务是否响应了 `resize` |
| 画面与状态不一致 | 是否在同一次 `capture` 中读取；是否把旧帧号当作新帧；是否发生在裁剪坐标上 |
| 没有可用 OpenGL | 集成测试会跳过，需在支持 OpenGL 4.3 Core 的机器上复验 |

## 九、安全边界与当前限制

- 通信只在本机命名管道上进行，拒绝远程客户端；不监听网络端口。
- 只有应用显式开放的能力可见：状态由业务决定是否暴露，点击由业务决定如何解释，
  `shutdown` 默认关闭。
- AI 操作的是应用注册的输入回调，不是系统鼠标；不会抢占用户桌面光标。
- 当前只支持 Windows x64、单个 `main` 表面；不包含外层宿主窗口的截图，也不支持
  ImGui 控件树自动识别、通用业务 action、MCP 内置服务或多表面组合。
- 同一实例的命令处理是串行的；同一条连接上一次只应有一个在途请求，收到响应后再
  发送下一条，也不要依赖并发请求的执行顺序。

接口或平台扩展后，这份指南会随协议一起更新；在扩展之前，只有这里写明的命令和
回调才是稳定可用的。
