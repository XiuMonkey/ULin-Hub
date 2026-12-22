#Requires -Version 5.1
<#
.SYNOPSIS
    ULin Hub 单元测试：定位工具链 → CMake 配置 → 编译 → ctest。

.DESCRIPTION
    本地和 GitHub Actions 跑的是同一份逻辑，工作流里只有一行
    `pwsh -File misc/CI/run-tests.ps1 -Config Release`。

    脚本自己负责：
      * 找 Qt（-QtDir > QTDIR > QT_ROOT_DIR > 常见安装根下版本号最大的 msvc2022_64）；
      * 找 cl.exe（PATH 里没有就用 vswhere 定位 VS，再进 DevShell）；
      * 找 ninja（PATH 里没有就补 <Qt>/Tools/Ninja）与 cmake（同理补 <Qt>/Tools/CMake_64）；
      * 配置 / 编译 / 跑 ctest，并在任一步失败时以非零码退出。

    找不到工具链时直接报错退出，不做静默降级 —— CI 里红得越早越好定位。

.PARAMETER Config
    Debug 或 Release，默认 Debug（与 tests-windows-ninja 预设一致）。

.PARAMETER BuildDir
    构建目录，相对仓库根解析，默认 build/tests。

.PARAMETER QtDir
    Qt 安装前缀（含 lib/cmake/Qt6 的那一层），如 D:\Qt\6.11.2\msvc2022_64。

.PARAMETER Filter
    只跑匹配的测试类，等价 ctest -R <Filter>。

.PARAMETER Jobs
    并行编译的作业数，默认交给 ninja 自己决定。

.PARAMETER SkipConfigure
    跳过 CMake 配置，直接编译（构建目录已配置好时用）。

.PARAMETER BuildOnly
    只配置 + 编译，不跑 ctest。

.PARAMETER Console
    配置 + 编译后直接启动 C++ 测试控制台（ULin Hub.Tests.exe，无参数即交互菜单）。

.PARAMETER NoDevShell
    不改动当前进程环境，要求 cl.exe 已经在 PATH 里。

.EXAMPLE
    pwsh -File misc/CI/run-tests.ps1

.EXAMPLE
    pwsh -File misc/CI/run-tests.ps1 -Config Release -Filter TestTerminalVt
#>
[CmdletBinding()]
param(
    [ValidateSet("Debug", "Release")]
    [string] $Config = "Debug",
    [string] $BuildDir = "build/tests",
    [string] $QtDir = "",
    [string] $Filter = "",
    [string] $Jobs = "",
    [switch] $SkipConfigure,
    [switch] $BuildOnly,
    [switch] $Console,
    [switch] $NoDevShell
)

$ErrorActionPreference = "Stop"

function Write-Step {
    param([string] $Message)
    Write-Host ""
    Write-Host "==> $Message" -ForegroundColor Cyan
}

function Write-Info {
    param([string] $Message)
    Write-Host "    $Message" -ForegroundColor DarkGray
}

# 外部命令不会因为 $ErrorActionPreference 抛异常，退出码必须自己看。
function Invoke-Checked {
    param(
        [string] $Exe,
        [string[]] $Arguments,
        [string] $What = ""
    )
    & $Exe @Arguments
    if ($LASTEXITCODE -ne 0) {
        $label = if ($What) { $What } else { $Exe }
        throw "$label 失败（退出码 $LASTEXITCODE）"
    }
}

function Test-QtPrefix {
    param([string] $Path)
    if (-not $Path) {
        return $false
    }
    return Test-Path (Join-Path $Path "lib/cmake/Qt6/Qt6Config.cmake")
}

function Resolve-QtPrefix {
    param([string] $Explicit)

    $candidates = New-Object System.Collections.Generic.List[string]
    foreach ($item in @($Explicit, $env:QTDIR, $env:QT_ROOT_DIR)) {
        if ($item) {
            $candidates.Add($item)
        }
    }
    foreach ($candidate in $candidates) {
        if (Test-QtPrefix $candidate) {
            return (Resolve-Path $candidate).Path
        }
    }

    # 兜底扫常见安装根：取版本号最大的 6.x msvc 目录，省得每次都传 -QtDir。
    $roots = New-Object System.Collections.Generic.List[string]
    foreach ($drive in @("C:", "D:", "E:", "F:")) {
        # 不能对不存在的盘符调 Join-Path（会抛「找不到驱动器」），先拼字符串再测存在。
        $roots.Add("$drive\Qt")
    }
    if ($env:USERPROFILE) {
        $roots.Add((Join-Path $env:USERPROFILE "Qt"))
    }

    foreach ($rootPath in $roots) {
        if (-not (Test-Path $rootPath)) {
            continue
        }
        $versions = Get-ChildItem -LiteralPath $rootPath -Directory -ErrorAction SilentlyContinue |
            Where-Object { $_.Name -match '^\d+\.\d+' } |
            Sort-Object -Property @{ Expression = { [version]($_.Name) } } -Descending
        foreach ($version in $versions) {
            foreach ($arch in @("msvc2022_64", "msvc2019_64")) {
                $prefix = Join-Path $version.FullName $arch
                if (Test-QtPrefix $prefix) {
                    return (Resolve-Path $prefix).Path
                }
            }
        }
    }
    return $null
}

function Test-CommandExists {
    param([string] $Name)
    return [bool](Get-Command $Name -ErrorAction SilentlyContinue)
}

# <Qt>/6.11.2/msvc2022_64 → <Qt>/Tools
function Get-QtToolsDir {
    param([string] $QtPrefix)
    if (-not $QtPrefix) {
        return $null
    }
    $versionDir = Split-Path -Path $QtPrefix -Parent
    $qtRoot = Split-Path -Path $versionDir -Parent
    return (Join-Path $qtRoot "Tools")
}

function Initialize-Ninja {
    param([string] $QtPrefix)
    if (Test-CommandExists "ninja") {
        Write-Info "ninja: $((Get-Command ninja).Source)"
        return
    }
    $tools = Get-QtToolsDir $QtPrefix
    if ($tools) {
        $ninjaDir = Join-Path $tools "Ninja"
        if (Test-Path (Join-Path $ninjaDir "ninja.exe")) {
            $env:PATH = "$ninjaDir;$env:PATH"
            Write-Info "ninja: $(Join-Path $ninjaDir 'ninja.exe')（取自 Qt Tools）"
            return
        }
    }
    throw "找不到 ninja.exe。装一份 ninja 放进 PATH，或确认 <Qt>/Tools/Ninja 存在。"
}

function Initialize-CMake {
    param([string] $QtPrefix)
    if (Test-CommandExists "cmake") {
        Write-Info "cmake: $((Get-Command cmake).Source)"
        return
    }
    $tools = Get-QtToolsDir $QtPrefix
    if ($tools) {
        $cmakeDir = Join-Path $tools "CMake_64/bin"
        if (Test-Path (Join-Path $cmakeDir "cmake.exe")) {
            $env:PATH = "$cmakeDir;$env:PATH"
            Write-Info "cmake: $(Join-Path $cmakeDir 'cmake.exe')（取自 Qt Tools）"
            return
        }
    }
    throw "找不到 cmake.exe。装一份 CMake >= 3.22 放进 PATH，或确认 <Qt>/Tools/CMake_64 存在。"
}

# DevShell / MSBuild 都跑在 .NET 上，ProcessStartInfo 的环境字典大小写不敏感：
# 进程里同时存在 Path 和 PATH（常见于代理变量）时，写入会抛「已添加项」并让整条构建链失败。
# 这里按大小写不敏感去重，保留先出现的拼法。
function Remove-DuplicateEnvironmentKeys {
    $keys = @([System.Environment]::GetEnvironmentVariables('Process').Keys)
    $keys | Group-Object -Property { $_.ToLowerInvariant() } |
        Where-Object { $_.Count -gt 1 } |
        ForEach-Object {
            for ($index = 1; $index -lt $_.Count; $index++) {
                [System.Environment]::SetEnvironmentVariable($_.Group[$index], $null, 'Process')
            }
        }
}

function Resolve-VsInstallPath {
    $vswhere = Join-Path ${env:ProgramFiles(x86)} "Microsoft Visual Studio/Installer/vswhere.exe"
    if (-not (Test-Path $vswhere)) {
        return $null
    }
    $found = & $vswhere -latest -products * `
        -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 `
        -property installationPath
    if ($LASTEXITCODE -ne 0 -or -not $found) {
        return $null
    }
    return ($found | Select-Object -First 1).Trim()
}

function Initialize-Msvc {
    if (Test-CommandExists "cl") {
        Write-Info "cl.exe: $((Get-Command cl).Source)"
        return
    }
    if ($NoDevShell) {
        throw "PATH 里没有 cl.exe，且指定了 -NoDevShell。请从 Developer PowerShell 运行。"
    }

    $installPath = Resolve-VsInstallPath
    if (-not $installPath) {
        throw "PATH 里没有 cl.exe，vswhere 也没找到带 C++ 工具集的 Visual Studio。请从 Developer PowerShell 运行，或先装 VS 的「使用 C++ 的桌面开发」。"
    }

    $devShell = Join-Path $installPath "Common7/Tools/Microsoft.VisualStudio.DevShell.dll"
    if (-not (Test-Path $devShell)) {
        throw "找到 VS（$installPath）但缺少 DevShell 模块：$devShell"
    }

    Remove-DuplicateEnvironmentKeys
    Import-Module $devShell
    Enter-VsDevShell -VsInstallPath $installPath -SkipAutomaticLocation `
        -DevCmdArguments "-arch=x64 -host_arch=x64" | Out-Null

    if (-not (Test-CommandExists "cl")) {
        throw "进入 VS DevShell 后仍然找不到 cl.exe（VS：$installPath）。"
    }
    Write-Info "cl.exe: $((Get-Command cl).Source)（VS DevShell：$installPath）"
}

# 少数环境里 DevShell 读不到已安装的 SDK 版本（注册表被策略限制、SDK 装在非默认位置），
# INCLUDE/LIB 里就只有 MSVC 自己的目录，编译第一行 cstddef 就报 stddef.h 找不到。
# 这里按 Windows Kits\10 的目录布局兜底补齐；已经完整的 INCLUDE 直接跳过。
function Add-EnvPrefix {
    param([string] $Name, [string] $Value)
    $current = [System.Environment]::GetEnvironmentVariable($Name, 'Process')
    if ([string]::IsNullOrWhiteSpace($current)) {
        [System.Environment]::SetEnvironmentVariable($Name, $Value, 'Process')
    } else {
        [System.Environment]::SetEnvironmentVariable($Name, "$Value;$current", 'Process')
    }
}

function Add-WindowsSdkPaths {
    $kitRoot = Join-Path ${env:ProgramFiles(x86)} "Windows Kits/10"
    $includeRoot = Join-Path $kitRoot "Include"
    if (-not (Test-Path $includeRoot)) {
        return
    }

    $version = Get-ChildItem -LiteralPath $includeRoot -Directory -ErrorAction SilentlyContinue |
        Where-Object { $_.Name -match '^\d+\.\d+' } |
        Sort-Object -Property @{ Expression = { [version]($_.Name) } } -Descending |
        Select-Object -First 1
    if (-not $version) {
        return
    }

    $ucrtInclude = Join-Path $version.FullName "ucrt"
    if ($env:INCLUDE -and ($env:INCLUDE -split ';') -contains $ucrtInclude) {
        return
    }

    foreach ($name in @("ucrt", "shared", "um")) {
        $path = Join-Path $version.FullName $name
        if (Test-Path $path) {
            Add-EnvPrefix "INCLUDE" $path
        }
    }

    $libRoot = Join-Path (Join-Path $kitRoot "Lib") $version.Name
    foreach ($name in @("ucrt", "um")) {
        $path = Join-Path (Join-Path $libRoot $name) "x64"
        if (Test-Path $path) {
            Add-EnvPrefix "LIB" $path
        }
    }
    Write-Info "Windows SDK: $($version.Name)（补进 INCLUDE/LIB）"
}

# ------------------------------------------------------------------
# 主流程
# ------------------------------------------------------------------
$repoRoot = (Resolve-Path (Join-Path $PSScriptRoot "../..")).Path
$sourceDir = Join-Path $repoRoot "misc/tests/CMake"

if (-not [System.IO.Path]::IsPathRooted($BuildDir)) {
    $BuildDir = Join-Path $repoRoot $BuildDir
}

Write-Host "ULin Hub 单元测试" -ForegroundColor White
Write-Info "仓库: $repoRoot"
Write-Info "配置: $Config"
Write-Info "构建: $BuildDir"

try {
    Write-Step "定位工具链"
    $qtPrefix = Resolve-QtPrefix $QtDir
    if (-not $qtPrefix) {
        throw "找不到 Qt。用 -QtDir 指定，或设置 QTDIR / QT_ROOT_DIR 环境变量。"
    }
    Write-Info "Qt: $qtPrefix"
    # CMakeLists 里 QTDIR 优先于 -DCMAKE_PREFIX_PATH，两边保持同一份值。
    $env:QTDIR = $qtPrefix

    Initialize-CMake $qtPrefix
    Initialize-Ninja $qtPrefix
    Initialize-Msvc
    Add-WindowsSdkPaths

    if (-not $SkipConfigure) {
        Write-Step "配置"
        Invoke-Checked "cmake" @(
            "-S", $sourceDir,
            "-B", $BuildDir,
            "-G", "Ninja",
            "-DCMAKE_BUILD_TYPE=$Config",
            "-DCMAKE_PREFIX_PATH=$qtPrefix"
        ) "CMake 配置"
    } else {
        Write-Step "配置（已跳过）"
    }

    Write-Step "编译"
    $buildArgs = @("--build", $BuildDir)
    if ($Jobs) {
        $buildArgs += @("--parallel", $Jobs)
    }
    Invoke-Checked "cmake" $buildArgs "CMake 编译"

    if ($BuildOnly) {
        Write-Host ""
        Write-Host "编译完成（-BuildOnly，未运行测试）。" -ForegroundColor Green
        exit 0
    }

    if ($Console) {
        $testExe = Join-Path $BuildDir "ULin Hub.Tests.exe"
        if (-not (Test-Path -LiteralPath $testExe)) {
            throw "找不到测试程序：$testExe"
        }
        Write-Step "启动测试控制台"
        $env:PATH = (Join-Path $qtPrefix "bin") + [System.IO.Path]::PathSeparator + $env:PATH
        & $testExe
        exit $LASTEXITCODE
    }

    Write-Step "运行 ctest"
    $ctestArgs = @("--test-dir", $BuildDir, "--output-on-failure")
    if ($Filter) {
        $ctestArgs += @("-R", $Filter)
    }
    Invoke-Checked "ctest" $ctestArgs "ctest"

    Write-Host ""
    Write-Host "全部测试通过。" -ForegroundColor Green
    exit 0
} catch {
    Write-Host ""
    Write-Host "构建/测试失败：$($_.Exception.Message)" -ForegroundColor Red
    exit 1
}
