# Lua Hook 目标与证据

核对日期：2026-12-05。客户端根目录为 `E:\AetherGazerLauncher\AetherGazer`。本次使用 MSVC dumpbin、PE 导出解析及 Capstone 反汇编，另以真实 DLL 的隔离 Lua state 验证调用；未取得 REA 工具证据或完整 IL2CPP 方法映射。

## 文件身份

| 文件 | SHA-256 |
| --- | --- |
| AetherGazer.exe | `99A8B1F556AFBE881025BA8C771AD6B2680984130232639C137F428918673524` |
| GameAssembly.dll | `E5DDC9C8E7A2DE662935AD4F7ED2541EDF2BFF326B443FD4D99BC4871C3C7FA1` |
| UnityPlayer.dll | `5E539BA2B9EC9832B7A1AB4C25933A1471AF698FEF15B5AADF7CDFFD906D0129` |
| AetherGazer_Data/il2cpp_data/Metadata/global-metadata.dat | `55F2C153BDD968D80265B76F6DFC4DF55B4602579F0C8862D21545148BB51187` |
| AetherGazer_Data/Plugins/x86_64/tolua.dll | `73e66dae0933855d9fa17649b464c20243406dff9dc914b784ab8fee8c7d587b` |

Lua DLL 为 x64 PE，文件 1,030,079 字节，SizeOfImage 为 905,216 字节。其 preferred image base 为 `0x613c0000`；运行中使用实际加载基址，禁止把 preferred base 当成绝对地址。

## 导出与调用契约

| 导出 | RVA | 前 16 字节（仅前三项用于运行时校验） |
| --- | --- | --- |
| lua_pcall | `0x2c480` | `56534883ec28488b71104183f9000fb6` |
| lua_type | `0x2a420` | `534883ec204889cbe863faffff488b08` |
| lua_tolstring | `0x2aca0` | `5756534883ec2089d74889ce4c89c3e8` |
| lua_gettop | `0x2a200` | — |
| luaL_loadbuffer | `0x35280` | — |
| luaL_newstate | `0x682c0` | — |
| lua_close | `0x24920` | — |

反汇编入口和隔离调用核对了 Windows x64 C API 参数：`int lua_pcall(void* L, int nargs, int nresults, int errfunc)`、`int lua_type(void* L, int index)`、`const char* lua_tolstring(void* L, int index, size_t* length)`。`lua_tolstring` 对已为字符串的对象走直接读取分支；Hook 仅在 `lua_type(L,-1)==4` 时调用它，避免把 number 等对象转换为字符串。

MinHook 固定到 v1.3.4 提交 `c3fcafdc10146beb5919319d0683e44e3c30d537`。安装前先持有 Lua 模块引用，校验文件大小、SHA-256、三个导出 RVA 与指令。入口已被其他 Hook 改动时拒绝安装。成功后固定模块与 trampoline 至进程结束，不在 stop 时拆卸；不能据此断言已验证所有其他采集器的交互。

## 观察与覆盖

仅 Hook `lua_pcall`，先执行原函数，再对非零 status 读取原错误对象。Hook 在原调用线程读取并限长复制，保留返回值、栈顶对象和 Win32 LastError；管道和 JSON/Base64 编码在工作线程。

隔离状态实测了中文、内嵌 NUL、长字符串、非法 UTF-8、table 与 number 错误、正常返回以及 stop/Shutdown 后继续调用。Go/Python 另在不链接 EXT 的原生进程中完成真实远程加载和事件采集。证据脚本及导出表保存在 `E:\Hoshimi-Temp\Hoshimi-EXT\lua-hook-20261205`，不进入源码或发布包。

该边界包含可能已被业务处理的 Lua 错误，不代表未处理异常或原生崩溃。不覆盖 `lua_resume`、Unity/C# 异常、完整协议接收/解码/回调，不主动执行 traceback 或 Lua 脚本。原错误文本含调用栈时才会保留其前缀；caller 只有原生地址含义。

初次无窗口客户端未加载 Lua；后续用户实际游戏会话 `4545e23fd3544f17acf2fe4a0e473b5e` 已核对 hello、模块/扩展身份及正常停止，约 60 秒内没有事件和丢弃。随后 Go 直接启动会话 `67977b2d8966aab970faa2cb5c16663a` 取得 46 条真实 Lua 错误，序号连续、未截断、0 丢弃并正常停止。

46 条文本均为 `NewHeroSkinView` 拼接 nil 字段 `dlcItemID_ss`，原生 caller 均为本次 `GameAssembly.dll+0x2A92B1B`。本地 LuaJIT 字节码的 `TGETS dlcItemID_ss` 后紧接 `CAT`，对应 DLC 预览按钮回调；附近赋值和其他读取使用的是 `dlcItemID_`。这是字段拼写问题的静态依据，没有在目标进程执行或修改脚本，也未采集运行中脚本的身份。字节码输入、离线产物哈希和完整分析保存在 `E:\Hoshimi-Temp\Hoshimi-EXT\game-session-67977b2d\analysis.json` 与 analysis.md；使用本地 LJD，没有 REA 反编译证据。

Go/Python 直接启动模式持有 CreateProcess 返回的进程句柄，限定时间等待 Lua 模块后复用该 Hook。延迟模块加载、错误采集及取消流程在隔离原生进程验证，Go 正常游戏启动与错误采集另有上述实机记录。具体登录/业务步骤、stop 与接收端断开后的操作及 CrashSight 交互仍待核对。模块轮询再安装 Hook 存在时间差，不能据此承诺捕获最早的 Lua 初始化调用。当前状态见 [验证记录](validation.md)。
