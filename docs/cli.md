# 命令行与产物

`guiprobe.exe` 是独立的调试端。它不链接到业务进程，也不启动网络服务；实例发现和连接
都限定在本机会话目录与命名管道中。

## 一、命令

```text
guiprobe list [--json]
guiprobe --session <id> hello [--json]
guiprobe --session <id> resize <width> <height> [--json]
guiprobe --session <id> click <x> <y> [--json]
guiprobe --session <id> capture [--after-command <id>]
                           [--until-size <width> <height>]
                           [--until-layout-ready] [--timeout <ms>] [--json]
guiprobe --session <id> shutdown [--json]
guiprobe --version
```

`--json` 让输出为单行 JSON 对象，适合被脚本或 AI 直接解析。没有该选项时，`list` 输出
制表符分隔的列表，`resize` 打印新尺寸，`capture` 打印图片和快照路径；失败信息写到标准
错误。

`list --json` 的示例：

```json
{"instances":[{"application":"GuiProbeDemo","pid":1234,"session_id":"s_...","started_at":"..."}],"ok":true}
```

同一个应用可能运行多个实例，必须根据 `application`、`pid` 选出唯一的 `session_id`，
不要总是取第一条。

## 二、退出码

- `0`：操作成功。
- `1`：服务端返回业务错误、请求超时、实例不可达或产物写入失败；使用 `--json` 时仍会
  输出描述错误的对象。
- `2`：命令行参数或用法错误。

## 三、采集与产物

`capture` 收齐响应与 PNG 后，默认写入：

```text
artifacts/<session_id>/<snapshot_id>/frame.png
artifacts/<session_id>/<snapshot_id>/snapshot.json
```

`snapshot.json` 是采集响应加上相对产物根目录的 `image.path` 和 `metadata.path`。
命令行拒绝覆盖已经存在的目录。产物根目录可通过 `GUIPROBE_ARTIFACT_ROOT` 指定。

示例：

```powershell
$probe = '.\build\win-x64-debug\bin\Debug\guiprobe.exe'
$items = @((& $probe list --json | ConvertFrom-Json).instances | Where-Object application -eq MyViewer)
if ($items.Count -ne 1) { throw '请选择唯一的会话' }
$sid = $items[0].session_id
& $probe --session $sid capture --json
```

比较一次操作前后的状态时，在两次操作之间各执行一次 `capture`，并比较两次的
`image.path`、`state`、`frame_id` 与 `last_applied_command_id`。`click` 未命中的响应
可能是 `ok:true` 且 `hit:false`；这属于已成功执行的输入操作，不应重试。

等待某个采集条件时，使用 `--after-command`、`--until-size`、`--until-layout-ready` 和
`--timeout`。超时后不会撤销已经成功的点击或尺寸调整，下一次采集仍会看到最新进度。

## 四、实例目录

默认会话目录为 `%LOCALAPPDATA%\GuiProbe\sessions`。环境变量
`GUIPROBE_REGISTRY_DIR` 可以覆盖它；服务端和命令行必须使用同一个值。受限环境、CI
以及本仓库的测试都使用这个变量把登记文件放到工程构建目录。

## 五、低完整性工作区

有些沙箱或测试环境会把工作区目录标记为 Low 完整性：

```text
icacls <workspace>  ->  Mandatory Label\Low Mandatory Level:(OI)(CI)(NW)
```

该目录中新建或构建出的 exe 会继承这个标签，启动后进程 token 的完整性级别也是 Low
（`S-1-16-4096`）。GuiProbe 服务端创建的命名管道默认是 Medium 完整性，Low 完整性的
客户端在打开管道写入时会被 Windows 完整性检查拒绝，命令行的表现是：

```json
{"error":{"code":"io_error","message":"CreateFileW: Access is denied."},"ok":false}
```

这不是管道 DACL、管理员权限或客户端实现的问题：同一 exe 复制到未标记为 Low 的
目录（例如 `%TEMP%`）后，进程完整性变为 Medium（`S-1-16-8192`），连接即可成功。
`guiprobe.exe` 是无状态命令行工具，不依赖自身所在目录，因此把调试端复制到 `%TEMP%`
再运行即可：

```powershell
$probe = Join-Path $env:TEMP 'guiprobe.exe'
Copy-Item .\build\win-x64-debug\bin\Debug\guiprobe.exe $probe -Force
& $probe list --json
& $probe --session <sid> hello --json
& $probe --session <sid> capture --json
```

产物仍写到当前目录的 `artifacts/`，也可以用 `GUIPROBE_ARTIFACT_ROOT` 指定产物根目录。

### 处理路线记录

该问题评估并验证过两条路线：

1. **放宽服务端管道完整性**：创建命名管道时显式设置安全描述符，把管道强制标签设为
   Low（`S:(ML;;NW;;;LW)`），使同用户的 Low 完整性客户端也能连接。该方案已实测可用，
   但会放宽同用户低完整性进程访问调试接口的安全边界，并且需要业务端同步更新复制的
   运行时并额外链接 `advapi32`。取舍后不采用，仓库中不保留相关改动。
2. **当前采用**：保持命名管道默认安全设置，调试端复制到 `%TEMP%` 等 Medium 完整性
   目录运行。

管理员权限、更换 libuv 等第三方库都不能解决该问题：前者的进程仍受 Low 完整性标签
约束，后者最终仍通过同一套 Windows 完整性检查。
