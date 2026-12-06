# 本地通信与 C ABI v1

## 通信角色

本地接收方创建字节模式命名管道，DLL 是管道客户端。管道名称格式为 `\\.\pipe\HoshimiEXT-<session>`；后缀只允许 ASCII 字母、数字和连字符，总长度小于 200 个字符。C++ 开发宿主和 Go/Python 接收方使用随机 128 位会话名、当前 token 用户及 SYSTEM 的 ACL，拒绝远程连接，同时核对 Windows 返回的真实连接方 PID 与 hello PID。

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

hello 包含 `abi_version`、`pid`、`qpc_frequency`、`capabilities` 和 `game_adapter`。通用初始化能力为 `diagnostic.text`、`collection.control`，`game_adapter=null`。通过 Attach 成功安装匹配的 Lua Hook 后，增加 `lua.error`，adapter 为：

```json
{"name":"aethergazer.tolua.lua_pcall","module_sha256":"73e66dae0933855d9fa17649b464c20243406dff9dc914b784ab8fee8c7d587b","module_base":123456789,"lua_pcall_rva":181376}
```

`module_base` 使用当次实际加载基址，上例为占位值。只有安装成功才能宣告能力；不匹配时 Attach 返回错误。详细构建证据见 [Lua Hook 证据](lua-hook-evidence.md)。

reply 包含 `capturing`、`queued`、`last_sequence`、`dropped_total`、`queue_capacity=256`、`text_limit_bytes=768`、`lua_error_limit_bytes=1024` 和新增的 `native_log_limit_bytes=1024`。

event 公共字段为 `type`、`sequence`、`utc_filetime`、`qpc`、`thread_id` 和 `dropped_total`。序号从 1 开始，按队列接受顺序递增；锁忙和队列满导致的丢弃不分配序号，用丢弃总数反映。UTC FILETIME 是自 1601-01-01 UTC 起的 100 纳秒计数，QPC 需结合本次 hello 的频率解释。时间在事件接受时采集，不等于服务端收包时间。

`type="diagnostic"` 另含 `text`，限制 768 字节有效 UTF-8；空文本、超长或非法编码返回错误，不静默截断。`type="lua_error"` 另含：

| 字段 | 含义 |
| --- | --- |
| lua_status | 原 `lua_pcall` 返回的非零状态 |
| error_type | 原 Lua 错误对象类型；4 为字符串，3 为 number，5 为 table |
| lua_state | 当次 `lua_State*` 的数值身份，只用于本次会话关联 |
| caller_address | 进入 `lua_pcall` 的原生返回地址，结合当次模块基址解释 |
| original_length / copied_length | 字符串原字节数 / 已复制字节数；非字符串均为 0 |
| truncated | 是否只保留前缀；字符串最多复制前 1024 字节 |
| text | 复制前缀是有效 UTF-8 时的字符串，否则为 null；允许内含 NUL |
| bytes_base64 | 字符串前缀不是有效 UTF-8 时的 Base64，否则为 null |

截断落在 UTF-8 字符中间时，也用 Base64 保存复制前缀。非字符串对象的 text 和 bytes_base64 均为 null，不调用 tostring、traceback 或修改 Lua 栈。Lua status 非零可能是已被游戏正常处理的错误，不作为原生崩溃判断；当前不覆盖 `lua_resume` 等其他入口。

Lua 错误、诊断文本与下文新增的原生输出共用有界队列。输入错误和停用状态不计入丢弃；锁忙和队列满计入丢弃，不在游戏线程中等待或重试。事件不主动读取完整协议载荷、账号或存档；日志文本保留原有内容。

## 原生调试输出与启动文件日志

Attach 成功安装 Windows 调试输出 Hook 后，hello 增加 `native.debug_output` 能力与 `native_log_adapter`，例如 `{"name":"windows.output_debug_string","ansi_code_page":936,"apis":["OutputDebugStringA","OutputDebugStringW"]}`。通用 Initialize 不安装这些 Hook，adapter=null。C ABI、帧版本及命令编号仍为 v1；新增字段和事件类型为能力扩展。

`type="native_log"` 保留 event 公共字段，另含：

| 字段 | 含义 |
| --- | --- |
| source | OutputDebugStringA 或 OutputDebugStringW |
| origin | target 为目标调用；collector_probe 为采集器自检，旧 DLL 缺省时视为 target |
| encoding / code_page | A 为 windows-ansi 及初始化时的 ACP；W 为 utf-16le、1200 |
| caller_address | 原生返回地址，结合当次模块基址解释 |
| copied_length | 复制的原始字节数，范围 1..1024；W 必须为偶数 |
| truncated | 输入超过前缀上限；仅检查上限后一个代码单元，不提供未扫描的原总长度 |
| text / bytes_base64 | 前缀有效时转换为 UTF-8 text；否则 text=null，原字节保存为 Base64；两者恰有一个非 null |

空调试输出不生成事件。W 转发到 A 的嵌套调用不额外生成第二条事件。编码转换和序列化只在工作线程执行，输入是 API 约定的可读 NUL 结尾字符串；该入口不提供致命异常安全保证。

Go/Python 的启动模式在创建进程前增加 `direction="log_sources"`，data 为 `unity_log`、`stdout_log`、`stderr_log` 三个绝对路径，对应同会话 `.unity.log`、`.stdout.log`、`.stderr.log`。传入 Unity `-logFile` 并设置标准句柄，从进程启动即保存，不受 DLL 是否接入成功影响。终止 session 和摘要增加 `log_sources` 与 `native_debug_events`；已有 PID 模式的 log_sources=null。native_debug_events 只计入已接受的有效 target 来源 native_log，包含在 received_events 中；Lua 错误分组语义不变。

新 DLL 在 Attach 的 hello 另声明 `native.debug_output.self_check`。首次成功发送 start 回复后，工作线程通过真实 `OutputDebugStringA/W` 各发送一条自检，标记 `origin=collector_probe`，与目标线程调用分开。自检使用相同队列、序号、编码和接收流程，不额外创建事件控制帧；通用 Initialize 不安装 Hook，也不生成自检。旧 DLL 仍可接入，缺少自检能力不视为协议错误。

终止 session 与摘要另含 `started_filetime`、`ended_filetime` 和 `coverage`。前两项为控制端会话开始、收尾时间，不代替游戏实际退出时间。coverage 字段如下：

| 字段 | 含义 |
| --- | --- |
| native_self_check.state | passed：A/W 自检各收到一次；incomplete：声明支持但未完整收到；not_supported：旧 DLL 未声明；not_started：未确认 start |
| native_self_check.events | A/W 两类自检的独立计数，包含在 received_events 中，不计入 native_debug_events |
| native_target_output | observed、no_output_observed、not_supported 或 not_started；只说明目标调试输出的观察结果 |
| event_tail | drained 为已确认 stop 排空；unconfirmed 为末尾未确认，不保证最终事件和丢弃计数 |
| raw_files | 每个原始文件的 path、state（present/empty/missing/unreadable）、可用时的 size_bytes、modified_filetime，以及 may_grow；目标状态未知时 may_grow=null |
| notes | 自检、末尾计数和文件快照的覆盖说明 |

正常开服的五类文件统一放在运行日志实际路径去掉 `.log` 后的同名目录，保留同秒启动后缀。Go `--no-log` 下仍按采集启动时间建立目录，独立诊断入口继续使用显式 `--out`。网页诊断包在三个服务端仓库实现，兼容新目录及旧 `logs/client`；JSONL 按 observed_filetime 筛选，摘要和原始文件按会话窗口纳入快照，保持预览与 ZIP 一致。

三份原始文件由游戏进程直接写入，控制端结束后仍可增长，摘要不声称已刷新或封口这些文件。其编码、内容和刷新时机取决于输出方；JSONL 及摘要仍由控制端刷新。完整来源及验收边界见 [Unity 与原生日志](unity-native-logs.md)。

接收方 JSONL 每行增加 `session_id`、`observed_filetime`、`direction` 和 `data`。observed_filetime 使用与 utc_filetime 相同的时基；direction 为 session、controller、native、启动模式的 launch 或控制端观测到的 target_exit；原始帧在 data 中保存 kind、request_id 和 payload。C++ 宿主记录 DLL SHA-256；Go/Python 还记录目标 PID、EXE 路径及哈希、进程创建 FILETIME，以及目标 tolua/GameAssembly/UnityPlayer 的路径、加载基址和文件哈希。接收方保留 64 位整数字段，结束时刷新 JSONL 到磁盘。目前未接入资源版本和服务端请求关联。

启动模式在创建进程后立即记录 launch，包含 pid、target_exe、process_creation_filetime 和 startup_timeout_seconds；接入成功的 session 增加 `launch=true`，原有指定 PID 模式为 false。启动参数不写入日志。失败或等待阶段取消时增加 session 终止记录，result 为 failed/cancelled，stage 标识 prepare、launch、wait_for_lua、attach、capture 或 stop；该记录不代表已经排空原生队列。

Go/Python 接入成功的 session 另含 `duration_seconds`，表示配置的采集时长上限。终止记录另含 `stop_reason`（`duration_elapsed` 为达到时限，`interrupt` 为控制端收到中断）及 `elapsed_seconds`。实际时长使用控制端单调时钟，从 start 确认后的采集等待开始，计至触发 stop，或等待期间观测到退出、断开或失败；不含启动等待、后续排空、status 查询和 ShutdownThread。尚未开始采集时为 null。采集中中断仍排空并记录 completed，等待 Lua 时中断仍记录 cancelled。上述为控制端 JSONL 的新增字段，不改变 C ABI 或通信帧；旧日志缺少这些字段时，不能仅凭 completed 推断停止原因。

## 客户端退出与会话摘要

Go/Python 继续使用创建或核对时持有的进程句柄。等待 Lua、采集和停止等待中观测目标退出；采集及停止等待每 100 毫秒检查一次。接入、握手、start、status 和 Shutdown 发生失败时也查询进程状态。管道关闭时只额外等待一次、最多 200 毫秒，让进程退出清理完成；期限内目标仍存活则记为断开，不继续等待或重连。

只有进程句柄已 signaled 才调用 GetExitCodeProcess，不能把数值 259 单独当作存活证明。`target_exit` 记录 pid、stage、无符号 `exit_code`、八位十六进制 `exit_code_hex`、GetProcessTimes 返回的实际 `exit_filetime` 和首次观测的 `observed_filetime`。stage 为观察时所在阶段：prepare、launch、wait_for_lua、attach、handshake、start、capture、stop 或 shutdown；不代表已定位游戏故障函数。目标已退出时跳过 ShutdownThread。非零退出码本身不构成原生崩溃结论。

终止 session 及同名 `<session>.summary.json` 使用下列结果：

| result | 含义 | 控制端退出码 |
| --- | --- | --- |
| completed | 按时限或采集中断完成停止及 Shutdown | 0 |
| cancelled | 等待或接入期间被中断 | 130 |
| client_exited | 在会话结束前观测到目标退出，包括目标退出码为 0 | 1 |
| disconnected | 管道已关闭，但检查时目标仍存活 | 1 |
| failed | 超时、非法帧、文件写入或其他控制端失败 | 1 |

终止记录包含 `received_events`、`last_sequence`、`dropped_total`、`stop_status`、`queue_drained`、`target_running`、`target_exit` 和 `summary_path`。计数基于已校验并记录的事件；最后收到的事件及有效 start/stop/status 回复提供已知丢弃数，不把它当成退出瞬间的最终总数。未取得 start 确认时序号和丢弃数为 null；已确认 start 且没有收到事件时序号为 0。start 回复的状态快照可能已含排队事件，允许其 last_sequence 大于 0；接收事件仍从序号 1 开始验证。`target_running` 为结束时的一次观察，无法取得状态时为 null。只有有效的排空停止回复才令 `queue_drained=true`；退出或断开不能保证末尾事件送达。

`stop_reason` 另可为 target_exit、pipe_disconnected 或 error；`failure_kind` 区分 target_exit、pipe_disconnected、protocol_error、log_error、summary_error、process_error 和其他 controller_error。非法帧、序号错误和磁盘错误保持 failed；即使同时发现目标退出，也不会把这些错误改写成管道断开。reader 与其 OVERLAPPED 完成或取消后，才写终止计数并释放管道和进程句柄。

摘要保存 session_id、log_path、配置时长、终止记录，以及 Lua 错误的 `error_groups`。按 type、lua_status、error_type、text、bytes_base64 和 truncated 分组，记录 count、first_sequence、last_sequence；最多保留 128 个不同分组，超出的新分组事件计入 `ungrouped_lua_errors`，原始 JSONL 继续完整记录。摘要使用独占创建并刷新到磁盘，不覆盖已有文件；摘要写入失败会返回错误，JSONL 中可写入的终止记录标为 summary_error，summary_path 为空。

## 导出函数

声明见 `include/hoshimi_ext.h`。Windows x64，C ABI，返回 uint32 Win32 错误码；0 表示成功，不读取可能过时的 GetLastError。传入指针必须在调用期间可读。

| 函数 | 用途 |
| --- | --- |
| HoshimiExtGetAbiVersion() | 本地直接使用通用 C ABI 前查询版本 |
| HoshimiExtInitialize(pipe_name) | 通用开发模式；连接控制端、固定 DLL 并创建工作线程，不安装游戏 Hook |
| HoshimiExtAttach(void* pipe_name) | `__stdcall` 线程入口；参数为目标内存中的 UTF-16 管道名，连接管道、安装匹配的 Lua Hook 和 Windows 调试输出 Hook 后启动工作线程 |
| HoshimiExtCaptureText(text, length) | 接受显式长度的 UTF-8 文本，允许内含 NUL；成功只表示入队 |
| HoshimiExtShutdown() | 禁用采集，通知线程停止，最多等待 3 秒后返回 |
| HoshimiExtShutdownThread(void* unused) | `__stdcall` 线程入口，参数传 null，调用正常 Shutdown |

CaptureText 停用时返回 ERROR_NOT_READY，锁忙返回 ERROR_RETRY，队列满返回 ERROR_BUFFER_OVERFLOW，文本非法返回 ERROR_NO_UNICODE_TRANSLATION 或 ERROR_INVALID_PARAMETER。不要在游戏回调中重试这些错误。生命周期函数由加载端串行调用，CaptureText 可由多个普通线程调用。

加载端在目标进程内、loader lock 之外调用 Attach，禁止用签名不同的导出函数充当线程入口。Attach/ShutdownThread 保持本文线程签名，Go/Python 通过 hello 校验 ABI，匹配后才发送 start；不能用无参数 GetAbiVersion 充当线程入口。接收方静态解析 DLL 导出，不在控制端执行该 DLL；核对指定 PID 的实际 EXE 与原生 x64、目标 Lua 哈希，确认未加载同名扩展，再执行远程 LoadLibraryW。加载入口按实际所属系统模块及 RVA 计算，适配转发导出和 ASLR；加载完成后从目标模块表取得 64 位 DLL 基址，不使用截断的线程退出码作为 HMODULE。

远程调用等待上限为 10 秒。超时时不终止远程线程，也不释放可能仍被读取的参数，要求重启目标后重试。Attach 失败时接收方取消并 join 待完成管道 I/O；已加载的扩展不尝试卸载，下一次使用也要求重启目标。

首次成功初始化后不重新初始化，Shutdown 超时保留线程资源，加载端可再次调用 Shutdown。停止采集通过协议 stop 完成，与 Shutdown 或卸载不同。扩展及匹配的 Lua 模块固定到进程退出，禁止手工卸载。Hook 安装后保持原调用转发，采集关闭或工作线程结束时跳过 Lua 对象检查；不在停止时拆 Hook 或释放 trampoline。正常 stop 排空队列后确认；进程退出、Shutdown、写入超时或断开可能留下未送达事件，不能把普通队列当成崩溃日志保证。

Go/Python 独立诊断命令默认会话 60 秒，允许 `[0, 3600]` 秒及 Ctrl+C。duration_seconds=0 表示没有采集时限，持续至目标退出或控制端取消；正常开服自动使用该模式。接收事件和发送 stop 并行，持续读取至关联的停止回复，再查询 status、调用 ShutdownThread 并刷新文件。管道单次命令和载荷传输超时为 5 秒，等待停止回复最多 10 秒。退出时取消并 join OVERLAPPED 操作；不自动重连。

正常开服只在全部监听就绪后启动本次游戏，由同一服务进程接收和保存事件；停服先取消接入或停止采集，并等待日志与摘要收尾。游戏退出保留 client_exited 记录，服务端继续运行；独立诊断命令仍返回 1。接入、协议或文件失败保持原结果分类，服务端显示错误并继续开服。Go 的 Result 只向调用方返回日志路径与最终结果，不改变 C ABI 或管道帧版本。

## 启动游戏并采集

Go `client-diagnostics --launch` 与 Python `client_ext.py --launch` 在启动前检查扩展并准备接收管道，再用 CreateProcessW 直接启动指定的 x64 EXE，工作目录为其父目录。控制端使用创建时返回的进程句柄及 PID，核对实际路径、架构和创建时间；后续只操作该实例。通过独立进程组隔离 Ctrl+C，GUI 游戏正常显示；不使用 shell 或注入启动参数约定。

启动等待和采集时长独立：startup-timeout 默认 120 秒、允许 `(0, 3600]`；模块每 100 毫秒检查一次，初始加载器尚未就绪时仅在该期限内继续检查。进程提前退出返回实际退出码；到期或等待中 Ctrl+C 取消会关闭接收资源并保留客户端，尚未调用 LoadLibraryW。识别 Lua 模块后由原有 Attach 校验其哈希及运行时入口，握手匹配并确认 start 后才开始 duration 计时。

可重复的 client-arg 每次只提供一个游戏参数，使用 Windows 参数转义，不记录完整参数。launch 与已有 pid 模式互斥；当前不自动发现已有进程，也不追踪官方启动器创建的游戏子进程，必须直接指定游戏 EXE。游戏自身的登录和接入配置仍按既有流程准备。

正常停止、等待超时、取消和接入失败都不终止已创建的客户端。该方案在 Lua 模块出现后才安装 Hook，不能保证覆盖最早几次 Lua 初始化调用；提前加载扩展及初始化边界的观测另行设计。

## 运行时功能预留

未来添加游戏操作时，定义独立命令编号、参数与结果，并增加明确的能力名称。IPC 线程完成边界校验后投递到目标构建已验证的游戏线程入口；任务要有编号、期限和场景有效性检查。当前不实现空的主线程队列、任意地址写入、通用脚本执行或插件加载命令。

客户端构建适配以关键模块 SHA-256、模块 RVA、预期指令及调用约定为依据。不匹配时禁用具体能力并报告原因，不能猜测函数签名。异常观测与普通文本采集分开设计，保留原处理链，不把 VEH 的一次异常当成进程崩溃。
