[CmdletBinding(PositionalBinding=$false)]
param(
    [string]$IdfPath = $(if ($env:IDF_PATH) { $env:IDF_PATH } else { 'C:\esp\v6.1\esp-idf' }),
    [string]$ToolsPath = $(if ($env:IDF_TOOLS_PATH) { $env:IDF_TOOLS_PATH } else { 'C:\Espressif\tools' }),
    [switch]$Ccache,
    [string]$CcacheDir = $(if ($env:CCACHE_DIR) { $env:CCACHE_DIR } else {
        Join-Path $env:LOCALAPPDATA 'MiezMerker/ccache/esp-idf-6.1' }),
    # Empty means: inherited CCACHE_BASEDIR, else the main checkout that hosts all worktrees.
    [string]$CcacheBaseDir = $env:CCACHE_BASEDIR,
    [Parameter(Position=0, ValueFromRemainingArguments=$true)][string[]]$IdfArguments
)
# Process-local configuration only; the EIM activated terminal is also supported.
$ErrorActionPreference = 'Stop'
# Restore the calling shell too, including on error; no user/machine settings.
$environmentNames = @('PYTHONUTF8', 'IDF_PATH', 'IDF_TOOLS_PATH', 'ESP_IDF_VERSION',
    'IDF_PYTHON_ENV_PATH', 'ESP_ROM_ELF_DIR', 'PATH', 'IDF_CCACHE_ENABLE',
    'CCACHE_DIR', 'CCACHE_MAXSIZE', 'CCACHE_COMPILERCHECK', 'CCACHE_BASEDIR', 'CCACHE_NOHASHDIR')

function Resolve-FileSystemPath([string]$Path, [string]$Name) {
    # .NET's current directory can differ from PowerShell's Set-Location.
    # Resolve non-existing directories against the active PS location.
    $provider = $null
    $drive = $null
    $resolved = $ExecutionContext.SessionState.Path.GetUnresolvedProviderPathFromPSPath(
        $Path, [ref]$provider, [ref]$drive)
    if ($provider.Name -ne 'FileSystem') {
        throw "$Name must refer to a filesystem directory."
    }
    return $resolved
}

function Get-MainCheckoutRoot {
    # This script lives in <checkout>/firmware-esp32/tools. A linked worktree has a
    # .git file ("gitdir: <main>/.git/worktrees/<name>"); map it to the main checkout
    # so every worktree below it shares one ccache base directory. No git required.
    $checkout = (Resolve-Path (Join-Path $PSScriptRoot '../..')).ProviderPath
    $gitFile = Join-Path $checkout '.git'
    if (-not (Test-Path -LiteralPath $gitFile -PathType Leaf)) { return $checkout }
    $line = Get-Content -LiteralPath $gitFile -TotalCount 1
    if ($line -notmatch '^gitdir:\s*(.+?)\s*$') { return $checkout }
    $gitDir = $Matches[1]
    if (-not [IO.Path]::IsPathRooted($gitDir)) { $gitDir = Join-Path $checkout $gitDir }
    $commonDir = Join-Path $gitDir '../..'
    $commonFile = Join-Path $gitDir 'commondir'
    if (Test-Path -LiteralPath $commonFile -PathType Leaf) {
        $common = (Get-Content -LiteralPath $commonFile -TotalCount 1).Trim()
        $commonDir = if ([IO.Path]::IsPathRooted($common)) { $common } else { Join-Path $gitDir $common }
    }
    $commonDir = [IO.Path]::GetFullPath($commonDir)
    # Bare or unusual layouts: keep the conservative per-checkout base directory.
    if ((Split-Path $commonDir -Leaf) -ne '.git' -or -not (Test-Path -LiteralPath $commonDir)) { return $checkout }
    return Split-Path $commonDir -Parent
}
$savedEnvironment = @{}
foreach ($name in $environmentNames) {
    $savedEnvironment[$name] = [Environment]::GetEnvironmentVariable($name, 'Process')
}
$result = 1
try {
    $env:PYTHONUTF8 = '1'
    $env:IDF_PATH = $IdfPath
    $env:IDF_TOOLS_PATH = $ToolsPath
    $env:ESP_IDF_VERSION = '6.1'
    $env:IDF_PYTHON_ENV_PATH = Join-Path $ToolsPath 'python/v6.1/venv'
    $env:ESP_ROM_ELF_DIR = Join-Path $ToolsPath 'esp-rom-elfs/20241011'
    $toolBins = @('cmake/*/bin', 'ninja/*', 'riscv32-esp-elf/*/riscv32-esp-elf/bin',
        'riscv32-esp-elf-gdb/*/riscv32-esp-elf-gdb/bin')
    foreach ($pattern in $toolBins) {
        $toolBin = Get-Item (Join-Path $ToolsPath $pattern) | Sort-Object FullName | Select-Object -Last 1
        $env:PATH = $toolBin.FullName + ';' + $env:PATH
    }
    $python = Join-Path $env:IDF_PYTHON_ENV_PATH 'Scripts/python.exe'
    $env:PATH = (Split-Path $python) + ';' + $env:PATH
    if ($Ccache) {
        $cacheCommand = Get-Command ccache -CommandType Application -ErrorAction SilentlyContinue |
            Select-Object -First 1
        if (-not $cacheCommand) {
            # EIM may already have installed ccache without exporting it to PATH.
            $cacheCommand = Get-Item (Join-Path $ToolsPath 'ccache/*/ccache-*/ccache.exe') `
                -ErrorAction SilentlyContinue | Sort-Object FullName | Select-Object -Last 1
            if (-not $cacheCommand) {
                throw 'Explicit -Ccache requested, but ccache is missing from PATH and EIM tools. Install it manually or omit -Ccache.'
            }
            $env:PATH = $cacheCommand.DirectoryName + ';' + $env:PATH
        }
        $cachePath = Resolve-FileSystemPath $CcacheDir 'CcacheDir'
        $basePath = if ($CcacheBaseDir) { Resolve-FileSystemPath $CcacheBaseDir 'CcacheBaseDir' } else { Get-MainCheckoutRoot }
        $env:IDF_CCACHE_ENABLE = '1'
        $env:CCACHE_DIR = $cachePath
        $env:CCACHE_MAXSIZE = '1G'
        # IDF regenerates picolibc.specs; hash content rather than its fresh mtime.
        $env:CCACHE_COMPILERCHECK = 'content'
        # Build directories and worktrees put absolute paths (-specs, -I .../config,
        # -fmacro-prefix-map) and, with -g, the working directory into every key.
        # Relativize paths below the checkout root and skip the cwd hash so another
        # worktree or build directory with identical inputs can hit. Cost: a cached
        # object's DWARF comp_dir may name the worktree that first compiled it.
        $env:CCACHE_BASEDIR = $basePath
        $env:CCACHE_NOHASHDIR = '1'
    }
    & $python (Join-Path $IdfPath 'tools/idf.py') @IdfArguments
    $result = $LASTEXITCODE
} finally {
    foreach ($name in $environmentNames) {
        if ($null -eq $savedEnvironment[$name]) {
            Remove-Item "Env:$name" -ErrorAction SilentlyContinue
        } else {
            [Environment]::SetEnvironmentVariable($name, $savedEnvironment[$name], 'Process')
        }
    }
}
exit $result
