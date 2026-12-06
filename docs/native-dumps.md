# 按需采集原生 dump

`scripts/capture-native-dump.ps1` 使用微软 ProcDump，为明确指定的本机 PID 采集一份完整用户态 dump。它在进程外按需运行，可与 Go/Python 的 Lua 采集同时使用。无需修改 EXT DLL、异常回调或 CrashSight 策略。当前已完成独立原生进程的采集与 CDB 读栈验证，尚未取得完整游戏 dump。

## 工具与模式

从 [Microsoft Sysinternals](https://learn.microsoft.com/en-us/sysinternals/downloads/procdump) 获取 ProcDump，解压至仓库外。脚本要求有效的微软签名及 ProcDump 产品标识；本机验证版本为 12.02。

| Mode | 用途 | ProcDump 触发方式 |
| --- | --- | --- |
| Exception | 等待未处理原生异常 | `-ma -e -n 1`，不启用 first chance |
| Exit | 等待进程结束并保存退出快照 | `-ma -t -n 1`，正常退出也会采集 |
| Snapshot | 立即取得仍存活进程的当前快照 | `-ma -n 1`，可用于无响应时 |

一次复现只为同一 PID 运行一个采集实例；切换模式时结束本轮监控，再重新复现。`Exception` 观察到的异常上下文、`Exit` 快照与 `Snapshot` 快照具有不同含义，不能把任意 dump 归类为原生崩溃。

## 操作

先运行原有 `client-diagnostics --launch` 或 Python 启动采集命令，取得本次启动打印的 PID。在另一个 PowerShell 7 中，将 `12345` 替换为这个 PID 后执行：

```powershell
pwsh -File E:\Hoshimi\Hoshimi-EXT\scripts\capture-native-dump.ps1 `
  -ProcessId 12345 `
  -TargetExe E:\AetherGazerLauncher\AetherGazer\AetherGazer.exe `
  -Mode Exception `
  -ProcDumpPath E:\Hoshimi-Temp\Hoshimi-EXT\native-dump-20261206\tools\ProcDump\procdump64.exe `
  -OutputRoot E:\Hoshimi-Temp\Hoshimi-EXT\native-dumps `
  -AcceptEula
```

上述 ProcDump 路径是本机工具位置，其他电脑须换成实际解压路径。`-AcceptEula` 显式传给工具以接受 Sysinternals 许可；已接受过时可省略。EXE、工具和输出目录都使用绝对路径；输出目录须在 EXT 仓库外。

脚本核对实际进程路径，持有原进程句柄，在开始采集前再次检查目标存活。等待工具输出 `Press Ctrl-C to end monitoring` 后复现目标操作；需要退出快照时改为 `-Mode Exit`，需要立即采集时改为 `-Mode Snapshot`。目标已退出后无法补抓其现场。

每次创建独立目录，保存 `capture.json`、UTF-8 `procdump.log` 和本次 dump。记录包括请求的模式、PID、进程创建时间、EXE/工具散列、工具版本、采集起止时间、工具返回值、目标存活状态及可取得的退出码、输出文件路径和大小。`captured` 要求工具确认完成并取得一份带有效 MDMP 文件头的文件；未触发、文件错误或中断均不作为成功采集。

Ctrl+C 通过 ProcDump 官方支持的 `ProcDump-<PID>` 事件停止监控，并等待其退出；它与 `procdump64.exe -cancel <PID>` 具有相同作用，会取消所有监控这个 PID 的 ProcDump 实例。脚本不强杀采集器或目标。取消检查已验证目标随后继续执行并正常退出；采集中断时 `capture.json` 标为 interrupted，已产生的文件仍列出，不能视为完整现场。

ProcDump 12.02 成功写完一份 dump 后实际返回 `1`，因此记录原返回值，并结合完成消息、文件数量和文件头判断结果；脚本完成采集时返回成功。完整内存 dump 可能很大并包含进程内凭据，保留在本机诊断目录，不放入源码仓库或发布包。

## 读取现场

用 WinDbg/CDB 打开实际 dump。未处理异常可依次使用 `.lastevent`、`.ecxr`、`kp` 与 `lm`；对退出或当前快照先用 `~* kp` 和 `lm` 查看线程及模块。有匹配 PDB 时加载相应符号；游戏缺少映射时按当次模块基址记录 `GameAssembly.dll+RVA` 等位置，不补猜方法名。

本机验证使用已安装 WinDbg 的 amd64 CDB，三个模式的 dump 都能读取线程、模块和栈；异常现场还能读取异常码 `0xE042484F`、实际异常线程及验证函数 `NativeDumpFixtureFault`。它们是隔离验证器的证据，不是游戏现场。

验证还发现：相同验证器未被监控时以 `0xE042484F` 退出，经 ProcDump 12.02 记录未处理异常后最终退出码却为 `0`。这说明该工具下的进程结果可能与原运行不同；保存工具输出、dump 异常上下文和原控制端日志，不能仅凭监控后的退出码判断是否发生原生异常。ProcDump 与完整游戏、CrashSight 的交互仍待实测。

实际检查与文件身份见 [验证记录](validation.md#进程外原生-dump-隔离验证)。
