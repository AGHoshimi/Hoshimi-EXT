# Hoshimi-EXT

Windows x64 客户端扩展的独立原生工程，维护 C++ 进程内 DLL、公共 C ABI、采集协议和 C++ 开发宿主。当前实现 Lua 错误与 Windows 原生调试输出采集；启动端另行保存 Unity 和进程输出文件。

Go/Python 接入代码由各自服务端源码仓库维护，通过本仓库公开接口控制 DLL、接收和保存事件。本仓库不包含 Go/Python 控制端。

## 当前状态

- C++17 DLL，显式初始化，C ABI 与原生帧版本均为 1；静态 MinHook。
- 版本化双向本机命名管道，支持握手、开始采集、停止采集和查询状态；管道仅允许当前 Windows 用户及 SYSTEM 连接，拒绝远程连接。
- 256 条有界事件队列，带线程号、序号、UTC FILETIME、QPC 和丢弃总数。普通文本最多 768 字节，Lua 错误和原生调试输出最多保留前 1024 字节。
- 校验目标 `tolua.dll` 的文件 SHA-256、导出 RVA 和入口指令后，观测 `lua_pcall` 返回的错误；保持原返回值、错误对象和 Lua 栈。
- Attach 同时观测 `OutputDebugStringA/W`，保留来源、线程、调用地址和编码；截断或编码无效时保留标记及原始字节。
- 首次 start 回复后通过真实 A/W API 自检，事件标记为 `collector_probe`，与目标来源输出分开计数；控制端摘要记录自检、排空确认和原始文件状态。
- Go/Python 控制端启动指定游戏 EXE、等待 Lua 模块后加载 DLL，接收事件、保存 JSONL 和同名 `.summary.json`；实现位于各自源码仓库。
- PowerShell 7 按需采集脚本调用微软 ProcDump，支持未处理异常、退出快照和当前快照。
- C++ 独立宿主在自身进程内加载 DLL，用真实命名管道接收一条原生事件并保存 JSONL。

`HoshimiExtInitialize` 保持通用开发模式；`HoshimiExtAttach` 安装 Lua 和调试输出 Hook，成功后宣告 `lua.error`、`native.debug_output` 及对应 adapter。Unity/C# 使用引擎原有文件日志路径，没有安装私有 Unity 函数 Hook；IL2CPP 方法映射和游戏主线程调度尚未实现。

覆盖边界：

- 观测点只覆盖 `lua_pcall` 返回的错误，可能包含已被业务处理的错误，不代表原生崩溃，也不覆盖 `lua_resume` 等路径。
- 不调用 Lua traceback 或 tostring，只保留字符串前缀；完整 Lua 栈须由其他证据补足。
- 等待模块再接入存在时间差，不能保证捕获最早的 Lua 初始化调用。
- 实际原生调试输出仍缺阳性样本。

目标依据见 [Lua Hook 证据](docs/lua-hook-evidence.md)，来源与验收边界见 [Unity 与原生日志](docs/unity-native-logs.md)，实机结果见 [验证记录](docs/validation.md)。

## 工程布局

```text
include/     公共 C ABI 和协议帧定义
native/      进程内 DLL、事件队列和管道工作线程
tools/       C++ 独立开发宿主
scripts/     PowerShell 构建脚本
docs/        协议、实施计划和验证记录
```

## 构建

需要 Windows x64、PowerShell 7，以及 Visual Studio 的“使用 C++ 的桌面开发”和“用于 Windows 的 C++ CMake 工具”。工程使用 C++17、Windows SDK 和静态 MinHook，静态链接 MSVC 运行库。

首次 CMake 配置从 GitHub 下载固定 MinHook v1.3.4 提交 `c3fcafdc10146beb5919319d0683e44e3c30d537`，并校验归档 SHA-256；下载及源码保存在仓库外的构建目录，后续构建复用缓存。离线构建可用 CMake `FETCHCONTENT_SOURCE_DIR_MINHOOK` 指定同一提交的本地源码。许可见 [第三方声明](THIRD_PARTY_NOTICES.txt)。

```powershell
Set-Location E:\Hoshimi\Hoshimi-EXT
pwsh -File .\scripts\build.ps1
```

输出为 dist/HoshimiExt.dll、dist/HoshimiExtHost.exe 和第三方声明；宿主与 DLL 放在同一目录。默认中间文件及构建日志保存在 E:\Hoshimi-Temp\Hoshimi-EXT\build，其他检出布局可用 `-BuildRoot` 和 `-OutputRoot` 指定。

构建脚本可在独立 pwsh 进程中运行，其 Visual Studio 开发环境只影响该进程；不自动提交、连接远程仓库或发布。

## 独立宿主

```powershell
.\dist\HoshimiExtHost.exe
.\dist\HoshimiExtHost.exe -out E:\Hoshimi-Temp\Hoshimi-EXT\local-run
```

宿主加载同目录 DLL，在自身进程内初始化扩展，记录 DLL SHA-256，通过命名管道采集一条含中文、引号和换行的文本，再停止并查询状态。默认会话目录为 E:\Hoshimi-Temp\Hoshimi-EXT\sessions。

开发宿主不会启动游戏或向其他进程注入，只能验证 ABI 和采集通信；游戏内日志、异常、崩溃及业务操作以 [验证记录](docs/validation.md) 中实际取得的实机证据为准。

## 接入与生命周期

Go/Python 服务端已在正常启动入口接入扩展：全部监听就绪后自动启动游戏、等待 Lua 并注入 DLL，持续接收至游戏退出或停服。Go 使用 EXE 同目录的 `HoshimiExt.dll`，Python 默认使用 `server.py` 同目录 DLL，也可用 `CLIENT_EXT_DLL` 指定。五类文件保存到服务端 `logs/` 下与当次运行日志实际文件名去掉 `.log` 后同名的目录，网页诊断包包含这些文件并兼容旧 `logs/client`。

- 游戏退出、接入失败均保持服务端运行；停服等待采集收尾并保留游戏，不自动重启或重新接入。
- Go 使用 `--no-client` 或配置 `auto_launch_client=false`，Python 使用 `AUTO_LAUNCH_CLIENT=False` 可只开服。
- 独立的 Go `hoshimi.exe client-diagnostics --launch` 与 Python `client_ext.py --launch` 入口保留，无需 C++ 开发宿主；独立诊断时先关闭正常开服的自动启动。

独立诊断命令示例（EXE、DLL、输出目录均使用绝对路径）：

```powershell
python -B E:\Hoshimi\AGL_Server\client_ext.py --launch --target-exe E:\AetherGazerLauncher\AetherGazer\AetherGazer.exe --dll E:\Hoshimi\Hoshimi-EXT\dist\HoshimiExt.dll --out E:\Hoshimi-Temp\Hoshimi-EXT\sessions --startup-timeout 120 --duration 60
```

```powershell
.\hoshimi.exe client-diagnostics --launch --target-exe E:\AetherGazerLauncher\AetherGazer\AetherGazer.exe --dll E:\Hoshimi\Hoshimi-EXT\dist\HoshimiExt.dll --out E:\Hoshimi-Temp\Hoshimi-EXT\sessions --startup-timeout 120 --duration 60
```

| 约束 | 说明 |
| --- | --- |
| 目标进程 | 只跟踪本次创建的实例，不扫描其他游戏，也不追踪启动器子进程，应直接指定游戏 EXE |
| 启动等待 | 默认 120 秒，范围 (0, 3600]；每 100 毫秒检查模块或进程退出，不使用固定延时 |
| 采集时长 | 独立命令默认 60 秒，范围 [0, 3600]；0 表示持续至游戏退出或中断，从确认 start 后计时 |
| 游戏参数 | 可重复的 `--client-arg=值`，每次一个；控制端管理 `-logFile`，不能另外传入 `-logFile` 或 `-nolog` |
| 入口互斥 | 原有 `--pid` 与 `--launch` 互斥；`--pid` 模式不改变已运行进程的文件输出路径 |
| 单次会话 | 同一进程只支持一次会话，结束或失败后再次接入需重启目标；关闭采集后 Hook 保留并转发原调用 |
| 远程调用 | 超时不强制结束目标线程，参数内存保留到目标退出 |

### 会话记录与退出

- 采集中退出记为 `client_exited`（包括退出码 0），管道关闭但进程仍存活记为 `disconnected`；两者控制端退出码均为 1，末尾队列不保证排空。
- session 记录 `duration_seconds` 配置上限，正常完成时另记 `stop_reason` 和 `elapsed_seconds`；实际时长不含启动等待、排空和 Shutdown。
- 终止记录和摘要含 `native_debug_events`、`log_sources`；摘要另含计数、进程状态和最多 128 个 Lua 错误分组，未知计数为 null。
- `.unity.log`、`.stdout.log`、`.stderr.log` 由游戏进程持有，控制端停止或退出后仍可增长；摘要只记录路径。
- 控制端结束后不再监控客户端。详细字段及时间语义见 [协议](docs/protocol.md#客户端退出与会话摘要)。

### dump 采集

需要进程退出或异常现场时，按本次启动得到的 PID 使用 [原生 dump 采集步骤](docs/native-dumps.md)，选择 Exception、Exit 或 Snapshot 模式，单次保存一份，可与 Lua 会话同时运行。ProcDump 可能影响进程的最终退出行为，原生异常须结合 dump 上下文及工具日志判断。

## 运行时约束

- 采集入口不进行管道和磁盘 I/O；队列锁忙或已满时立即返回并累计丢弃数。单次工作线程写入最多等待 2 秒，控制方断开或持续不接收时停止工作并关闭采集，不重连。
- stop 先禁止新事件，再发送队列中已有事件，最后确认。确认表示事件已交给管道对端，最终持久化由本地接收方负责。
- Shutdown 用于终止工作线程，允许丢弃尚未发送的事件。首次成功初始化后 DLL 固定到进程退出，不支持运行中卸载或第二次初始化。
- 采集 API 是普通线程入口，不用于 VEH、原生致命异常或持有加载器锁的回调。未来异常现场优先由进程外写 dump，游戏功能经已验证的目标线程调度执行。
- 游戏运行时功能按 [实施计划](docs/implementation-plan.md) 分阶段推进；账号、库存、奖励和存档仍由服务端维护。
