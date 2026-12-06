# 采集与 Lua Hook 验证记录

记录始于 2026-12-05，以下按实施顺序保留各次实际验证范围。2026-12-06 用户确认最终实机验收完成，第一阶段（采集）已结束；最新依据见[第一阶段收尾](#第一阶段收尾)。

## 构建

- PowerShell 7、MSVC 19.51.36263.0、CMake 4.3.1-msvc1、Ninja，Windows x64 Release。
- C++ DLL 与开发宿主启用 `/W4 /WX /permissive- /utf-8 /EHsc`，静态链接固定 MinHook 及 MSVC 运行库，构建退出码为 0。
- Go 执行 `go vet ./internal/clientext ./cmd/hoshimi` 与 `go build ... ./cmd/hoshimi`，均退出 0；没有修改 VERSION 或生成发布包。
- 两个 Python 接收端通过 Python 3.10 语法解析，实际运行解释器为本机 64 位 Python 3.14；未在 Python 3.10 解释器执行运行时验证。
- `sync-public-py.ps1` 同步并校验 151 个公共文件，两个 `client_ext.py` 的 SHA-256 一致。

| 产物 | 大小 | SHA-256 |
| --- | ---: | --- |
| dist/HoshimiExt.dll | 445440 字节 | `6E29EBB7745C55A2B9EF26EF9ED8B44011F15BC6D40D7C7724EDC91B4A2AB84A` |
| dist/HoshimiExtHost.exe | 278528 字节 | `2B25D7B34E65068323217490410575FC4CF310EF578473B556BDFCDF0197F635` |

原生构建命令：

```powershell
pwsh -File E:\Hoshimi\Hoshimi-EXT\scripts\build.ps1
```

构建日志在 `E:\Hoshimi-Temp\Hoshimi-EXT\build\configure.log` 和 `native-build.log`。原生 Hook 的一次性脚本、fixture、JSONL 及导出表保存在 `E:\Hoshimi-Temp\Hoshimi-EXT\lua-hook-20261205`，通用 ABI 脚本复用 `initialization-20261205`；启动控制的验证保存在 `launch-capture-20261205`，均不进入源码或发布包。本轮启动功能仅修改 Go/Python 控制端，复用表中原生 DLL，未重新构建原生产物。

## 通用 ABI 和 C++ 宿主

最终产物运行 `HoshimiExtHost.exe`，实际收到一条中文、引号、换行文本，stop/status/Shutdown 正常，日志 `cpp-sessions/4f39abbe5606b1686e8a541036eeae6c.jsonl` 记录的 DLL 哈希与上述一致。该模式只有 `diagnostic.text` 和 `collection.control`，adapter 为 null。

复用 `native_boundaries.py`、`native_disconnect.py` 和 `native_bad_frame.py`，三者均退出 0：

| 范围 | 实际结果 |
| --- | --- |
| ABI / 生命周期 | ABI=1，非法管道名拒绝，停用采集拒绝，二次初始化拒绝，重复 Shutdown 成功 |
| 帧读取 / 命令 | 分段帧头可读取，未知命令返回 unsupported_command 后仍可继续通信 |
| 普通文本 | 非法 UTF-8、空文本及 769 字节被拒绝；中文、内嵌 NUL、引号和换行完整往返 |
| 停止 | stop 排空后回复，capturing=false、queued=0，status 一致 |
| 断开 / 错误版本 | 等待真实工作线程句柄确认退出，采集关闭，宿主继续存活 |

## 真实 Lua DLL 的隔离验证

`hook_boundaries.py` 加载当前游戏的真实 `tolua.dll`，新建隔离 Lua state 后通过 Attach 安装 Hook。共接收 5 条 lua_error，丢弃为 0，实际检查：

- 中文、内嵌 NUL、引号及换行完整往返。
- 3000 字节错误保留前 1024 字节，original_length、copied_length 和 truncated 正确。
- 非法 UTF-8 原始前缀通过 Base64 保留，text=null。
- table 和 number 错误仍保持原类型，没有转换为字符串。
- 正常 Lua 调用成功；错误调用原 status=2、栈顶对象及栈深保持正常。
- stop/Shutdown 后仍能调用原 Lua 函数，事件序号不增加。

`hook_disconnect.py` 另在 Hook 已开启时断开管道，通过真实线程句柄确认工作线程结束；采集入口返回 ERROR_NOT_READY，原 Lua 错误调用及栈仍正常。结果分别在 `hook-boundaries-result.json` 和 `hook-disconnect-result.json`。

这些是 fixture 自行创建状态和脚本的结果，不等同于游戏业务回调验证。Hook 不在目标游戏中执行验证脚本。

## 真正跨进程加载与接收

仓库外 `lua_target.exe` 是不链接 EXT 的原生 x64 程序，只加载真实 Lua DLL；控制端通过 PID 与 EXE 远程加载扩展，管道握手后才由 fixture 触发错误。三次正常接收均获得一条 `remote Lua fixture error`，完成 stop/status/Shutdown，目标随后仍能产生原 Lua 错误和正常执行脚本，最后自行退出：

| 控制端 | 成功会话 JSONL（位于 remote-sessions） |
| --- | --- |
| 私有 Python client_ext.py | `8b8598f9052f4217a7fdbd05756710ef.jsonl` |
| Go hoshimi.exe client-diagnostics | `088f2f0ade44b6ca53b3e1fa52543a0d.jsonl` |
| 公开 Python client_ext.py | `cabe3ea342a44f72ae0446d1b12263c8.jsonl` |

`controller_boundaries.py` 分别对 Go 和私有 Python 实测，均通过：

- EXE 路径不符时拒绝，EXT 未加载。
- 超过 DWORD 范围的 PID 在加载前拒绝，避免截断后误指向另一个 PID。
- 已加载同名 EXT 时拒绝第二次接入，不影响现有会话。
- 强制结束接收端后，目标仍能返回原 Lua 错误、正常执行脚本并自行退出。

以上未启动服务端、读取账号或写入真实存档；CLI 接收验证不等于服务端业务回归。

## 初次无图形游戏初始化尝试

本次以隐藏窗口启动 `AetherGazer.exe -batchmode -nographics -logFile <仓库外路径>`，PID=27748，创建时间为 `2026-12-05T22:26:31.2728546+08:00`。进程存活且 Responding=true，已加载 UnityPlayer.dll 和 GameAssembly.dll，但未加载 tolua.dll。日志停留在 Splash/GatewayNode 初始化相关路径，并有无图形模式下的 shader unsupported、缺少脚本及序列化布局错误；本次未确定阻止 Lua 初始化的具体原因。

Go 控制端实际返回“目标尚未加载 tolua.dll；进入客户端 Lua 初始化阶段后再执行”，退出码为 1，未加载 EXT。结果和日志分别保存为 `game-validation.json`、`game-initialization.log`。完成检查后核对路径与创建时间，仅结束本次启动的游戏进程。

该次尝试未取得游戏内 Lua 事件，也未完成正常图形启动、隔离账号登录、一次业务操作、stop 后及接收端断开后的游戏操作。它是早期失败记录，后续用户实机接入结果见下一节。

## 用户提供的真实游戏接入记录

用户以原有 `--pid 1328` 入口采集真实 `AetherGazer.exe`，会话文件为 `E:\Hoshimi-Temp\Hoshimi-EXT\sessions\4545e23fd3544f17acf2fe4a0e473b5e.jsonl`，SHA-256 为 `1028EA3D9FC7937A4E827E8E4DC6CC69F08C43527961AB914F0047CAB43FA025`。实际读取并核对全部 9 行：

- EXE 为 `E:\AetherGazerLauncher\AetherGazer\AetherGazer.exe`，进程创建 FILETIME 为 `134409554536096224`；DLL 哈希与表中产物一致。
- hello 的 PID=1328、ABI=1，包含 `lua.error`，adapter 的 Lua 模块哈希为 `73e66dae0933855d9fa17649b464c20243406dff9dc914b784ab8fee8c7d587b`。
- start 已确认 `capturing=true`；start 回复至 stop 回复约 60.0176 秒。
- stop/status 均确认 `capturing=false`、`queued=0`、`last_sequence=0`、`dropped_total=0`；控制端在 ShutdownThread 成功后写入 `completed`，收到事件为 0。

该记录验证了真实游戏中的匹配构建接入与正常停止，没有游戏内错误样本或具体登录、业务操作证据。当前只观测 `lua_pcall` 返回错误，零事件不能用于证明所有 Lua 路径无错误。该会话使用旧 PID 入口，不作为新增 `--launch` 流程的游戏实测记录。

## Go 直接启动的真实游戏错误采集

用户随后通过 Go `client-diagnostics --launch` 启动实际游戏 EXE，配置启动等待上限 120 秒、采集上限 300 秒。实际读取并核对 `E:\Hoshimi-Temp\Hoshimi-EXT\sessions\67977b2d8966aab970faa2cb5c16663a.jsonl` 的全部 56 行，文件 36,617 字节，SHA-256 为 `4B49C819F191E097E87511C1A2E93B5617A5841733840B3D4B2BCA46F3262E22`。

| 范围 | 实际结果 |
| --- | --- |
| 身份与握手 | launch 与 session 均为 PID 28920，创建 FILETIME 一致，go_controller、launch=true；hello 的 PID、ABI=1、lua.error 和 adapter 哈希匹配 |
| 关键文件 | EXE、EXT、UnityPlayer、GameAssembly、tolua 的当前磁盘哈希均与会话记录一致；EXT 沿用构建表中产物 |
| 创建至 start | 2026-12-05 23:11:51.843882 +08:00 创建，23:12:10.246196 +08:00 确认 start，约 18.4023 秒 |
| 采集窗口 | start 回复至 stop 回复约 142.8559 秒，包含停止回复之前的排空；23:14:33.102076 +08:00 确认停止 |
| 事件 | 46 条 lua_error，序号 1–46 连续，全部 status=2、字符串类型=4、原长和复制长度均为 234 字节、无截断或丢弃 |
| 停止 | completed，stop/status 均为 capturing=false、queued=0、last_sequence=46、dropped_total=0 |

46 条文本完全一致，均为 `game/views/newHero/skin/NewHeroSkinView:0: attempt to concatenate field 'dlcItemID_ss' (a nil value)`，附带原错误对象已有的 traceback。事件均来自线程 16556，首末时间为 23:13:40.578706 和 23:14:29.379844 +08:00；caller 均为本次 `GameAssembly.dll+0x2A92B1B`，未映射为 C# 方法。

仓库外 `E:\Hoshimi-Temp\Hoshimi-EXT\game-session-67977b2d\analysis.md` 与 analysis.json 保存完整核对、哈希及未知项。本地 LJD 对 NewHeroSkinView 字节码反编译并展开指令，定位到 DLC 预览按钮：`TGETS dlcItemID_ss` 后紧接 `CAT`，报错发生在 `ChangeShowDlcState(1)` 之前；同一文件附近赋值和其他读取使用的是 `dlcItemID_`，强烈指向字段拼写问题。输入脚本 SHA-256 为 `6F0C4CEA44B0549DB45CB01C8667E4FEB7135160DC9AA9FE676E820552745941`，与本机 runtime/lua 的副本一致，但未采集运行中脚本的身份或实际对象字段。没有向游戏执行或写入验证脚本。

该实机记录补齐了 Go 直接启动、真实错误样本和停止证据。命令中的 300 秒是上限，旧 JSONL 未记录停止原因，不能仅凭 completed 判定为 Ctrl+C 或时长到期。具体隔离账号、服务端构建、操作步骤以及游戏在 stop 和接收端断开后的具体行为没有完整记录；该 Lua 错误也不构成原生崩溃或服务端协议错误的结论。

## 启动游戏并采集的隔离验证

目录为 `E:\Hoshimi-Temp\Hoshimi-EXT\launch-capture-20261205`。仓库外 `native fixture\launch_target.exe` 不链接 EXT，通过具名事件延迟加载真实游戏 `tolua.dll`，确认控制端接入后才触发错误。它不是完整游戏，未对游戏执行验证脚本。

私有 Python 与 Go 的 `launch_checks.py` 均完成下列检查，结果为 `python-result.json` 和 `go-result.json`：

| 范围 | 实际结果 |
| --- | --- |
| 创建进程 | 从含空格路径启动 x64 EXE，工作目录为 EXE 父目录 |
| 游戏参数 | 空格、双引号、带空格的尾反斜杠参数、空参数和中文原样传递 |
| 延迟加载 Lua | 控制端先进入等待，EXT 尚未加载；允许加载 Lua 后自动接入并收到一条 `launch capture fixture error` |
| 正常停止 | stop/status/Shutdown 成功；目标继续运行，原 Lua 错误和正常脚本仍可执行 |
| 等待超时 | 使用 0.5 秒启动期限，不加载 Lua；控制端返回 1、记录 wait_for_lua 失败，EXT 未加载，目标继续响应 |
| 提前退出 | 等待 Lua 期间目标自行退出；控制端返回 1，报告实际退出码 0 |

公开 Python 同步后也完成一次成功启动采集。三个控制端的成功会话均位于该目录的 `sessions`：

| 控制端 | 成功会话 JSONL |
| --- | --- |
| 私有 Python | `16b8438be9d142b7a24b7333e840eb00.jsonl` |
| Go | `d90ffdcf8f36ef3cb48b4c2cd8987bd2.jsonl` |
| 公开 Python | `1cb01a5752204e718e892b01de91eba1.jsonl` |

`cancel_checks.py` 在隐藏的独立控制台中通过 AttachConsole / GenerateConsoleCtrlEvent 发送真实 Ctrl+C，私有 Python 与 Go 均通过：等待 Lua 时返回 130 并记录 cancelled，EXT 未加载；采集中返回 0，排空一条事件并完成停止。两种情况下目标均继续运行并响应后续操作，结果为 `python-cancel-result.json` 和 `go-cancel-result.json`。

启动前检查也已实测：两端拒绝同时传入 `--launch --pid 0`、将 DLL 作为游戏 EXE，以及将非 DLL 文件作为扩展；没有启动目标，结果为 `startup-boundary-result.json`。最后的 Go CLI 参数检查修改后已重新通过 vet/build，VERSION、go.mod 和 go.sum 未修改。

原有指定 PID 入口复用跨进程检查仍通过，新日志保存在 `lua-hook-20261205\remote-sessions`：私有 Python 为 `ccf101e78961497da46f046cc2179859.jsonl`，Go 为 `1daab1bb590f5b7e8612e7b19e79396b.jsonl`。

上述为首次启动实现的隔离检查；后续 Go 真实游戏结果见前节。模块轮询和安装 Hook 存在时间差，不保证覆盖最早的 Lua 初始化调用；真实游戏中 stop、控制端意外断开后的具体业务操作，以及与 CrashSight 同时运行时的交互仍待验证。

## 采集时长与停止原因记录

核对本次实机数据后，Go/Python 的接入 session 新增 `duration_seconds`，完成记录新增 `stop_reason` 和 `elapsed_seconds`，语义见 [协议](protocol.md)。该改动仅涉及控制端 JSONL，原生 DLL、C ABI 和帧格式未改变；旧实机日志保留原状。

复用已有真实 Lua DLL 的跨进程启动及 Ctrl+C 检查，新 Go 和私有 Python 均通过，结果保存在 `game-session-67977b2d\metadata-result.json`：

| 控制端 | 1 秒采集达到时限 | 60 秒上限内真实 Ctrl+C |
| --- | --- | --- |
| 私有 Python | duration_elapsed，elapsed_seconds 约 1.000346 | interrupt，正常排空并完成 |
| Go | duration_elapsed，elapsed_seconds 约 1.000360 | interrupt，正常排空并完成 |

以上均收到一条实际 Lua 错误，停止后目标继续执行原 Lua 错误和正常脚本。另复用等待 Lua 时的 Ctrl+C 检查，两端仍返回 130、记录 cancelled 并保留目标。相关会话路径存于 metadata-result.json、python-cancel-result.json 与 go-cancel-result.json。公开 Python 源码同步后逐字节一致，151 个公共文件已同步校验，Python 3.10 AST 语法及 Go vet/build 通过。

## 首次 Lua 接入的验收范围

原生错误采集、Go/Python 启动与接收、隔离进程取消及关闭行为已有执行证据；Go 实机已确认直接启动、46 条真实 Lua 错误和正常停止，Python 另有指定 PID 的零事件实机记录。皮肤修复、修复后实机退出与进程外 dump 隔离检查见后文记录；其他业务及停止、断开后继续操作完整游戏仍待实测。队列压力、多线程竞争、慢接收端超时和远程调用超时保留参数的运行分支未在本次覆盖。主动获取完整 Lua traceback、lua_resume、Unity/C# 观测、主线程操作、服务端请求关联及 GM 诊断包整合均不在当前验收结果中。

EXT 保持原生工程，没有 Go/Python 源码或旧 Go EXE。dist 中的第三方声明为本次静态 MinHook/HDE 许可；旧的 Go 宿主不参与当前构建。未提交、push 或发布。

## 皮肤 DLC 字段修复与退出诊断

用户要求按“先修复皮肤字段错误再做客户端退出诊断”的顺序实施。本轮构建、一次性检查与结果均在 `E:\Hoshimi-Temp\Hoshimi-EXT\skin-exit-20261205`，复用启动 fixture 的原始 JSONL 保存在 `launch-capture-20261205\sessions`。没有用隔离进程结果替代完整游戏操作验收。

皮肤补丁绑定以下 NewHeroSkinView 字节码身份：

| 状态 | SHA-256 | 字节数 |
| --- | --- | --- |
| 原始 | `6f0c4cea44b0549db45cb01c8667e4feb7135160dc9aa9fe676e820552745941` | 36,405 |
| 修正 | `66e1b201d8628947c62e0afe4aae66ee6d0d2e6d5045e9407588ddbf69df6a1e` | 36,403 |

只改 DLC 按钮回调的字符串常量 `dlcItemID_ss` → `dlcItemID_` 和所在 LuaJIT 原型长度，不改指令与跳转。实际加载客户端 `tolua.dll`，运行原始/修正字节码的 AddUIListener 并调用捕获的真实按钮回调：原始无商店配置分支复现字段拼接错误；修正后记录 `skin_dlc_pre_123`、设置 showDlc_=true 并调用 ChangeShowDlcState(1)。商店配置存在的原始/修正分支都记录 `skin_dlc_pre_321` 并完成显示状态切换。重复应用幂等、未知脚本拒绝，Go/Python 修正后的脚本逐字节相同。结果在 `skin-callback-checks.json`、`skin-go-checks.json`。

用 UnityPy 独立解析重打包结果：Python 包的 10,299 个 TextAsset 中仅 NewHeroSkinView 改变；Go 原有战斗结算补丁与新增皮肤补丁组合后，仅 BattleCallLua 和 NewHeroSkinView 改变，其余 10,297 个文本资源哈希一致。初次 Go 产物的独立解析因缩短字符串破坏对齐而失败；修正 `internal/unityfs/patch.go` 的字符串四字节尾部对齐和后续对象位移后重建，完整解析及文本对比通过。结果为 `skin-bundle-checks.json`、`skin-go-bundle-checks.json`，最终 Go 组合包 MD5 `793a737bfeeaff92f0e2a15f60c0534d`、大小 37,070,227 字节。

检查 AetherGazer 未运行后，显式工具备份并应用本机 `AetherGazer_Data\StreamingAssets\Windows`：旧 scripts64 为 `5917a66c753d827057009727fa03259c|36370791`，新项为 `3abcca180d4e6555856d47ca0e200699|26240879`，清单 MD5 `74da0dc5b7c4b57aa5c4de70eef96587`。原包保留，备份原包及原清单位于本轮目录 `backup`；重新读取核对包字节、大小和清单，第二次运行保持清单不变。结果为 `skin-applied.json`。这些是本机文件和真实 Lua 运行时的隔离验证，完整图形游戏按钮仍待测试。

Go 与私有 Python 使用现有生产 DLL、真实 Lua DLL 及独立原生进程，逐项通过下列检查；公开 Python 同步后也通过退出/断开组检查：

| 范围 | 实际结果 |
| --- | --- |
| 采集中目标自行退出 | client_exited、stage=capture、目标退出码 0、实际退出 FILETIME；控制端返回 1 |
| 受控非零退出 | 仅结束验证器拥有的 fixture，退出码 37、十六进制 0x00000025；没有据此宣称原生崩溃 |
| 等待 Lua 时退出码 259 | 进程句柄已 signaled，正确记录 client_exited、0x00000103，未把 STILL_ACTIVE 数值当成存活；计数保持 null |
| 目标存活但 DLL 工作线程关闭 | disconnected、target_running=true、target_exit=null；同一进程仍可运行原 Lua 错误及正常脚本 |
| 部分事件与摘要 | 退出/断开前两条同类 Lua 错误保留，received_events=last_sequence=2，分组 count=2，已知 dropped_total=0；没有停止确认时 queue_drained=false |
| 时限与启动期限 | 达到采集时限完成排空；等待 Lua 超时记录失败并保留目标 |
| 实际 Ctrl+C | 等待阶段 cancelled/130；采集阶段排空后 completed/0，目标继续响应 |

结果文件为 `python-exit-result.json`、`go-exit-result.json`、`public-exit-result.json` 及 `python-cancel-result.json`、`go-cancel-result.json`。每个结果保存相应 JSONL 路径，同名 summary 与原始终止记录的结果、计数和退出信息已核对。

另外在验证器拥有的进程中加载独立 `HoshimiFault.dll`；该 DLL 只模拟协议，不装游戏 Hook，用 MSVC C++17 `/W4 /WX` 构建。Go/私有 Python 均通过超长帧头、序号从 2 开始、停止回复缺少状态字段的 protocol_error 检查；通过握手前目标退出检查；start 状态快照已有一条排队事件时仍接收序号 1；预先存在的摘要文件保持原内容，终止记录标为 summary_error、控制端返回 1。结果为 `python-fault-result.json`、`go-fault-result.json`。

两个 Python 仓库的 152 个公共文件已同步校验，新增控制端及皮肤修复模块逐字节一致，Python 3.10 AST 语法检查通过。EXT 的生产 DLL 未改动，SHA-256 仍为 `6E29EBB7745C55A2B9EF26EF9ED8B44011F15BC6D40D7C7724EDC91B4A2AB84A`；本轮诊断无需重建 DLL。真实客户端退出复现、原生异常现场和 dump 尚未取得。

最终 `go vet ./...` 与 Windows amd64 构建通过，读取现有 VERSION=1.0.0、注入构建时间 `2026-12-05T23:58:17+08:00`，VERSION、版本声明、go.mod 和 go.sum 无变更。新 EXE 的 SHA-256 为 `9E9519A7E737B3D75A7D3E737029B185A21F1D8BAF88D82963A8E640F9A929DE`；已更新用户原验收路径 `E:\Hoshimi-Temp\Hoshimi-EXT\launch-capture-20261205\hoshimi-diagnostics.exe`，旧 EXE 按原哈希备份在本轮目录。更新后的确切路径已再执行一次隔离启动、真实错误接收与正常停止，结果为 `acceptance-smoke.json`；构建及备份身份见 `go-build.json`、`acceptance-build.json`。

另以本机已应用 Python 皮肤补丁的实际 scripts64 包 `3abcca180d4e6555856d47ca0e200699`（26,240,879 字节）为输入，运行 Go 自动热更新组合管线，再通过 UnityPy 独立读取并与原始客户端包的全部 10,299 个 TextAsset 对比。仍仅 BattleCallLua 与 NewHeroSkinView 改变，皮肤脚本与 Python 修正结果逐字节一致，重复补丁幂等且未知脚本被拒绝；没有改写本机输入包。此次输出 MD5 为 `be83fb64ac2974147a004c65df9c31ba`、大小 37,070,226 字节，检查结果独立保存在本轮目录的 `after-apply\skin-go-checks.json` 与 `after-apply\skin-go-bundle-checks.json`，前一次原始输入的结果保留。

## 修复后完整游戏验收

2026-12-06 核对会话 `61665989cc5ce5b5ce1717a94b601c43`，原始 JSONL 和同名 summary 保留在 `E:\Hoshimi-Temp\Hoshimi-EXT\sessions`；分析在 `game-session-61665989\analysis.md` 与 analysis.json。用户完成上一轮皮肤预览和正常退出的验收步骤后回复“可以了，你继续”，作为操作通过的人工确认。

| 项目 | 实际记录 |
| --- | --- |
| 进程 | Go 直接启动 PID 14376，原游戏 EXE、UnityPlayer、GameAssembly、tolua 与 EXT 的身份和前次实机匹配 |
| 启动与采集 | 00:16:55.3223963 +08:00 创建，约 18.78 秒后确认开始，配置上限 300 秒，实际采集约 91.64 秒 |
| 事件 | received_events=0、last_sequence=0、最后已知 dropped_total=0，没有收到先前的皮肤字段错误 |
| 退出 | 00:18:45.7415461 +08:00，stage=capture，exit_code=0 / 0x00000000，首次观测延迟约 61.25 毫秒 |
| 终止与摘要 | client_exited、stop_reason=target_exit、target_running=false；summary 与终止记录逐字段一致，Lua 错误分组为空 |

JSONL SHA-256 为 `61233653a5afd97fa139fd205d9373babc3c42be8055b0c79886a8a768572dca`，summary SHA-256 为 `db29df9062eeb8f78fffba9f8b51720fe98300da2a0bff5071c17c2633f2bfaf`。本轮支持皮肤修复的用户确认及真实游戏退出、摘要链路通过。queue_drained=false，不能把最后已知丢弃数解释为退出瞬间的最终计数；没有采集实际加载脚本散列、服务端构建和点击明细。零事件只描述该采集窗口的 lua_pcall 观测范围，不构成无原生异常的证明。stop/意外断开后继续操作完整游戏仍待验收。

## 正常开服自动启动与持续采集

2026-12-06 将已有控制端接入正常服务入口，任务产物与记录保存在 `E:\Hoshimi-Temp\Hoshimi-EXT\automatic-session-20261206`。使用隔离客户端目录、独立存档和回环端口；客户端为仓库外 MSVC C++17 `/W4 /WX` 原生验证器，通过命名事件协调加载真实 tolua.dll、执行 Lua 错误及正常调用、退出。整个验证未启动真实游戏或使用真实账号。

验证从 Go 正常默认开服命令与两 Python 仓库的 `server.py` 入口执行，未替换启动器、采集函数或 DLL。SDK HTTP 返回字符串 data，游戏 TCP 与战斗 UDP 真实监听；客户端由服务端创建，模块加载前等待明确事件，生产 DLL 成功注入后触发两次相同 Lua 错误。在服务端和目标都仍存活时检查 JSONL 已可读取两条错误，再进入退出或停止步骤。未用固定等待时间代替服务就绪或日志写入证据。

| 范围 | 实际结果 |
| --- | --- |
| Go 正常入口，9 项 | 游戏自行退出、采集中停服、等待 Lua 时停服、--no-client、配置关闭自动启动、HTTP 端口冲突、已启用 HTTPS 端口冲突、DLL 缺失、活进程管道断开全部通过 |
| 私有 Python 正常入口，8 项 | 除 Go 专属 --no-client 参数外，同样的生命周期与错误边界全部通过 |
| 公开 Python 正常入口，3 项 | 同步后重新执行游戏自行退出、采集中停服和已启用 HTTPS 端口冲突，通过真实 Lua 错误接收、摘要及启动失败核对 |
| 原有有限时诊断入口，2 项 | 复用原有 launch 检查，Go/Python 均通过指定 1 秒的有限时采集、收到真实错误、排空停止后目标继续执行 |
| 最终 Go 分发包，2 项 | 从 ZIP 解压的实际 EXE/DLL 执行：不带参数启动完成自动接入与停服；--no-log 关闭服务端文件日志但继续保存客户端采集日志 |
| 时长参数精度边界 | 正数小于 Go time.Duration 最小精度时拒绝，未将其静默转为持续模式；显式 duration=0 为持续采集 |

正常模式摘要的 duration_seconds=0，两次错误保留为 received_events=last_sequence=2、dropped_total=0、一个 count=2 的错误分组。采集中停服取得 stop 确认、queue_drained=true、target_running=true，停止后原错误与正常 Lua 调用均继续执行。游戏先退出保存 client_exited 和退出码 0，服务端 HTTP/TCP/UDP 继续可用；管道断开保存 disconnected，服务端与客户端仍能继续运行。启动等待取消不加载扩展并保留目标，端口冲突与 DLL 缺失不创建测试客户端。

同时修正 Python 旧 HTTPS 的启动错误路径：显式启用后绑定失败即结束启动，与 Go 一致。以临时自签证书和实际占用的 HTTPS 端口分别执行三个源码仓库入口，均返回 1、报告该端口绑定错误且未创建客户端；证书未安装到系统证书库。

结果为 `go-checks.json`、`python-checks.json`、`public-checks.json`、`finite-command-checks.json` 和 `package-go-checks.json`。Python 公共范围 153 个文件已同步校验，4 个改动模块通过 Python 3.10 AST 语法检查，Go `vet ./...` 和实际分发构建通过。ZIP 中 12 个文件与预期清单一致，README、DLL 和第三方声明与来源逐字节相同；原生 DLL 保持原散列，Go 版本仍读取 VERSION=1.0.0。

本轮证据覆盖正常开服入口与隔离客户端，不代替完整游戏的自动启动验收，也没有扩大 Unity/C# 或原生日志范围。完整游戏 stop/断开后继续业务操作仍保留为待验收。

## 进程外原生 dump 隔离验证

新增 `scripts/capture-native-dump.ps1`，按需调用独立 ProcDump，未改变生产 DLL 或 Go/Python 控制端。工具及全部隔离产物在 `E:\Hoshimi-Temp\Hoshimi-EXT\native-dump-20261206`。从微软官方下载的 ProcDump 12.02 签名有效，签名人为 Microsoft Corporation；`procdump64.exe` SHA-256 为 `22c2a2b09ade73a342a18dab838354385f73fc98e324b9903fd61fff949c5124`，原下载归档 SHA-256 为 `5fe68e81632f13188930affff20a9a9910170bae654360850d3108cead708a2d`。

仓库外 MSVC C++17 `/W4 /WX` 验证器通过命名事件同步动作，不装 EXT Hook；SHA-256 为 `3ce7459f03f3c5b58a8eea612e54846be859fe0b0698094e265f91dd354655c6`。实际调用操作脚本，检查结果保存在 `dump-checks.json`：

| 范围 | 实际结果 |
| --- | --- |
| Snapshot | PID 23068 的完整内存快照，10,198,886 字节；目标继续执行并正常退出 |
| Exit | PID 23428 正常退出触发退出快照，11,065,262 字节，目标退出码 0 |
| Exception | PID 11404 触发未处理异常，10,200,268 字节；dump 内异常码为 0xE042484F，异常线程 13272，上下文存在 |
| 已处理异常 | 同一异常由目标 SEH 处理，未触发 dump；目标继续运行并正常退出，脚本报告未取得现场 |
| 真实 Ctrl+C | 隐藏独立控制台接收键盘信号后，工具脱离，记录 interrupted；目标继续执行并正常退出 |
| PID/路径不匹配 | 在启动 ProcDump 及创建采集目录之前拒绝，目标继续执行并正常退出 |

独立二进制解析核对三个 dump 的 FullMemory 标志、MiscInfo PID、线程表和模块表；未处理异常的异常码、线程和上下文单独核对。已安装的 WinDbg/CDB `10.0.29617.1000` 又成功打开这三份实际产物并读取线程栈；异常 `.ecxr; kp` 显示 `KERNELBASE!RaiseException` → `dump_target!NativeDumpFixtureFault` → `wmain`。snapshot 栈处于等待事件，exit 栈处于进程结束；日志为 `snapshot-cdb.log`、`exit-cdb.log`、`exception-cdb.log`。本轮使用本地验证器 PDB，缺少 Windows 的完整 PDB，没有把导出符号扩展为游戏方法映射。

核对了 ProcDump 的两个实际边界：其管道输出为 UTF-16，脚本转为 UTF-8 保存；成功写一份 dump 后返回 1，脚本结合完成消息、实际文件及 MDMP 文件头判断成功。同时观察到未处理异常验证器在 ProcDump 下最终以 0 退出，而未监控基线以 0xE042484F 退出；异常现场和工具的 Unhandled 记录完整保留，因此不使用监控后的退出码单独判定崩溃，也未据此宣称异常传播与原运行完全一致。游戏内与 CrashSight 的交互、真实异常现场和 stop/断开后的业务操作仍待补充。用法见 [原生 dump 采集](native-dumps.md)。

## Unity 文件与 Windows 原生输出

2026-12-06 扩展启动端日志文件和 DLL 的 `OutputDebugStringA/W` 观测，任务目录为 `E:\Hoshimi-Temp\Hoshimi-EXT\unity-native-20261206`。Go、私有 Python 和公开 Python 的实际正常开服入口均参与验证，使用隔离存档、回环端口、生产 DLL 和匹配的真实 tolua.dll。原生验证器没有加载 UnityPlayer 或 GameAssembly：它按实际收到的 `-logFile` 参数写入样例文件，另向继承的 stdout/stderr 句柄写入字节。因此文件检查证明参数、句柄和会话归属正确，不构成 Unity/C# 日志的实机证据。

| 范围 | 实际结果 |
| --- | --- |
| 三个控制端的原生输出 | 每端收到 7 条 `native_log` 和 2 条真实 Lua 错误，统一序号 1–9，丢弃数为 0；原生事件计数为 7，Lua 分组计数为 2 |
| 编码与有界复制 | ANSI 引号及换行、UTF-16 中文及 emoji、无效 surrogate、1500 字符 ANSI 截断、截断在 surrogate 中间、两种编码的最大控制字符转义均通过；无效前缀以 Base64 原字节保存 |
| 系统调用转发 | `OutputDebugStringA/W` 调用后的 LastError 与未安装 Hook 的基线一致，A/W 内部转发没有产生重复事件 |
| 停止后的行为 | stop 排空成功，验证器继续执行原 Lua 调用和原生输出；JSONL 不再增加 DLL 事件，三份原始文件继续增加内容 |
| Lua 加载前退出 | 三个控制端均记录实际退出，未加载 EXT，启动时的三份原始文件保留，服务端继续运行 |
| 生命周期复查 | Go 5 项、私有 Python 4 项及公开 Python 1 项检查通过，覆盖采集中停止、正常退出、等待阶段取消、活进程断开及 Go 的 `--no-log` 行为 |
| 冲突参数 | Go/Python 各拒绝 `-logFile`、大小写变体 `-NoLog=1`，不创建验证器进程，不改写预先存在的文件 |
| 最终分发包 | 从 ZIP 解压的确切 EXE/DLL 通过无参数正常启动、`--no-log`、原生输出及 Lua 加载前退出检查；含空格的路径通过 |

结果文件为 `go-native-checks.json`、`python-native-checks.json`、`public-native-checks.json`、`go-checks.json`、`python-checks.json`、`public-checks.json`、`argument-checks.json` 和 `package-go-checks.json`，合计 22 项结果。最终包原生输出的会话为 `d18ffda019fb84bc0776ef95d4a25633`。原生通用开发宿主另通过一条 diagnostic 事件及 start/stop/status 检查，会话为 `62b768c23463aa3c2a1790a8f2333508`；其 hello 不声明游戏和原生系统 Hook，保持通用初始化的原有职责。

生产 DLL 与 C++ 宿主以 MSVC C++17、`/W4 /WX /permissive- /utf-8 /EHsc` 构建通过，公共 C ABI 与帧版本保持 v1。8 个 Python 模块通过 Python 3.10 AST 语法检查，153 个公共文件逐字节同步校验通过。Go `vet ./...` 和正式分发脚本构建通过，版本仍为 1.0.0，VERSION、版本声明、go.mod 和 go.sum 未改。ZIP 的 12 个文件与预期清单一致，DLL、声明和构建时发布文档与来源逐字节相同。

| 产物 | SHA-256 |
| --- | --- |
| `HoshimiExt.dll` | `5f4ddb2ec413b39ea848d44a0263de03e5bc5356a52ea78b30b9442f3cfea302` |
| ZIP 中的 `hoshimi.exe` | `77e9eb5c3358e5ea9f2f7250869d6a34e8a8a2a7bd0bff418363b298db26c764` |
| `Hoshimi-windows-amd64-v1.0.0.zip` | `d5c51950d87c41ebd079d4551a8be79975dbed61dff016aaf7379647c9deba33` |

完整构建身份、结果索引和最终文件核对保存在任务目录的 `final-artifacts.json`。完整游戏的 Unity 引擎输出、C# 日志及异常堆栈、第三方原生输出，以及 stop/断开后的业务操作仍待实机验收。该实现不保证捕获游戏过滤或没有输出的内容，也不保证普通队列在崩溃前送达最后事件；覆盖边界见 [Unity 与原生日志](unity-native-logs.md)。本轮未启动真实游戏、未提交或发布。

## 正常入口与 Unity/C# 实机验收

2026-12-06 核对用户提供的 `E:\Hoshimi-windows\logs`，客户端会话为 `065fb361cd857c59c5e2743caf4fbe6b`，对应服务端日志为 `2026-12-06T01-52-01.log`。原日志保持原状，大小、SHA-256、时序和核对结果保存在仓库外 `E:\Hoshimi-Temp\Hoshimi-EXT\game-session-065fb361\analysis.md` 与 analysis.json。本次没有另行启动游戏或向游戏执行验证代码。

实际服务端为 1.0.0、编译时间 `2026-12-06T01:51:09+08:00`；EXE SHA-256 为 `96f21ec87dfb018a36cc92b77eff8f45fe83e528cfbbe7d16460d20b374fccd0`，DLL 仍为 `5f4ddb2ec413b39ea848d44a0263de03e5bc5356a52ea78b30b9442f3cfea302`。两者与核对时 dist ZIP 逐字节一致，该 ZIP SHA-256 为 `f963353d42176512e637be987fc4c9c5b7378aa287f0040cf33fc6feaad62f62`。本次 EXE 晚于前节 01:39:13 的隔离验证构建，分别保留身份；UnityPlayer、GameAssembly 和 tolua 的会话哈希与既有目标一致。

| 项目 | 实际记录（+08:00） |
| --- | --- |
| 服务就绪与自动启动 | 01:52:01.919 HTTP/TCP/UDP 就绪；01:52:01.925735 创建真实游戏 PID 14832 |
| DLL 接入 | 01:52:21.371765 记录会话及 start 确认，创建后约 19.45 秒；hello 声明 lua.error 与 native.debug_output |
| Unity 文件 | 525,508 字节、11,974 行（按 LF 分行），严格 UTF-8；含 Unity 2022.3.62f3c1 初始化、图形设备、C# 输出与异常栈、OnApplicationQuit 及输入系统 Shutdown |
| 标准流 | stdout 为 1,771 字节、30 行 UnityMemory 初始化信息；stderr 文件存在且为 0 字节 |
| DLL 事件 | 3 条相同 Lua 错误，序号 1–3，均未截断，最后已知 dropped_total=0；native_log=0 |
| 游戏退出 | 01:53:50.512497，退出码 0；进程运行约 108.59 秒，持续模式实际采集约 89.14 秒，退出观测延迟约 45.04 毫秒 |
| 会话摘要 | JSONL 与摘要中的终止字段全部一致，error_groups 仅一组、count=3；target_exit、target_running=false、queue_drained=false |
| 游戏退出后服务 | 后台任务继续记录，直到 01:56:39.391 收到停止信号；游戏退出后服务又运行约 168.88 秒 |

本次完整游戏补齐 Go 正常开服自动启动、生产 DLL 接入、Unity/C# 日志及已有异常堆栈落盘、stdout、Lua 错误和退出摘要的实机证据。Unity 文件包含 725 个 Debug.Log、20 个 LogWarning 和 3 个 LogError 调用帧；其中一条 LogError 的正文是 `UpdateClintConfigs success`，不能把该帧数直接作为业务失败数。

采集发现以下待定位问题：

- `game/views/recharge/RechargeTotalRechargeView:0: attempt to compare number with nil` 共 3 次，发生在 01:52:46.461841、01:52:46.961768、01:52:47.462102。调用链经过 Lua Timer 和 FuncTimer，Unity 第 9252、9274、9296 行（按 LF 分行）的 LuaException 与 DLL 文本对应。具体 nil 字段及其数据来源尚未核实。
- Unity 第 1009 行（按 LF 分行）出现 `MissingMethodException: Default constructor not found for type System.String`，调用链经过 LitJson.JsonMapper 和 YSMixCore.FirstInstallCallback 的 JSON 反序列化。该异常证明 C# 异常栈已保存，响应字段的根因仍待定位。
- 另有 PCLauncherBridge 启动器通知连接拒绝、Curl 35 证书校验失败和 ThinkingData 远端配置失败。日志未出现先前的 `dlcItemID_ss`，但没有本次皮肤操作明细，未据此追加皮肤功能验收。

原生调试 Hook 的能力声明已确认，本次没有 OutputDebugString 阳性事件，不能把 native_log=0 作为真实原生输出采集通过或失败的证据。stderr 也没有实际输出样本。目标先退出，没有 stop 排空确认，因此 dropped_total=0 仅是最后已知值。完整游戏 stop/断开后继续操作、原生异常 dump、Python 实机及未启用 Hook 的对照仍未在本次覆盖。客户端业务错误与采集链路的验收分别记录，不将退出码 0 解读为没有发生已处理错误。

## 运行目录、通道自检与 HOOK 诊断包

2026-12-06 按本次需求补齐日志归档、原生 A/W 通道自检、收尾覆盖说明及网页诊断包。任务目录为 `E:\Hoshimi-Temp\Hoshimi-EXT\session-diagnostics-20261206`，其中 `final-artifacts.json` 保存结果索引、最终文件清单及 SHA-256。验证使用隔离账号目录、回环端口和自有原生客户端，加载真实匹配的 tolua.dll 及生产 DLL；没有启动完整游戏，也没有加载 UnityPlayer 或 GameAssembly。

| 验证范围 | 观察结果 |
| --- | --- |
| 三端原生与 Lua 采集 | 每端收到 2 条 collector_probe、7 条目标原生输出和 2 条 Lua 错误，总序号 1–11；native_debug_events=7、丢弃数 0，自检 A/W 各一次 |
| 编码、截断与停用后调用 | ANSI、中文与 emoji、无效 UTF-16、长消息、surrogate 边界、控制字符转义及 LastError 转发检查通过；stop 后原调用仍执行，三份原始文件继续增长，JSONL 不再增加 DLL 事件 |
| 正常运行目录 | JSONL、摘要与三个原始文件统一位于当次运行日志实际文件名去掉 .log 的目录；独立命令继续使用 --out |
| 生命周期与覆盖说明 | Go 5 项、私有 Python 4 项、公开 Python 1 项检查通过，覆盖正常退出、采集中断、等待取消、活进程断开及 --no-log；接入前退出的自检状态为 not_started，停止排空与断开分别为 drained/unconfirmed |
| 实际 GM HTTP 接口 | Go、两个 Python 的预览和下载均包含五类 HOOK 文件，兼容 logs/client，保留空 stderr 和 UTF-16；链接目录被跳过，大文件截断有提示，窄时间范围仅保留对应 JSONL 行 |
| 历史时段与读取额度 | 三端均先读取少量会话头，所选旧日志不会被较新的大日志挤掉；大 JSONL 只输出有效完整行，无效记录有提示，超限摘要整份跳过 |
| 预览快照 | 预览后让目标继续写原始文件，ZIP 内容仍与此前每个预览文件的 UTF-8 内容逐字节一致；重新预览使旧 preview_id 失效，异源请求仍返回 403 |
| 自定义目录与禁用服务端文件日志 | Go --no-log 配合含空格的自定义 --log-dir，通过新目录保存及实际 HTTP 导出检查 |
| 旧 DLL 兼容 | 新 Go/Python 控制端使用本轮前 DLL，收到 2 条 Lua 错误及 1 条缺少 origin 的原生输出；目标原生计数为 1，自检状态 not_supported，正常排空 |
| 最终 ZIP 与通用宿主 | 包内确切 EXE/DLL 通过无参数启动、--no-log、原生采集、Lua 加载前退出及两种导出场景；通用 C++ 宿主仍只收到 1 条 diagnostic 事件，不安装或宣告原生 Hook |

结果索引汇总 27 项隔离场景，通用宿主另行记录。Python 两仓 154 个公共文件逐字节一致，本轮 5 个 Python 文件通过 3.10 AST 兼容检查，网页 JavaScript 语法检查通过；日志与文件标签继续通过 textContent 渲染。MSVC 严格警告构建、Go vet ./... 和正式构建脚本通过。最终 ZIP 包含预期 12 个文件，DLL、依赖声明及发布文档与来源逐字节一致。版本仍为 1.0.0，未改 VERSION、版本声明、go.mod 或 go.sum。

最终 DLL SHA-256 为 `603c57c05f068bbc1d623a699dc39e1470e22e41b020c8452a5de98932c1d4c7`；ZIP 中 EXE 为 `594405c0698084a774a466c6d2096ed1136f224c64dd1044c9874689d332501b`；ZIP 为 `dcdb059dc3221c95a494b084e07c64561b1c39633ad2c211cfff2b290aea670f`。

本轮取得的是隔离目标中的原生 API、自检、生命周期及诊断导出证据；新构建在完整游戏中的自检、真实目标原生输出、stderr 阳性样本、stop/断开后业务操作及真实异常 dump 仍待实测。采集器自检不计入游戏来源数，也不替代真实游戏输出阳性样本。此前发现的充值界面与 SDK 回调错误未纳入本轮修复。

## 第一阶段收尾

2026-12-06 用户针对最终验收清单回复“我已完成这些验收”，据此记录本期实机操作验收完成，第一阶段（采集）结束。清单包含最新构建的完整游戏流程、日志归档和诊断包导出、停止及接收端断开后继续操作、Python 正常入口验证和输出来源检查；未提供单独原始文件的项目以本次人工确认为依据。

本地核对 `E:\Hoshimi-windows\logs\2026-12-06T08-42-03` 中会话 `3dd732f2e2abb9fd1712e4b145668b12`：五类客户端文件位于运行日志同名目录；A/W 自检各一次、状态 passed；采集约 70.56 秒后因 interrupt 正常完成，停止时队列排空、丢弃数 0、游戏进程仍存活。JSONL 终止记录与摘要关键字段一致，Unity 日志在停止后仍继续写入。

该本地会话的游戏来源原生事件为 0，stderr 文件为空；它们按实际无输出记录，不将两条自检事件改记为游戏输出。其余实机操作采用用户确认，真实游戏异常 dump、CrashSight 交互和已发现业务错误继续作为后续任务。
