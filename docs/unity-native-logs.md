# Unity 与原生日志

更新日期：2026-12-06。目标为 `E:\AetherGazerLauncher\AetherGazer` 的当前 Windows x64 构建。新增路径已经接入 Go 与两个 Python 仓库的正常启动和独立诊断入口。

## 实现与覆盖

| 来源 | 接入方式 | 保存结果 | 覆盖边界 |
| --- | --- | --- | --- |
| Unity 引擎与经过 Unity 日志系统的 C# 输出 | 创建游戏时传入 `-logFile <同会话路径>` | `<会话>.unity.log` | 含引擎实际输出的日志、警告、错误及已有异常堆栈；游戏过滤掉的内容无法恢复 |
| 标准输出、标准错误 | 创建进程时继承两份专用文件句柄 | `<会话>.stdout.log`、`<会话>.stderr.log` | 保存向这两个标准句柄写入的字节；不截断、重编码或按行重排 |
| Windows 调试输出 | DLL 使用静态 MinHook 观测 `OutputDebugStringA/W` | JSONL 的 `native_log` 事件 | start 确认后的普通线程输出，每条最多复制前 1024 字节，共用有界队列及丢弃计数 |
| Lua 错误 | 已有匹配构建的 `lua_pcall` Hook | JSONL 的 `lua_error` 事件 | 保持原有错误对象、返回值、栈及 1024 字节前缀语义 |

三份原始文件与 JSONL、摘要使用同一随机会话 ID。输出文件独占创建；Unity 文件在启动前预留，由引擎打开。Go 使用标准库 Windows 启动实现的句柄白名单，Python 使用 `STARTUPINFOEX` 和 `PROC_THREAD_ATTRIBUTE_HANDLE_LIST`，只继承标准输入、标准输出、标准错误的三个句柄；标准输入为 NUL。

启动参数由 Windows 参数转义规则生成。控制端拒绝额外的 `-logFile`、`-nolog`（不区分大小写，包含 `=` 形式），防止日志路径和启用状态冲突。正常开服使用 `logs/<当次运行日志实际文件名去掉 .log>/`，保留同秒启动后缀；Go `--no-log` 时仍按采集启动时间建立独立目录。独立命令使用 `--out`。`--pid` 模式只扩展 DLL 事件，不重新配置已运行进程的标准句柄或 Unity 文件。

`OutputDebugStringA` 按初始化时的 Windows ACP 解码，`OutputDebugStringW` 按 UTF-16LE 解码。回调只复制有界前缀，工作线程才做转换和 JSON 编码。前缀不是完整有效字符时，text=null，bytes_base64 保存复制的原字节；不扫描整条超长字符串，不猜测原长度。嵌套 A/W 转发只记录外层调用，并保留原系统函数可观察到的 LastError 行为。三类事件的序号统一递增。

stop 禁止 DLL 新事件并排空已接受的队列，Shutdown 结束工作线程。Hook 和 trampoline 保留到进程结束；停用后继续转发原系统调用。Unity 与两个标准流的文件由游戏进程持有，控制端结束后仍可写到游戏退出，避免失效句柄或无人读取的管道阻塞。摘要中的 log_sources 只是文件路径，文件可能继续增长。

2026-12-06 补充：首次 start 回复后通过真实 A/W API 各输出一条 `collector_probe` 自检；目标输出标为 `target`。自检通过只证明当前接入的 A/W 采集通道有阳性证据，不能代替游戏自身原生输出样本。摘要新增 coverage，自检计数与 native_debug_events 分离，并记录事件末尾是否排空、原始文件在收尾时的状态、大小和是否可能继续增长。网页诊断包包含五类文件及覆盖说明，保留空文件，兼容旧目录；预览时冻结文本快照，后续增长不混入已预览的 ZIP。

该实现覆盖列出的输出路径。私有日志系统写入其他文件、ETW、自定义网络上报、主动关闭的日志、未被输出的已处理异常与原生崩溃现场不在上述承诺内。普通队列不提供崩溃时末尾事件送达保证；异常 dump 继续按 [原生 dump 采集](native-dumps.md) 单独处理。

## 目标依据

本轮通过 PE 导出及字符串解析核对目标，未在真实游戏中执行新 Hook。记录保存在仓库外 `E:\Hoshimi-Temp\Hoshimi-EXT\unity-native-20261206\binary-inventory.json`：

| 文件 | 大小 | SHA-256 |
| --- | --- | --- |
| UnityPlayer.dll | 31,105,360 | `5e539ba2b9ec9832b7a1ab4c25933a1471af698fef15b5aadf7cdffd906d0129` |
| GameAssembly.dll | 86,534,144 | `e5ddc9c8e7a2de662935ad4f7ed2541edf2bff326b443fd4d99bc4871c3c7fa1` |

UnityPlayer 仅有两个导出，未发现可直接使用的 Unity 日志回调导出；该结果不排除内部回调。文件包含 `DebugLogHandler::Internal_Log` 和 `Internal_LogException` 字符串，但字符串不足以确定私有函数地址或调用约定，因此本轮使用引擎支持的文件输出入口。此前相同 UnityPlayer 的无图形启动已实际生成引擎日志，历史范围见 [验证记录](validation.md)。

接入时的静态事实来自直接 PE 文件解析，运行事实来自隔离验证器，未取得 REA 反编译证据。后续真实游戏会话 `065fb361` 补齐了 Go 正常入口、Unity/C# 输出及异常堆栈的运行证据，具体范围见后文验收记录。

官方接口依据：

- [Unity Player 命令行参数：-logFile](https://docs.unity3d.com/2022.3/Documentation/Manual/PlayerCommandLineArguments.html)。
- [Windows OutputDebugString](https://learn.microsoft.com/en-us/windows/win32/api/debugapi/nf-debugapi-outputdebugstringa)。
- [UpdateProcThreadAttribute：继承句柄白名单](https://learn.microsoft.com/en-us/windows/win32/api/processthreadsapi/nf-processthreadsapi-updateprocthreadattribute)。

## 验收

隔离验证从实际正常服务入口执行，加载新 DLL 和真实匹配的 tolua.dll，验证原生调试输出、中文及 emoji、无效 UTF-16、跨 surrogate 截断、长消息、最大 JSON 转义长度、Lua 错误、停止及提前退出。验证器按实际收到的 `-logFile` 路径写入示例内容，并向继承的标准句柄写入字节；它未加载 UnityPlayer 或 GameAssembly，这部分验证的是启动参数、文件归属和句柄转发。

真实游戏会话 `065fb361cd857c59c5e2743caf4fbe6b` 已核对 Go 正常开服自动启动与 DLL 接入，Unity 文件为 525,508 字节、11,974 行（按 LF 分行），包含引擎初始化、Debug.Log/LogWarning/LogError 调用帧、C# MissingMethodException 的已有堆栈及退出标志。stdout 保存 UnityMemory 初始化信息，3 条累计充值界面的 Lua 错误在 DLL 事件和 Unity 文件中对应，游戏退出码 0，服务端继续运行至收到停止信号。摘要与终止记录一致。

本次 native_log=0，只有 Hook 能力声明，没有实际第三方原生输出样本；stderr 为空，完整游戏 stop/断开后继续操作及异常 dump 仍待核对。新会话应同时保留 `.jsonl`、`.summary.json` 和三份 `.log`；出现 Lua 超时或接入失败时先检查 `.unity.log`。详细执行结果及发现的业务错误记在 [验证记录](validation.md)。
