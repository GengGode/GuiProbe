# 本机协议

调试端与业务实例之间通过本机命名管道通信。一个实例对应一个会话 ID，管道名称为
`\\.\pipe\guiprobe-<session_id>`。同一实例可以接受多个连接，但命令在实例内串行执行。

## 一、帧格式

每条消息由 24 字节固定头和紧随其后的载荷组成，整数均为小端序：

| 偏移 | 长度 | 字段 | 说明 |
| --- | --- | --- | --- |
| 0 | 4 | 魔数 | ASCII `GPRB` |
| 4 | 2 | 版本 | 当前为 1 |
| 6 | 2 | 类型 | 1 请求、2 响应、4 二进制载荷 |
| 8 | 8 | 帧编号 | 非零；响应和二进制载荷回显请求的编号 |
| 16 | 8 | 载荷长度 | 非零；JSON 帧最多 65536 字节，二进制帧最多 128 MiB |

请求和响应载荷是 UTF-8 JSON 对象。成功的 `capture` 响应之后，服务端发送类型为 4、
长度与 `image.size` 一致、帧编号相同的 PNG 二进制帧。错误响应不发送二进制帧。
连接按请求-响应串行使用：服务端读一条请求，完成并发送响应后再处理下一条。

## 二、JSON 请求与响应

请求公共字段：

| 字段 | 类型 | 说明 |
| --- | --- | --- |
| `v` | 整数 | 固定为 1 |
| `request_id` | 字符串 | 非空，最多 64 字节，由客户端生成并在响应中原样返回 |
| `action` | 字符串 | `hello`、`resize`、`click`、`capture`、`shutdown` |
| `session_id` | 字符串 | 除 `hello` 外必填，必须与实例会话一致 |

响应公共字段包括 `v`、`request_id`、`session_id` 和布尔值 `ok`。无法取得
`request_id` 时该字段为 `null`。失败时：

```json
{"v":1,"request_id":"r1","session_id":"s_x","ok":false,"error":{"code":"invalid_argument","message":"..."}}
```

`error.message` 是供人阅读的文本，程序应依据 `error.code` 判断。`error.details` 只在部分
错误中出现，例如超时时带有 `frame_id`、`last_applied_command_id`、`client_size` 和
`unmet`。每个操作都拒绝不认识的字段。

## 三、操作

### hello

```json
{"v":1,"request_id":"r1","action":"hello"}
```

响应包含 `application`、`pid`、`transport`、`surface`、`client_size`、`scale`、
`last_applied_command_id`、`actions` 和 `capabilities`。`actions` 总是包含 `hello`、
`resize`、`capture`；注册了鼠标按钮回调时包含 `click`；`allow_shutdown` 为真时包含
`shutdown`。`capabilities` 包含 `window` 或 `offscreen`、`png` 和 `binary_png`。

### resize

```json
{"v":1,"request_id":"r2","session_id":"s_x","action":"resize","width":640,"height":360}
```

`width`、`height` 必须是整数，范围为 1 到 8192，总像素数不超过 33,554,432。
成功响应包含 `command_id` 和新的 `client_size`。成功时尺寸已经生效，但不保证已经绘制
新帧；需要新画面时再执行 `capture`。

### click

```json
{"v":1,"request_id":"r3","session_id":"s_x","action":"click","x":480,"y":64}
```

`x`、`y` 必须是整数，且位于当前表面范围内。服务端依次调用光标移动回调、鼠标左键按下
回调、左键释放回调，然后在渲染线程上与输入回调同步投递的渲染任务全部完成后读取点击
结果。响应包含：

- `command_id`：成功一次变更的编号；
- `hit_reported`：应用是否注册了点击结果回调；
- `hit`、`target`：仅在 `hit_reported` 为真时有业务含义。

如果应用没有注册鼠标按钮回调，返回 `unsupported_action`。

### capture

```json
{
  "v": 1,
  "request_id": "r4",
  "session_id": "s_x",
  "action": "capture",
  "after_command": 3,
  "until": {"client_size": [640, 360], "layout_ready": true},
  "timeout_ms": 5000
}
```

可选字段：

- `surface`：只接受 `"main"`；未知表面返回 `unknown_surface`。
- `after_command`：必须是不大于当前进度的非负整数；引用未来编号返回
  `unknown_command`，不会等待未来命令。
- `until`：可包含 `client_size`（两个正整数）和 `layout_ready`（布尔值）。当前实现中
  表面布局在尺寸生效后即视为就绪；要求 `layout_ready:false` 不会成功。
- `timeout_ms`：默认 5000，范围 1 到 30000 毫秒。

每次成功采集都会先触发一次新的绘制，再读取同一帧的状态和 FBO 像素。响应示例：

```json
{
  "v": 1,
  "request_id": "r4",
  "session_id": "s_x",
  "ok": true,
  "surface": "main",
  "frame_id": 7,
  "last_applied_command_id": 3,
  "snapshot_id": "snap_7",
  "client_size": [640, 360],
  "layout_ready": true,
  "state": {"toggle": true},
  "image": {"transfer": "binary", "format": "png", "width": 640, "height": 360, "size": 382640}
}
```

随后是长度为 `size` 的 PNG 二进制帧。图片以左上为原点、RGBA8 编码，写入时强制 alpha
为 255。`state` 来自应用注册的状态回调，必须是 JSON 对象；未注册时应为 `{}`。
`snapshot_id` 为 `snap_<frame_id>`，同一次实例内每次采集都对应新的帧号。

初始化和绘制回调每完成一次绘制，`frame_id` 递增；`resize` 和成功的 `click` 才递增
`last_applied_command_id`。查询、采集和 `shutdown` 不占用命令编号。超时不会回滚已生效
的命令；超时响应的 `details.unmet` 列出未满足的条件（获取图像阶段超时时会是
`capture`）。

### shutdown

```json
{"v":1,"request_id":"r5","session_id":"s_x","action":"shutdown"}
```

应用没有声明 `shutdown` 能力时返回 `unsupported_action`。成功后服务端发送响应并请求
运行时停止；已经开始的清理会完成。断开连接本身不会停止实例。

## 四、错误码

| 错误码 | 含义 |
| --- | --- |
| `invalid_json` | 请求不是 JSON 对象 |
| `invalid_argument` | 字段缺失、类型错误、未知字段或取值越界 |
| `unsupported_version` | `v` 不是 1 |
| `unknown_action` | 不支持的操作 |
| `session_mismatch` | 会话缺失或与本实例不一致 |
| `unknown_surface` | 表面不存在 |
| `unknown_command` | 引用了尚未应用的命令编号 |
| `timeout` | 等待采集条件或内部任务超时 |
| `resource_limit` | 尺寸、内存或编号空间超限 |
| `render_failed` | 绘制、输入或窗口回调失败 |
| `capture_failed` | 读回、状态采集或 PNG 编码失败 |
| `unsupported_action` | 应用没有开放对应能力 |
| `io_error` | 传输错误或实例正在关闭 |
| `internal_error` | 未分类的服务端错误 |

## 五、连接与实例生命周期

- 实例启动探针时先写会话文件，再创建监听管道；客户端刚发现实例时可能需要短暂重试。
- 每条连接可以重复发送请求。连接断开只结束该连接，正在处理的请求仍可能已经生效；
  客户端失联后应先查询进度，不应自动重发变更操作。
- 会话文件包含 `session_id`、`application`、`pid`、`process_start` 和 `started_at`。
  服务端退出时删除会话文件；`list` 也会清理进程已不存在的残留登记。
