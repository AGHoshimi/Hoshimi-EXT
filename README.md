# Hoshimi-EXT

Windows x64 客户端扩展的独立 C++ 工程，维护进程内 DLL、公共 C ABI、采集协议和 C++ 开发宿主。第一阶段只实现采集基础设施，为后续游戏运行时功能保留接口。

Go/Python 接入代码由各自服务端或本地工具仓库维护，通过本仓库公开接口控制 DLL、接收和保存事件。本仓库不包含 Go/Python 控制端，不要求本地接收方另建一个常驻程序。

## 当前状态

- C++17 DLL，显式初始化，C ABI 版本 1。
- 版本化双向本机命名管道，支持握手、开始采集、停止采集和查询状态。
- 256 条有界事件队列，每条最多 768 字节 UTF-8 文本，带线程号、序号、UTC FILETIME、QPC 和丢弃总数。
- C++ 独立宿主在自身进程内加载 DLL，用真实命名管道接收一条原生事件并保存 JSONL。管道仅允许当前 Windows 用户及 SYSTEM 连接，拒绝远程连接。

游戏加载端、Lua/Unity Hook、IL2CPP 地址适配、游戏主线程调度及 dump 写入尚未实现。握手中的 game_adapter 为 null，能力列表只包含 diagnostic.text 和 collection.control。

本次构建、独立宿主采集和原生边界检查的实际结果见 [验证记录](docs/validation.md)。

## 工程布局

```text
include/     公共 C ABI 和协议帧定义
native/      进程内 DLL、事件队列和管道工作线程
tools/       C++ 独立开发宿主
scripts/     PowerShell 构建脚本
docs/        协议、实施计划和验证记录
```

## 构建

需要 Windows x64、PowerShell 7，以及 Visual Studio 的“使用 C++ 的桌面开发”和“用于 Windows 的 C++ CMake 工具”。工程只依赖 C++ 标准库和 Windows SDK，静态链接 MSVC 运行库。

```powershell
Set-Location E:\Hoshimi\Hoshimi-EXT
pwsh -File .\scripts\build.ps1
```

输出为 dist/HoshimiExt.dll 和 dist/HoshimiExtHost.exe，两者放在同一目录。默认中间文件及构建日志保存在 E:\Hoshimi-Temp\Hoshimi-EXT\build。其他检出布局可通过 -BuildRoot 和 -OutputRoot 指定目录。

构建脚本可在独立 pwsh 进程中运行；其 Visual Studio 开发环境只影响该进程。不自动提交、连接远程仓库或发布。

## 独立宿主

```powershell
.\dist\HoshimiExtHost.exe
```

宿主加载同目录 DLL，在自身进程内初始化扩展，记录 DLL SHA-256，通过命名管道开始采集一条含中文、引号和换行的文本，再停止并查询状态。停止确认前持续接收已有事件，检查停用后采集入口返回 ERROR_NOT_READY，关闭工作线程后刷新日志到磁盘。

命令输出会话 JSONL 路径，默认位于 E:\Hoshimi-Temp\Hoshimi-EXT\sessions。也可以指定绝对输出目录：

```powershell
.\dist\HoshimiExtHost.exe -out E:\Hoshimi-Temp\Hoshimi-EXT\local-run
```

开发宿主不会启动游戏或向其他进程注入。宿主记录只能验证 ABI 和采集通信，游戏内日志、异常、崩溃及业务操作需要后续实机验证。

## 接入与生命周期

后续 Go/Python 本地进程先创建协议约定的命名管道；加载端在目标进程内、loader lock 之外调用 HoshimiExtInitialize。初始化默认关闭采集，本地控制方通过 start 明确开启；具体导出和帧格式见 [通信协议](docs/protocol.md)。

采集入口不进行管道和磁盘 I/O；队列锁忙或已满时立即返回并累计丢弃数。单次工作线程写入最多等待 2 秒，控制方断开或持续不接收时停止工作并关闭采集，不重连。

stop 先禁止新事件，再发送队列中已有事件，最后确认。确认表示事件已交给管道对端，最终持久化由本地接收方负责。Shutdown 用于终止工作线程，允许丢弃尚未发送的事件。首次成功初始化后 DLL 固定到进程退出，不支持运行中卸载或第二次初始化。

采集 API 是普通线程入口，不用于 VEH、原生致命异常或持有加载器锁的回调。未来异常现场优先由进程外写 dump，游戏功能经已验证的目标线程调度执行。详细步骤见 [实施计划](docs/implementation-plan.md)。
