# 色块反应游戏

`examples/color_block_game.cpp` 是一个直接用
`tests/reference_runtime/runtime_visualizer.h` 参考运行时实现的读图/操作效率测试游戏。

- 启动后画面中出现一个随机位置、随机颜色的纯色方块；
- 只有左键释放位置落在方块内才算命中，命中后立即在下一个随机位置出现新方块；
- 点击空白处记为 miss，方块不会移动；
- 完成 `--rounds` 个方块后游戏结束（0 表示无限）；
- 可通过 `Esc`、关闭窗口或 GuiProbe 的 `shutdown` 结束并写出统计结果。

目标矩形的坐标、颜色和本轮种子**不会出现在探针状态中**。做 AI 读图基准时，玩家只能通过
`capture` 拿到的 `frame.png` 判断位置，不能直接从 `state` 抄坐标。`events.jsonl` 为了可复现
记录了每轮目标，测试时不要把它提供给被测 AI，或等到测试结束后再读；如果被测 AI 有本机文件
访问能力，请把 `--log-dir` 放到它无法读取的位置，避免从日志或种子推导答案。

## 构建

```powershell
cmake --build --preset win-x64-debug --target guiprobe_color_game
```

生成文件：`build/win-x64-debug/bin/Debug/guiprobe_color_game.exe`。

## 运行

```powershell
.\build\win-x64-debug\bin\Debug\guiprobe_color_game.exe `
    --seed 12345 --rounds 10 --width 960 --height 640
```

| 参数 | 说明 |
| --- | --- |
| `--seed <n>` | 固定种子，支持十进制或 `0x` 十六进制；不指定时随机生成并写入日志 |
| `--rounds <n>` | 需要完成的色块数量，`0` 表示无限；默认 `10` |
| `--width <n>` / `--height <n>` | 渲染区域大小（物理像素），默认 `960` × `640` |
| `--block-size <n>` | 色块边长，默认 `72` |
| `--margin <n>` | 色块与画面边缘的最小距离，默认 `32` |
| `--log-dir <path>` | 日志目录；默认 `artifacts/color_block_game/<UTC时间>_pid<PID>_seed<种子>` |
| `--application <s>` | GuiProbe 应用名，默认 `ColorBlockGame` |
| `--no-probe` | 不启用 GuiProbe 探针 |
| `--dump` | 只输出该种子对应的完整目标序列并退出，不创建窗口 |
| `--help` | 显示帮助 |

## 与 GuiProbe 配合

游戏默认在初始化前开启探针，应用名为 `ColorBlockGame`，并开放 `shutdown`。可用操作：
`hello`、`resize`、`click`、`capture`、`shutdown`。多个实例同时运行时，请按 `list --json`
中的 `pid` 选择，不要默认取第一条。

自动化脚本建议设置 `GUIPROBE_REGISTRY_DIR` 和 `GUIPROBE_ARTIFACT_ROOT`，避免污染默认的实例
登记目录和产物目录。

标准循环仍然是：

1. `guiprobe list --json` 找到本局游戏的 `session_id`；
2. `capture --json` 取得 `frame.png`，从图片里找出唯一的非背景色块；
3. `click <x> <y> --json` 点击色块中心，检查返回的 `hit` 与 `target`（形如 `main/target/3`）；
4. 用 `capture --after-command <command_id> --json` 获取下一帧和新状态；
5. 所有轮次完成后可 `capture` 确认 `state.finished == true`，再执行 `shutdown`。

`register_probe_state` 返回的字段：

| 字段 | 含义 |
| --- | --- |
| `game` | 固定为 `color_block` |
| `round` | 当前（或最后一个）轮次，1 起始 |
| `rounds_requested` | 目标轮数，`0` 表示无限 |
| `rounds_spawned` | 已经生成的目标数（含当前未命中目标） |
| `rounds_completed` | 已命中完成的轮数 |
| `hits` / `misses` / `clicks` | 命中数、空白点击数和总点击数 |
| `started` / `active` / `finished` | 是否已开始、当前是否有可点击目标、是否已完成 |
| `last_hit_round` / `last_hit_reaction_ms` / `last_hit_misses` | 上一轮结果；尚无命中时为 `null` |

状态中不包含目标矩形、颜色和种子。`register_click_result` 仅在实际命中时返回
`main/target/<round>`，未命中或游戏结束后返回空字符串。

## 日志与统计

每次运行在日志目录下生成：

- `events.jsonl`：逐行 JSON 事件；
- `stats.json`：完成时和退出时都会写的汇总统计（含每轮明细）；
- `summary.txt`：同一统计的文本版；
- 控制台退出时打印文本汇总。

事件序列保证可重放：

| `event` | 说明 |
| --- | --- |
| `session_start` | 种子、窗口尺寸、色块大小、边距、应用名、调色板等配置 |
| `target_spawned` | 新目标生成：`round`、`rect`、`rgb`、`viewport_width/height` |
| `target_visible` | 包含该目标的帧真正呈现后的时间戳（`spawn_to_visible_ms`） |
| `click` | 每次左键释放：`x`、`y`、`hit`、`since_spawn_ms`、`since_visible_ms`、本轮点击/失误次数 |
| `target_hit` | 命中完成一轮：目标几何、`reaction_ms`、`cycle_ms`、`first_click_ms`、本轮 `clicks/misses` |
| `game_finished` | 达到指定轮数，附最终序列哈希 |
| `view_resized` | 窗口尺寸变化（会改变之后目标生成所用的画布大小） |
| `session_end` | 进程退出时的最终状态 |
| `initialize_failed` | 初始化失败 |

### 指标定义

- `reaction_ms`：目标所在帧可见（`target_visible` 时间戳）到命中点击的时间，是主要的读图/操作指标；
  极少数目标在首次呈现回调前就被合成点击时，退化为从 `target_spawned` 起算，并在明细里用
  `timing_basis` 标注 `spawn`。
- `cycle_ms`：目标生成到命中点击的时间，包含等待下一帧渲染的时间。
- `first_click_ms`：目标可见到本轮第一次点击的时间，包含第一次就点错的情况。
- `accuracy`：`hits / clicks`；`clicks_per_hit`：`clicks / hits`。
- `p95` 用最近秩（nearest-rank）计算；`stdev` 为总体标准差。
- `stats.json` 的 `rounds_detail` 给出每一轮的矩形、颜色和上述时间。

## 复现

相同 `--seed`、`--width`、`--height`、`--block-size`、`--margin` 下，目标序列完全相同。序列用
FNV-1a 64 位哈希记录在日志、统计和 `--dump` 输出中：

```powershell
.\build\win-x64-debug\bin\Debug\guiprobe_color_game.exe --dump --seed 12345 --rounds 5
```

窗口尺寸变化会让之后的目标按新的画布生成，因此做严格复现时不要 resize。游戏开始后
左上角为坐标原点，输入坐标与截图像素坐标一致。探针的 `click` 不会移动系统鼠标，也不抢占焦点。
