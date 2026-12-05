# 本地通信与 C ABI v1

## 通信角色

本地接收方创建字节模式命名管道，DLL 是管道客户端。管道名称格式为 `\\.\pipe\HoshimiEXT-<session>`；后缀只允许 ASCII 字母、数字和连字符，总长度小于 200 个字符。C++ 独立宿主使用随机 128 位会话名，并通过 Windows 核对连接方真实 PID 属于自身进程。未来 Go/Python 接收方由各自仓库实现，须同时核对预期 PID 和握手 PID。

双方读写均为单连接顺序协议，不自动重连。原生初始化最多等待 2 秒取得可连接实例，之后只尝试一次连接。I/O 由 DLL 工作线程执行。游戏回调只复制事件。C++ 帧和常量定义见 `include/hoshimi_ext_wire.h`，外部接入方据本文实现语言绑定。

## 帧格式

所有整数为小端，帧头固定 16 字节；载荷最多 8192 字节。C ABI 版本和通信版本独立，当前均为 1。

| 偏移 | 类型 | 字段 | 约定 |
| --- | --- | --- | --- |
| 0 | uint32 | payload_size | 不含帧头 |
| 4 | uint16 | wire_version | 当前为 1 |
| 6 | uint16 | kind | 下表定义 |
| 8 | uint64 | request_id | 控制请求为非零递增编号；握手和事件为 0 |

| kind | 方向 | 含义 | 载荷 |
| --- | --- | --- | --- |
| 1 | DLL → 控制端 | hello | UTF-8 JSON 对象 |
| 2 | 控制端 → DLL | start | 空 |
| 3 | 控制端 → DLL | stop | 空 |
| 4 | 控制端 → DLL | status | 空 |
| 5 | DLL → 控制端 | reply | UTF-8 JSON 状态对象，回显 request_id |
| 6 | DLL → 控制端 | event | UTF-8 JSON 事件对象 |
| 7 | DLL → 控制端 | error | UTF-8 JSON 错误对象，回显 request_id |

未知命令返回 `{"code":"unsupported_command"}`，连接保持。版本不匹配、控制请求携带载荷或 request_id=0 返回 `invalid_frame` 后关闭采集工作线程。接收方须拒绝不兼容版本、超过上限的载荷、非法编码、错误 PID 和异常的回复关联。

当前每次只发送一个等待确认的控制请求。等待回复时必须继续接收事件，不能把下一帧固定当成回复。C++ 开发宿主每次 I/O 最多等待 5 秒，只进行一次有限的采集演示；正式接收方的空闲和退出策略由其接入实现定义。

## 数据

hello 包含 `abi_version`、`pid`、`qpc_frequency`、`capabilities` 和 `game_adapter`。当前能力为 `diagnostic.text`、`collection.control`；`game_adapter=null` 表示未接入游戏专用适配。未来模块只能在成功识别并启用后宣告能力。

reply 包含 `capturing`、`queued`、`last_sequence`、`dropped_total`、`queue_capacity` 和 `text_limit_bytes`。

event 包含 `type="diagnostic"`、`sequence`、`utc_filetime`、`qpc`、`thread_id`、`text` 和 `dropped_total`。序号从 1 开始，按队列接受顺序递增；锁忙和队列满导致的丢弃不分配序号，用丢弃总数反映。UTC FILETIME 是自 1601-01-01 UTC 起的 100 纳秒计数，QPC 需结合本次 hello 的频率解释。时间在事件接受时采集，不等于服务端收包时间。

队列固定 256 条，文本限制 768 字节，超长或非法 UTF-8 返回错误，不静默截断。输入错误和停用状态不计入丢弃；锁忙和队列满计入丢弃。事件只包含调用者提供的必要文本，游戏适配阶段须按事件类型筛选字段，不能默认记录协议完整载荷或凭据。

开发宿主 JSONL 每行增加 `session_id`、`observed_filetime`、`direction` 和 `data`。observed_filetime 使用与 utc_filetime 相同的时基；direction 为 session、controller 或 native；原始帧在 data 中保存 kind、request_id 和 payload。宿主额外记录本次 DLL SHA-256，并在成功结束时刷新文件。游戏接入阶段需要增加客户端模块哈希、资源版本和服务端关联信息。

## 导出函数

声明见 `include/hoshimi_ext.h`。Windows x64，C ABI，返回 uint32 Win32 错误码；0 表示成功，不读取可能过时的 GetLastError。传入指针必须在调用期间可读。

| 函数 | 用途 |
| --- | --- |
| HoshimiExtGetAbiVersion() | 查询 ABI，调用其他导出前须匹配 |
| HoshimiExtInitialize(pipe_name) | 连接已启动的控制端、固定 DLL 并创建工作线程 |
| HoshimiExtCaptureText(text, length) | 接受显式长度的 UTF-8 文本，允许内含 NUL；成功只表示入队 |
| HoshimiExtShutdown() | 禁用采集，通知线程停止，最多等待 3 秒后返回 |

CaptureText 停用时返回 ERROR_NOT_READY，锁忙返回 ERROR_RETRY，队列满返回 ERROR_BUFFER_OVERFLOW，文本非法返回 ERROR_NO_UNICODE_TRANSLATION 或 ERROR_INVALID_PARAMETER。不要在游戏回调中重试这些错误。生命周期函数由加载端串行调用，CaptureText 可由多个普通线程调用。

首次成功初始化后不重新初始化，Shutdown 超时保留线程资源，加载端可再次调用 Shutdown。停止采集通过协议 stop 完成，与 Shutdown 或卸载不同。DLL 固定到进程退出，禁止手工卸载。正常 stop 排空队列后确认；进程退出、Shutdown、写入超时或断开可能留下未送达事件，不能把普通队列当成崩溃日志保证。

## 运行时功能预留

未来添加游戏操作时，定义独立命令编号、参数与结果，并增加明确的能力名称。IPC 线程完成边界校验后投递到目标构建已验证的游戏线程入口；任务要有编号、期限和场景有效性检查。当前不实现空的主线程队列、任意地址写入、通用脚本执行或插件加载命令。

客户端构建适配以关键模块 SHA-256、模块 RVA、预期指令及调用约定为依据。不匹配时禁用具体能力并报告原因，不能猜测函数签名。异常观测与普通文本采集分开设计，保留原处理链，不把 VEH 的一次异常当成进程崩溃。
