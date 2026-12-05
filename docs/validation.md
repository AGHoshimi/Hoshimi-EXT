# 初始化验证记录

验证日期：2026-12-05。

本记录对应纯 C++ 版本：DLL、公共接口和独立开发宿主均由 C++17 实现。验证只在独立宿主进程中进行，没有加载到实际游戏。

## 构建

- 使用 PowerShell 7、MSVC 19.51.36263.0、CMake 4.3.1-msvc1 和 Ninja，构建 Windows x64 Release。
- DLL 和宿主均启用 `/W4 /WX /permissive- /utf-8 /EHsc`，构建退出码为 0。
- `scripts/build.ps1` 的 PowerShell 语法解析无错误。

| 产物 | 大小 |
| --- | --- |
| `dist/HoshimiExt.dll` | 344576 字节 |
| `dist/HoshimiExtHost.exe` | 278528 字节 |

本次 DLL SHA-256：`10CD27B8EA0CFC7476CB9960DD70197C9BCBEC4E10735BA4ED399C831D7B6AC6`。

构建命令：

```powershell
pwsh -File E:\Hoshimi\Hoshimi-EXT\scripts\build.ps1
```

构建日志保存在 `E:\Hoshimi-Temp\Hoshimi-EXT\build\configure.log` 和 `native-build.log`。

## C++ 宿主的实际采集

执行：

```powershell
E:\Hoshimi\Hoshimi-EXT\dist\HoshimiExtHost.exe -out E:\Hoshimi-Temp\Hoshimi-EXT\initialization-20261205\cpp-sessions
```

宿主退出码为 0。实际解析会话日志 `5d6b5b099ac7fced36fa2c029e8fdb1c.jsonl`，确认：

- 共 10 行有效 JSON，记录握手、控制请求及回复、事件和完成状态。
- 收到 1 条事件，中文、引号和换行与输入逐字一致，丢弃总数为 0。
- stop 回复到达前已收到事件；回复中的 `capturing=false`、`queued=0`、`last_sequence=1`。
- 停用后采集返回 `ERROR_NOT_READY`；status 查询和 Shutdown 成功。
- 日志记录的已加载 DLL 哈希与上述产物一致；成功结束时日志刷新到磁盘。

## 原生边界

复用仓库外的一次性 Win32 验证脚本，通过 Python `-B` 调用同一个最终 DLL；这些脚本不是工程组成部分，也不是运行依赖。

| 范围 | 实际结果 |
| --- | --- |
| ABI 与生命周期 | ABI 为 1，非法管道名被拒绝，停用时采集被拒绝，拒绝二次初始化，重复 Shutdown 成功 |
| 帧读取与命令 | 分段帧头可读取，未知命令返回 `unsupported_command` 且仍可继续通信 |
| 文本边界 | 非法 UTF-8、空文本和 769 字节文本被拒绝；中文、内嵌 NUL、引号和换行完整往返 |
| 停止与状态 | stop 先排空事件再回复；后续 status 与停止状态一致 |
| 管道意外断开 | 等待真实线程句柄确认工作线程结束，采集关闭，宿主进程继续存活 |
| 不兼容协议版本 | 返回 `invalid_frame`，工作线程结束，采集关闭 |

三份脚本 `native_boundaries.py`、`native_disconnect.py`、`native_bad_frame.py` 均退出 0，保存在 `E:\Hoshimi-Temp\Hoshimi-EXT\initialization-20261205`。

## 验证范围与工作区状态

当前完成实施计划阶段 A。未验证实际游戏加载、目标函数定位、游戏 Hook、主线程调用和异常 dump；队列压力、多线程竞争及慢接收端超时也不在本次执行覆盖中。Go/Python 正式接入由各自仓库后续实现。

旧 Go 源码和模块依赖已移除。清理旧生成文件及空目录的命令被自动审批以 `blocked by policy` 拒绝，未提供详细原因；因此 `dist/hoshimi-ext.exe` 和 `dist/THIRD_PARTY_NOTICES.txt` 暂留。它们位于 Git 忽略目录，不参与当前 C++ 构建和验证。
