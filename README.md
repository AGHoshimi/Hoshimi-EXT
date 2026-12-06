# Hoshimi-EXT

> **TL;DR（一句话简介）**  
> 这是深空之眼 Windows x64 客户端原生扩展（Native Extension）的独立 C++ 工程。  
> 核心产物是 `HoshimiExt.dll`，负责注入游戏进程、截获关键 Lua 运行时错误、拦截 Windows 原生调试输出，并配合启动端保存 Unity 引擎原始日志。

> [!NOTE]
> **分工边界**：  
> 本工程只维护 **C++ 进程内 DLL、公共 C ABI 和 C++ 测试宿主**。  
> 真正的服务端启动、DLL 注入与控制代码分别由 Go / Python 源码仓库维护，**不要把控制端代码写进 EXT 仓库**。

---

## 快速导航

- [当前开发状态](#当前开发状态)
- [目录结构速览](#目录结构速览)
- [核心技术能力与边界](#核心技术能力与边界)
- [编译构建](#编译构建)
- [独立测试宿主验证](#独立测试宿主验证)
- [服务端接入与生命周期规范](#服务端接入与生命周期规范)
- [独立诊断模式命令行](#独立诊断模式命令行)
- [原生崩溃 Dump 抓取](#原生崩溃-dump-抓取)
- [运行时四大刚性约束](#运行时四大刚性约束)

---

## 当前开发状态

- **第一阶段（采集基建与错误观测）已收官**：2026-12-06 用户确认完成最终实机验收，阶段正式结束。
- **当前重点**：稳定维护现有采集链路；后续游戏运行时功能改造按需求推进。详细测试依据见 [验证记录](docs/validation.md#第一阶段收尾)。

---

## 目录结构速览

```text
E:\Hoshimi\Hoshimi-EXT/
├── include/     # 公共 C ABI 接口与底层协议帧头定义（hoshimi_ext_wire.h 等）
├── native/      # 核心 C++ DLL 源码、无锁/有界事件队列、命名管道工作线程
├── tools/       # C++ 独立测试宿主（HoshimiExtHost.exe，用于脱机验证通信）
├── scripts/     # PowerShell 构建与 ProcDump 抓取脚本
├── docs/        # 协议定义、实施计划、实机验证记录与分析文档
└── dist/        # 编译产物输出目录（HoshimiExt.dll 等）
```

---

## 核心技术能力与边界

### 1. 核心特性
- **纯粹架构**：C++17 编写，导出稳定 C ABI（版本 1）；静态链接 MSVC 运行库与 MinHook，无额外 DLL 依赖。
- **安全本地 IPC**：基于双向命名管道（`\\.\pipe\HoshimiEXT-<session>`），限定仅允许当前 Windows 用户与 SYSTEM 连接，严拒网络跨机访问。
- **高性能有界队列**：内置 256 条有界环形事件队列。带线程 ID、递增序列号、UTC FILETIME、高精度 QPC 时间戳以及丢弃总数。
- **关键观测点 1（Lua 错误）**：严格校验游戏 `tolua.dll` 的 SHA-256、导出 RVA 与入口指令，拦截 `lua_pcall` 错误返回。绝不破坏原返回值、原始错误对象和 Lua 栈结构。
- **关键观测点 2（原生调试输出）**：拦截 `OutputDebugStringA/W`，保留线程号、调用地址、编码格式。
- **通道自检机制**：DLL 首次收到 start 控制指令后，会通过真实 API 主动触发两条标记为 `origin=collector_probe` 的自检事件，与目标游戏输出严格区分，绝不混淆。

### 2. 技术与观测边界（请务必知悉）
- **不等于原生崩溃**：`lua_pcall` 抓到的报错可能已被游戏上层 Lua 代码 pcall 捕获消化，属于可恢复错误，不能直接判定为游戏闪退。
- **前缀截断原则**：报错文本最多保留前 1024 字节，不现场调用 Lua traceback 或 tostring，防止对游戏线程产生二次损耗。
- **早期加载盲区**：注入发生在游戏加载 `tolua.dll` 之后，无法捕获游戏在最早期引擎初始化的调用。
- **原生游戏调试输出**：深空之眼客户端自身极少调用 `OutputDebugString`，自检事件通过不代表游戏内部存在调试输出。

---

## 编译构建

### 环境要求
- Windows x64 系统，**PowerShell 7** (`pwsh`)；
- 安装 Visual Studio（勾选「使用 C++ 的桌面开发」及「用于 Windows 的 C++ CMake 工具」）。

### 一键构建
```powershell
Set-Location E:\Hoshimi\Hoshimi-EXT
pwsh -File .\scripts\build.ps1
```

- **依赖说明**：构建脚本首次会自动从 GitHub 下载固定版本的 MinHook v1.3.4 并比对 SHA-256，缓存到临时目录，离线构建可复用。
- **构建输出**：编译完成后产物位于 `dist/`：
  - `dist/HoshimiExt.dll`（客户端注入核心）
  - `dist/HoshimiExtHost.exe`（独立验证宿主）
  - `dist/THIRD_PARTY_NOTICES.txt`（开源许可证声明）

---

## 独立测试宿主验证

如果你改动了 DLL 的通信逻辑，不需要启动游戏，直接用宿主验证：

```powershell
# 在自身进程内加载并测试一次管道通信
.\dist\HoshimiExtHost.exe

# 指定会话日志输出目录
.\dist\HoshimiExtHost.exe -out E:\Hoshimi-Temp\Hoshimi-EXT\local-run
```

> [!TIP]
> 宿主程序仅在自身进程内初始化 DLL，验证管道握手、数据编码与启停，**不会向任何外部游戏进程注入代码**。

---

## 服务端接入与生命周期规范

Go / Python 服务端均已完成默认自动化接入。启动服务端后全流程自动运转：
`监听就绪`  `拉起游戏 EXE`  `等待 tolua.dll`  `注入 HoshimiExt.dll`  `管道采集日志`  `游戏退出时生成完整摘要`。

### 关键生命周期规则
1. **游戏退出，服务不崩**：客户端退出后，控制端记录 `client_exited` 并退出码 1，但服务端继续正常开服，不强行自杀。
2. **停服不杀客户端**：服务端按 `Ctrl+C` 停服时，先发送 stop 指令等待采集收尾排空，**完整保留游戏进程**，绝不杀进程。
3. **只开服不启动游戏**：
   - Go 服务端：启动时加参数 `hoshimi.exe --no-client` 或配置 `auto_launch_client=false`；
   - Python 服务端：在 `config_local.py` 中设置 `AUTO_LAUNCH_CLIENT = False`。
4. **日志归档结构**：
   服务端 `logs/` 下会创建与当次运行日志同名的文件夹（如 `logs/2026-12-05T19-27-06/`），集中保存 5 份文件：
   - `<会话ID>.jsonl`（结构化事件流）
   - `<会话ID>.summary.json`（会话元数据与统计摘要）
   - `<会话ID>.unity.log`（引擎日志）
   - `<会话ID>.stdout.log`（标准输出）
   - `<会话ID>.stderr.log`（标准错误）

---

## 独立诊断模式命令行

若需要脱离服务端独立诊断客户端，可直接调用 Go / Python 控制端脚本：

```powershell
# Python 控制端脱机诊断示例
python -B E:\Hoshimi\AGL_Server\client_ext.py `
  --launch `
  --target-exe "D:\Games\AetherGazer\AetherGazer.exe" `
  --dll "E:\Hoshimi\Hoshimi-EXT\dist\HoshimiExt.dll" `
  --out "E:\Hoshimi-Temp\sessions" `
  --startup-timeout 120 `
  --duration 60
```

```powershell
# Go 编译版脱机诊断示例
.\hoshimi.exe client-diagnostics `
  --launch `
  --target-exe "D:\Games\AetherGazer\AetherGazer.exe" `
  --dll "E:\Hoshimi\Hoshimi-EXT\dist\HoshimiExt.dll" `
  --out "E:\Hoshimi-Temp\sessions" `
  --startup-timeout 120 `
  --duration 60
```

### 核心参数约束

| 参数项 | 约束规则 |
| :--- | :--- |
| **目标跟踪** | 仅跟踪当次拉起的进程实例，绝不扫描系统中已有的其他游戏，也不追踪官方启动器。 |
| **超时等待** | 默认等待 `120` 秒（每 100ms 轮询检测一次，不写死 sleep）。 |
| **采集时长** | 默认 `60` 秒；设置为 `0` 表示不限时，持续采集直到手动中断或游戏退出。 |
| **日志冲突** | `-logFile` 已经由控制端托管，严禁通过客户端参数重复传入 `-logFile` 或 `-nolog`。 |
| **单会话限制** | 同一游戏进程生命周期内只允许一次会话，断开后重新接入必须重启游戏。 |

---

## 原生崩溃 Dump 抓取

遇到未处理异常、崩溃闪退或进程死锁无响应时，可以使用专用的进程外 Dump 抓取工具：

```powershell
pwsh -File E:\Hoshimi\Hoshimi-EXT\scripts\capture-native-dump.ps1 `
  -ProcessId <目标PID> `
  -TargetExe "D:\Games\AetherGazer\AetherGazer.exe" `
  -Mode Exception `
  -ProcDumpPath "E:\Tools\procdump64.exe" `
  -OutputRoot "E:\Hoshimi-Temp\dumps" `
  -AcceptEula
```

- **模式说明**：
  - `Exception`：捕获未处理的硬性崩溃；
  - `Exit`：捕获进程退出的瞬间现场；
  - `Snapshot`：对当前运行中的进程立即打快照（适合排查卡死无响应）。
- 详细说明与 CDB 堆栈分析见 [按需采集原生 dump 文档](docs/native-dumps.md)。

---

## 运行时四大刚性约束

在开发与扩展 Native DLL 时，必须严格遵守以下底层纪律：

1. **绝对不在回调里做 I/O**：Hook 回调内只进行内存拷贝和入队；若队列锁冲突或队列已满，直接累加丢弃数并立即返回，**绝不阻塞游戏主线程**。
2. **单向工作线程写入**：所有管道网络 I/O 均由专用后台线程处理，写入对端单次超时最多 2 秒，对端断开则立即停止工作线程。
3. **优雅停机与排空**：收到 `stop` 指令后，先关闭新事件入队，全力排空已有队列并向对端发确认帧，最后退出线程。
4. **生命周期锁定**：DLL 一旦成功注入初始化，便与目标进程同生共死，不支持动态 Unload 卸载，确保 Hook trampoline 地址绝对安全。