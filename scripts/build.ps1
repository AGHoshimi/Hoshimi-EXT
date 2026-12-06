#requires -Version 7.0
<#
.SYNOPSIS
构建 Windows x64 C++ DLL 和独立开发宿主；中间文件保存在仓库外。
#>
[CmdletBinding()]
param(
    [string]$BuildRoot = 'E:\Hoshimi-Temp\Hoshimi-EXT\build',
    [string]$OutputRoot = (Join-Path $PSScriptRoot '..\dist')
)

Set-StrictMode -Version Latest
$ErrorActionPreference = 'Stop'
$repository = [IO.Path]::GetFullPath((Join-Path $PSScriptRoot '..'))
$buildDirectory = [IO.Path]::GetFullPath($BuildRoot)
$outputDirectory = [IO.Path]::GetFullPath($OutputRoot)
$locator = Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio\Installer\vswhere.exe'
if (-not (Test-Path -LiteralPath $locator -PathType Leaf)) {
    throw '找不到 vswhere.exe；请安装 Visual Studio C++ 工具和 CMake 组件。'
}
$visualStudio = & $locator -latest -products '*' -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
if ($LASTEXITCODE -ne 0 -or [string]::IsNullOrWhiteSpace($visualStudio)) {
    throw '找不到已安装的 Visual Studio x64 C++ 工具。'
}
$cmake = Join-Path $visualStudio 'Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin\cmake.exe'
$ninja = Join-Path $visualStudio 'Common7\IDE\CommonExtensions\Microsoft\CMake\Ninja\ninja.exe'
if (-not (Test-Path -LiteralPath $cmake -PathType Leaf) -or -not (Test-Path -LiteralPath $ninja -PathType Leaf)) {
    throw 'Visual Studio 缺少 C++ CMake 工具组件。'
}
$nativeBuild = Join-Path $buildDirectory 'native'
$temporary = Join-Path $buildDirectory 'tmp'
New-Item -ItemType Directory -Path $buildDirectory, $temporary, $outputDirectory -Force | Out-Null
$savedEnvironment = @{}
foreach ($name in @('TEMP', 'TMP', 'VSLANG')) {
    $savedEnvironment[$name] = [Environment]::GetEnvironmentVariable($name)
}

Push-Location $repository
try {
    $env:VSLANG = '1033'
    Import-Module (Join-Path $visualStudio 'Common7\Tools\Microsoft.VisualStudio.DevShell.dll')
    Enter-VsDevShell -VsInstallPath $visualStudio -SkipAutomaticLocation -DevCmdArguments '-arch=x64 -host_arch=x64' | Out-Null
    $env:TEMP = $temporary
    $env:TMP = $temporary

    & $cmake -S $repository -B $nativeBuild -G Ninja '-DCMAKE_BUILD_TYPE=Release' "-DCMAKE_MAKE_PROGRAM=$ninja" *> (Join-Path $buildDirectory 'configure.log')
    if ($LASTEXITCODE -ne 0) {
        Get-Content -LiteralPath (Join-Path $buildDirectory 'configure.log') -Tail 35
        throw 'CMake 配置失败。'
    }
    & $cmake --build $nativeBuild *> (Join-Path $buildDirectory 'native-build.log')
    if ($LASTEXITCODE -ne 0) {
        Get-Content -LiteralPath (Join-Path $buildDirectory 'native-build.log') -Tail 35
        throw '原生 DLL 构建失败。'
    }
    Copy-Item -LiteralPath (Join-Path $nativeBuild 'HoshimiExt.dll') -Destination $outputDirectory -Force
    Copy-Item -LiteralPath (Join-Path $nativeBuild 'HoshimiExtHost.exe') -Destination $outputDirectory -Force
    Copy-Item -LiteralPath (Join-Path $repository 'THIRD_PARTY_NOTICES.txt') -Destination $outputDirectory -Force
    Get-Item -LiteralPath (Join-Path $outputDirectory 'HoshimiExt.dll'), (Join-Path $outputDirectory 'HoshimiExtHost.exe') |
        Select-Object FullName, Length
}
finally {
    Pop-Location
    foreach ($entry in $savedEnvironment.GetEnumerator()) {
        [Environment]::SetEnvironmentVariable($entry.Key, $entry.Value)
    }
}
