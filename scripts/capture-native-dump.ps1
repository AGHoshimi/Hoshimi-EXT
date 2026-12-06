#requires -Version 7.0
<#
.SYNOPSIS
使用微软 ProcDump 为明确指定的本机进程采集一份原生 dump，并保存采集身份和日志。
#>
[CmdletBinding()]
param(
    [Parameter(Mandatory)][ValidateRange(1, [int]::MaxValue)][int]$ProcessId,
    [Parameter(Mandatory)][string]$TargetExe,
    [Parameter(Mandatory)][ValidateSet('Exception', 'Exit', 'Snapshot')][string]$Mode,
    [Parameter(Mandatory)][string]$ProcDumpPath,
    [string]$OutputRoot = 'E:\Hoshimi-Temp\Hoshimi-EXT\native-dumps',
    [switch]$AcceptEula
)

Set-StrictMode -Version Latest
$ErrorActionPreference = 'Stop'

# Stream ProcDump's UTF-16 output as UTF-8, and cancel its debugger gracefully on interruption.
function Invoke-ProcDumpCapture {
    param([string]$Tool, [string[]]$ToolArguments, [string]$LogPath, [int]$TargetId)
    $startInfo = [Diagnostics.ProcessStartInfo]::new($Tool)
    $startInfo.UseShellExecute = $false
    $startInfo.CreateNoWindow = $true
    $startInfo.RedirectStandardOutput = $true
    $startInfo.RedirectStandardError = $true
    $startInfo.StandardOutputEncoding = [Text.Encoding]::Unicode
    $startInfo.StandardErrorEncoding = [Text.Encoding]::Unicode
    foreach ($argument in $ToolArguments) {
        $startInfo.ArgumentList.Add($argument)
    }
    $collector = [Diagnostics.Process]::new()
    $collector.StartInfo = $startInfo
    # Pre-create ProcDump's documented cancellation event so an early Ctrl+C is retained.
    $cancelEvent = [Threading.EventWaitHandle]::new($false, [Threading.EventResetMode]::ManualReset, "ProcDump-$TargetId")
    $writer = [IO.StreamWriter]::new($LogPath, $false, [Text.UTF8Encoding]::new($false))
    $started = $false
    $completed = $false
    try {
        $started = $collector.Start()
        if (-not $started) { throw '无法启动 ProcDump。' }
        $stderr = $collector.StandardError.ReadToEndAsync()
        while ($true) {
            $lineTask = $collector.StandardOutput.ReadLineAsync()
            while (-not $lineTask.IsCompleted) { [void]$lineTask.Wait(200) }
            $line = $lineTask.GetAwaiter().GetResult()
            if ($null -eq $line) { break }
            $writer.WriteLine($line)
            $writer.Flush()
            Write-Host $line
            if ($line -match 'Dump 1 complete:') { $completed = $true }
        }
        $collector.WaitForExit()
        $errorText = $stderr.GetAwaiter().GetResult()
        if ($errorText.Length -gt 0) {
            $writer.Write($errorText)
            Write-Host $errorText
        }
        return @{ ExitCode = $collector.ExitCode; DumpComplete = $completed }
    }
    finally {
        try {
            if ($started -and -not $collector.HasExited) {
                [void]$cancelEvent.Set()
                if (-not $collector.WaitForExit(10000)) {
                    throw "ProcDump 尚未退出，请对 PID $TargetId 执行 ProcDump -cancel 后检查工具日志。"
                }
            }
        }
        finally {
            $writer.Dispose()
            $collector.Dispose()
            $cancelEvent.Dispose()
        }
    }
}
if (-not $IsWindows -or [IntPtr]::Size -ne 8) {
    throw '原生 dump 采集需要 Windows x64 PowerShell 7。'
}
foreach ($path in @($TargetExe, $ProcDumpPath, $OutputRoot)) {
    if (-not [IO.Path]::IsPathFullyQualified($path)) {
        throw 'TargetExe、ProcDumpPath 和 OutputRoot 必须是绝对路径。'
    }
}
$executable = (Resolve-Path -LiteralPath $TargetExe).ProviderPath
$tool = (Resolve-Path -LiteralPath $ProcDumpPath).ProviderPath
$outputDirectory = [IO.Path]::GetFullPath($OutputRoot)
$repository = [IO.Path]::GetFullPath((Join-Path $PSScriptRoot '..'))
if ($outputDirectory.Equals($repository, [StringComparison]::OrdinalIgnoreCase) -or
    $outputDirectory.StartsWith($repository + [IO.Path]::DirectorySeparatorChar, [StringComparison]::OrdinalIgnoreCase)) {
    throw 'dump 与采集日志必须保存在 EXT 仓库外。'
}
$toolFile = Get-Item -LiteralPath $tool
$signature = Get-AuthenticodeSignature -LiteralPath $tool
if ($toolFile.VersionInfo.ProductName -ne 'ProcDump' -or $signature.Status -ne 'Valid' -or
    $signature.SignerCertificate.Subject -notmatch '(^|, )O=Microsoft Corporation(,|$)') {
    throw 'ProcDumpPath 必须指向签名有效的微软 ProcDump。'
}

$targetProcess = Get-Process -Id $ProcessId
try {
    # Hold the original process handle so the verified PID cannot be reused during this attempt.
    $targetHandle = $targetProcess.Handle
    $actualExecutable = $targetProcess.MainModule.FileName
    if (-not $actualExecutable.Equals($executable, [StringComparison]::OrdinalIgnoreCase)) {
        throw "PID $ProcessId 的实际路径与 TargetExe 不一致。"
    }
    $creationTime = $targetProcess.StartTime.ToUniversalTime().ToString('O')
    if ($targetProcess.HasExited) {
        throw "PID $ProcessId 已退出；必须在目标存活时开始采集。"
    }
    $captureId = [Guid]::NewGuid().ToString('N')
    $captureDirectory = Join-Path $outputDirectory $captureId
    New-Item -ItemType Directory -Path $captureDirectory | Out-Null
    $metadataPath = Join-Path $captureDirectory 'capture.json'
    $toolLog = Join-Path $captureDirectory 'procdump.log'
    $record = [ordered]@{
        schema_version = 1
        capture_id = $captureId
        requested_mode = $Mode.ToLowerInvariant()
        pid = $ProcessId
        target_exe = $actualExecutable
        target_sha256 = (Get-FileHash -LiteralPath $executable -Algorithm SHA256).Hash.ToLowerInvariant()
        process_creation_utc = $creationTime
        tool_path = $tool
        tool_version = $toolFile.VersionInfo.FileVersion
        tool_sha256 = (Get-FileHash -LiteralPath $tool -Algorithm SHA256).Hash.ToLowerInvariant()
        started_utc = [DateTime]::UtcNow.ToString('O')
        finished_utc = $null
        result = 'running'
        tool_exit_code = $null
        target_running = $null
        target_exit_code = $null
        target_exit_code_hex = $null
        tool_log = $toolLog
        dump_files = @()
        error = $null
    }
    $record | ConvertTo-Json -Depth 4 | Set-Content -LiteralPath $metadataPath -Encoding utf8NoBOM
    Write-Host "采集记录：$metadataPath"
    Write-Host "目标 PID $ProcessId；模式 $Mode；只采集一份完整 dump。"

    $toolArguments = @('-ma', '-n', '1')
    if ($AcceptEula) {
        $toolArguments += '-accepteula'
    }
    if ($Mode -eq 'Exception') {
        $toolArguments += '-e'
    }
    elseif ($Mode -eq 'Exit') {
        $toolArguments += '-t'
    }
    $toolArguments += @($ProcessId.ToString(), $captureDirectory)
    try {
        if ($targetProcess.HasExited) {
            throw '目标在准备期间退出，未启动 ProcDump。'
        }
        $toolResult = Invoke-ProcDumpCapture -Tool $tool -ToolArguments $toolArguments -LogPath $toolLog -TargetId $ProcessId
        $record.tool_exit_code = $toolResult.ExitCode
        $dumpFiles = @(Get-ChildItem -LiteralPath $captureDirectory -Filter '*.dmp' -File)
        # ProcDump 12.02 returns 1 after successfully writing its single requested dump.
        if ($toolResult.ExitCode -notin @(0, 1) -or -not $toolResult.DumpComplete) {
            throw "ProcDump 未确认写入完成（返回 $($toolResult.ExitCode)）；查看 $toolLog。"
        }
        if ($dumpFiles.Count -ne 1 -or $dumpFiles[0].Length -lt 32) {
            throw "未取得一份完整 dump；可能尚未触发、已取消或采集失败。查看 $toolLog。"
        }
        $dumpHeader = [IO.File]::OpenRead($dumpFiles[0].FullName)
        try {
            $headerBytes = [byte[]]::new(4)
            if ($dumpHeader.Read($headerBytes, 0, 4) -ne 4 -or [Text.Encoding]::ASCII.GetString($headerBytes) -ne 'MDMP') {
                throw '输出文件缺少有效的 Windows minidump 文件头。'
            }
        }
        finally {
            $dumpHeader.Dispose()
        }
        $record.result = 'captured'
        Write-Host "dump：$($dumpFiles[0].FullName)"
    }
    catch {
        $record.result = 'failed'
        $record.error = $_.Exception.Message
        throw
    }
    finally {
        if ($record.result -eq 'running') {
            $record.result = 'interrupted'
        }
        $record.finished_utc = [DateTime]::UtcNow.ToString('O')
        $record.target_running = -not $targetProcess.HasExited
        if (-not $record.target_running) {
            $record.target_exit_code = [uint32]([long]$targetProcess.ExitCode -band 0xFFFFFFFFL)
            $record.target_exit_code_hex = '0x{0:X8}' -f $record.target_exit_code
        }
        $record.dump_files = @(Get-ChildItem -LiteralPath $captureDirectory -Filter '*.dmp' -File |
            Select-Object @{Name='path'; Expression={$_.FullName}}, @{Name='size_bytes'; Expression={$_.Length}})
        $record | ConvertTo-Json -Depth 4 | Set-Content -LiteralPath $metadataPath -Encoding utf8NoBOM
    }
}
finally {
    $targetProcess.Dispose()
}
