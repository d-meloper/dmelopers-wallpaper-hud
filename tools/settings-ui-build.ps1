[CmdletBinding()]
param(
    [ValidateSet('Prepare','Bundle')][string]$HudUiMode,
    [string]$HudUiProjectRoot,
    [string]$HudUiNpmCommand
)

. (Join-Path $PSScriptRoot 'hud-build-tools.ps1')

function Enter-HudSettingsUiLock {
    param([string]$UiRoot)
    # The native launcher owns the project mutex. All UI consumers use a
    # separate key for the same node_modules and bundle.
    $mutex=New-HudBuildMutex -ProjectRoot ([IO.Path]::GetFullPath($UiRoot))
    try {
        try { $ownsLock=$mutex.WaitOne(60000) }
        catch [Threading.AbandonedMutexException] { $ownsLock=$true }
        if (-not $ownsLock) { throw 'Another Settings UI build or development server operation is still running.' }
        return $mutex
    } catch {
        $mutex.Dispose()
        throw
    }
}

function Read-HudSettingsDevSession {
    param([string]$ProjectRoot)
    $path=Join-Path $ProjectRoot 'out\settings-dev\session.json'
    if (Test-Path -LiteralPath $path -PathType Leaf) {
        return Get-Content -LiteralPath $path -Raw -Encoding UTF8 | ConvertFrom-Json
    }
}

function Get-HudSettingsProcesses {
    param([string]$Filter)
    if (-not (Get-Command Get-CimInstance -ErrorAction SilentlyContinue)) {
        # MSBuild can inherit a module path from a different PowerShell host.
        Import-Module (Join-Path $PSHOME 'Modules\CimCmdlets\CimCmdlets.psd1')
    }
    Get-CimInstance Win32_Process -Filter $Filter
}
function Get-HudSettingsDevServer {
    param([string]$UiRoot,$Session)
    if (-not $Session -or -not $Session.PSObject.Properties['pid'] -or
        -not $Session.PSObject.Properties['startedUtcTicks']) { return }
    $candidate=Get-Process -Id $Session.pid -ErrorAction SilentlyContinue
    if (-not $candidate -or $candidate.ProcessName -ne 'node' -or
        $candidate.StartTime.ToUniversalTime().Ticks.ToString() -ne $Session.startedUtcTicks) { return }
    $process=Get-HudSettingsProcesses -Filter "ProcessId = $($candidate.Id)"
    $vite=Join-Path $UiRoot 'node_modules\vite\bin\vite.js'
    if ($process -and $process.CommandLine -and
        $process.CommandLine.IndexOf($vite,[StringComparison]::OrdinalIgnoreCase) -ge 0) { return $candidate }
}

function Test-HudSettingsDependenciesInUse {
    param([string]$UiRoot)
    $modules=(Join-Path $UiRoot 'node_modules')+'\'
    $vite=$modules+'vite\bin\vite.js'
    foreach ($process in (Get-HudSettingsProcesses -Filter "Name = 'node.exe' OR Name = 'esbuild.exe'")) {
        if ($process.Name -eq 'esbuild.exe' -and $process.ExecutablePath -and
            $process.ExecutablePath.StartsWith($modules,[StringComparison]::OrdinalIgnoreCase)) { return $true }
        if ($process.Name -eq 'node.exe' -and $process.CommandLine -and
            $process.CommandLine.Replace('/','\').IndexOf($vite,[StringComparison]::OrdinalIgnoreCase) -ge 0) { return $true }
    }
    return $false
}

function Get-HudSettingsUiFileHash {
    param([string]$Path)
    $sha=[Security.Cryptography.SHA256]::Create()
    try {
        $stream=[IO.File]::OpenRead($Path)
        try { return [Convert]::ToBase64String($sha.ComputeHash($stream)) }
        finally { $stream.Dispose() }
    } finally { $sha.Dispose() }
}
function Get-HudSettingsUiInstallKey {
    param([string]$UiRoot,[string]$NpmCommand)
    $node=Get-Item -LiteralPath (Get-Command node.exe -CommandType Application -ErrorAction Stop | Select-Object -First 1).Source
    $npm=Get-Item -LiteralPath $NpmCommand
    $values=@('wallpaper-hud-settings-ci-1',$UiRoot,$node.FullName,$node.VersionInfo.FileVersion,
        $node.Length,$node.LastWriteTimeUtc.Ticks,$npm.FullName,(Get-HudSettingsUiFileHash -Path $npm.FullName))
    foreach ($file in @(
        (Join-Path $UiRoot 'package.json'),
        (Join-Path $UiRoot 'package-lock.json'),
        (Join-Path $UiRoot '.npmrc'),
        (Join-Path $npm.DirectoryName 'node_modules\npm\package.json')
    )) {
        if (Test-Path -LiteralPath $file -PathType Leaf) { $values+=(Get-HudSettingsUiFileHash -Path $file) }
        else { $values+='-' }
    }
    # Keep only the hash. Track settings that can affect the installed tree.
    foreach ($name in @('NODE_ENV','NPM_CONFIG_BIN_LINKS','NPM_CONFIG_CPU','NPM_CONFIG_IGNORE_SCRIPTS',
        'NPM_CONFIG_INCLUDE','NPM_CONFIG_INSTALL_LINKS','NPM_CONFIG_INSTALL_STRATEGY','NPM_CONFIG_LEGACY_PEER_DEPS',
        'NPM_CONFIG_LIBC','NPM_CONFIG_OMIT','NPM_CONFIG_OPTIONAL','NPM_CONFIG_OS','NPM_CONFIG_PRODUCTION',
        'NPM_CONFIG_STRICT_PEER_DEPS','NPM_CONFIG_USERCONFIG')) {
        $values+="$name=$([Environment]::GetEnvironmentVariable($name,'Process'))"
    }
    $sha=[Security.Cryptography.SHA256]::Create()
    try { return [Convert]::ToBase64String($sha.ComputeHash([Text.Encoding]::UTF8.GetBytes(($values -join [char]0)))) }
    finally { $sha.Dispose() }
}

function Get-HudSettingsUiInstalledLockHash {
    param([string]$UiRoot)
    $modules=Join-Path $UiRoot 'node_modules'
    $installedLock=Join-Path $modules '.package-lock.json'
    foreach ($file in @($installedLock,(Join-Path $modules 'vite\bin\vite.js'),(Join-Path $modules '.bin\vite.cmd'))) {
        if (-not (Test-Path -LiteralPath $file -PathType Leaf)) { return }
    }
    $manifest=Get-Content -LiteralPath (Join-Path $UiRoot 'package.json') -Raw -Encoding UTF8 | ConvertFrom-Json
    foreach ($section in @('dependencies','devDependencies')) {
        $packages=$manifest.PSObject.Properties[$section]
        if (-not $packages) { continue }
        foreach ($package in $packages.Value.PSObject.Properties) {
            if (-not (Test-Path -LiteralPath (Join-Path $modules ($package.Name+'/package.json')) -PathType Leaf)) { return }
        }
    }
    return (Get-HudSettingsUiFileHash -Path $installedLock)
}

# Callers hold the UI mutex for installation and their first use of the
# dependencies. A running HMR server is protected by its recorded PID.
function Initialize-HudSettingsUiDependencies {
    param([string]$ProjectRoot,[string]$NpmCommand)
    $ui=[IO.Path]::GetFullPath((Join-Path $ProjectRoot 'ui'))
    $receipt=Join-Path $ui 'node_modules\.wallpaper-hud-ci'
    $installKey=Get-HudSettingsUiInstallKey -UiRoot $ui -NpmCommand $NpmCommand
    $hasReceipt=Test-Path -LiteralPath $receipt -PathType Leaf
    if ($hasReceipt) {
        $installed=Get-HudSettingsUiInstalledLockHash -UiRoot $ui
        if ($installed -and [IO.File]::ReadAllText($receipt) -ceq "$installKey $installed") { return }
    }
    if ((Get-HudSettingsDevServer -UiRoot $ui -Session (Read-HudSettingsDevSession -ProjectRoot $ProjectRoot)) -or
        (Test-HudSettingsDependenciesInUse -UiRoot $ui)) {
        throw 'Settings UI dependencies are in use. Stop the Settings Vite server, then retry. For Studio HMR use tools/run-settings-dev.ps1 -Stop.'
    }
    if ($hasReceipt) { [IO.File]::Delete($receipt) }
    Push-Location -LiteralPath $ui
    try {
        & $NpmCommand ci --no-audit --no-fund
        if ($LASTEXITCODE -ne 0) { throw "Settings UI dependency installation failed (exit code $LASTEXITCODE)." }
    } finally { Pop-Location }
    $installed=Get-HudSettingsUiInstalledLockHash -UiRoot $ui
    if (-not $installed) { throw 'Settings UI dependency installation did not produce the required packages and Vite entry point.' }
    if ($installKey -cne (Get-HudSettingsUiInstallKey -UiRoot $ui -NpmCommand $NpmCommand)) {
        throw 'Settings UI dependency inputs changed during installation. Retry the build.'
    }
    [IO.File]::WriteAllText($receipt,"$installKey $installed")
}

if ($HudUiMode) {
    Set-StrictMode -Version Latest
    $ErrorActionPreference='Stop'
    $ui=[IO.Path]::GetFullPath((Join-Path $HudUiProjectRoot 'ui'))
    $mutex=Enter-HudSettingsUiLock -UiRoot $ui
    try {
        Initialize-HudSettingsUiDependencies -ProjectRoot $HudUiProjectRoot -NpmCommand $HudUiNpmCommand
        if ($HudUiMode -eq 'Bundle') {
            $receipt=Join-Path $HudUiProjectRoot 'out\settings-ui\bundle-complete'
            if (Test-Path -LiteralPath $receipt -PathType Leaf) { [IO.File]::Delete($receipt) }
            Push-Location -LiteralPath $ui
            try {
                & $HudUiNpmCommand run build
                if ($LASTEXITCODE -ne 0) { throw "Settings UI bundling failed (exit code $LASTEXITCODE)." }
            } finally { Pop-Location }
            if (-not (Test-Path -LiteralPath (Join-Path $ui 'dist\index.html') -PathType Leaf)) {
                throw 'Settings UI bundling did not produce dist/index.html.'
            }
            $null=[IO.Directory]::CreateDirectory([IO.Path]::GetDirectoryName($receipt))
            [IO.File]::WriteAllText($receipt,'')
        }
    } finally {
        $mutex.ReleaseMutex()
        $mutex.Dispose()
    }
}
