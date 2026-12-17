# 命令行与产物

`guiprobe.exe` 是独立的调试端。它不链接到业务进程，也不启动网络服务；实例发现和连接
都限定在本机会话目录与命名管道中。

## 命令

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

## 退出码

- `0`：操作成功。
- `1`：服务端返回业务错误、请求超时、实例不可达或产物写入失败；使用 `--json` 时仍会
  输出描述错误的对象。
- `2`：命令行参数或用法错误。

## 采集与产物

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

## 实例目录

默认会话目录为 `%LOCALAPPDATA%\GuiProbe\sessions`。环境变量
`GUIPROBE_REGISTRY_DIR` 可以覆盖它；服务端和命令行必须使用同一个值。受限环境、CI
以及本仓库的测试都使用这个变量把登记文件放到工程构建目录。

