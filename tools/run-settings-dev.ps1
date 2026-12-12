[CmdletBinding()]
param([switch]$Stop,[switch]$Status,[switch]$UseCurrentBuild)

Set-StrictMode -Version Latest
$ErrorActionPreference = 'Stop'
. (Join-Path $PSScriptRoot 'settings-ui-build.ps1')
. (Join-Path $PSScriptRoot 'apply-dev-build.ps1')

function Write-HudSettingsDevSession {
    param([string]$Path,[System.Collections.IDictionary]$Session)
    $temporary=$Path+'.'+[Guid]::NewGuid().ToString('N')+'.tmp'
    try {
        [IO.File]::WriteAllText($temporary,($Session | ConvertTo-Json),[Text.UTF8Encoding]::new($false))
        if (Test-Path -LiteralPath $Path -PathType Leaf) { [IO.File]::Replace($temporary,$Path,[NullString]::Value) }
        else { [IO.File]::Move($temporary,$Path) }
    } finally {
        if (Test-Path -LiteralPath $temporary -PathType Leaf) { [IO.File]::Delete($temporary) }
    }
}

function Test-HudSettingsStudioIdentity {
    param($StudioId,$StartedUtcTicks)
    return ($StudioId -is [int] -or $StudioId -is [long]) -and
        $StudioId -gt 0 -and $StudioId -le [int]::MaxValue -and
        $StartedUtcTicks -is [string] -and $StartedUtcTicks -cmatch '^[1-9][0-9]{0,18}$' -and
        [long]::TryParse($StartedUtcTicks,[ref]$null) -and [long]$StartedUtcTicks -le [datetime]::MaxValue.Ticks
}

function Read-HudSettingsStudioLaunch {
    param($Session)
    try {
        $active=Get-Content -LiteralPath $Session.ManifestPath -Raw -Encoding UTF8 | ConvertFrom-Json
        if (-not (Test-HudSettingsStudioIdentity -StudioId $active.pid -StartedUtcTicks $active.startedUtcTicks) -or
            $active.stateFile -isnot [string] -or
            -not [string]::Equals($active.stateFile,$Session.StateFile,[StringComparison]::OrdinalIgnoreCase)) { return }
        $run=Get-HudDevelopmentStagedRunDirectory -Session $Session -Executable $active.executable
        if (-not $run) { return }
        return [pscustomobject]@{
            StudioId=$active.pid;StartedUtcTicks=$active.startedUtcTicks;Executable=[IO.Path]::GetFullPath($active.executable);
            RunDirectory=$run;RestartNonce=$(if ($active.PSObject.Properties['settingsRestartNonce']) { $active.settingsRestartNonce })
        }
    } catch { return }
}

function Get-HudSettingsLiveStudio {
    param([int]$StudioId,[string]$StartedUtcTicks,[string]$Executable)
    try {
        $process=Get-Process -Id $StudioId -ErrorAction SilentlyContinue
        if ($process -and -not $process.HasExited -and $process.ProcessName -eq 'WallpaperHUDStudio' -and $process.Path -and
            [string]::Equals([IO.Path]::GetFullPath($process.Path),$Executable,[StringComparison]::OrdinalIgnoreCase) -and
            $process.StartTime.ToUniversalTime().Ticks.ToString([Globalization.CultureInfo]::InvariantCulture) -ceq $StartedUtcTicks) {
            return $process
        }
    } catch { return }
}

function Get-HudSettingsStudio {
    param($Launch,$Session)
    if (-not $Launch) { return }
    $studioId=$Launch.StudioId
    $startedUtcTicks=$Launch.StartedUtcTicks
    if (-not $Launch.RestartNonce) {
        if (Get-HudSettingsLiveStudio -StudioId $studioId -StartedUtcTicks $startedUtcTicks -Executable $Launch.Executable) {
            return [pscustomobject]@{Id=$studioId;Restarted=$false}
        }
        return
    }
    if ($Launch.RestartNonce -isnot [string] -or $Launch.RestartNonce -cnotmatch '^[0-9a-f]{32}$') { return }
    $directory=Join-Path $Launch.RunDirectory "settings-hmr-$($Launch.RestartNonce)"
    $entry=Get-Item -LiteralPath $directory -Force -ErrorAction SilentlyContinue
    if (-not $entry -or -not $entry.PSIsContainer -or ($entry.Attributes -band [IO.FileAttributes]::ReparsePoint)) { return }

    # Follow the launcher-owned identity through any tray restarts that occurred
    # between calls to this script. A process is eligible only at a linked endpoint.
    $restarted=$false
    $seen=[Collections.Generic.HashSet[string]]::new()
    while ($seen.Add("$studioId-$startedUtcTicks")) {
        $receiptPath=Join-Path $directory "restart-$studioId-$startedUtcTicks.json"
        $receiptFile=Get-Item -LiteralPath $receiptPath -Force -ErrorAction SilentlyContinue
        if (-not $receiptFile) {
            if (Get-HudSettingsLiveStudio -StudioId $studioId -StartedUtcTicks $startedUtcTicks -Executable $Launch.Executable) {
                return [pscustomobject]@{Id=$studioId;Restarted=$restarted}
            }
            # The old process may have published the receipt just before exiting.
            $receiptFile=Get-Item -LiteralPath $receiptPath -Force -ErrorAction SilentlyContinue
            if (-not $receiptFile) { return }
        }
        if ($receiptFile.PSIsContainer -or ($receiptFile.Attributes -band [IO.FileAttributes]::ReparsePoint)) { return }
        try {
            $receipt=Get-Content -LiteralPath $receiptPath -Raw -Encoding UTF8 | ConvertFrom-Json
            if ($receipt.schemaVersion -ne 1 -or $receipt.nonce -cne $Launch.RestartNonce -or
                -not (Test-HudSettingsStudioIdentity -StudioId $receipt.fromPid -StartedUtcTicks $receipt.fromStartedUtcTicks) -or
                -not (Test-HudSettingsStudioIdentity -StudioId $receipt.pid -StartedUtcTicks $receipt.startedUtcTicks) -or
                $receipt.fromPid -ne $studioId -or $receipt.fromStartedUtcTicks -cne $startedUtcTicks -or
                $receipt.executable -isnot [string] -or
                -not [string]::Equals($receipt.executable,$Launch.Executable,[StringComparison]::OrdinalIgnoreCase) -or
                $receipt.stateFile -isnot [string] -or
                -not [string]::Equals($receipt.stateFile,$Session.StateFile,[StringComparison]::OrdinalIgnoreCase)) { return }
            $studioId=$receipt.pid
            $startedUtcTicks=$receipt.startedUtcTicks
            $restarted=$true
        } catch { return }
    }
}

$taskProject = [IO.Path]::GetFullPath((Join-Path $PSScriptRoot '..'))
$taskUi = Join-Path $taskProject 'ui'
$taskSessionRoot = Join-Path $taskProject 'out\settings-dev'
$taskSessionFile = Join-Path $taskSessionRoot 'session.json'
$taskVite = Join-Path $taskUi 'node_modules\vite\bin\vite.js'
$taskUrl = 'http://127.0.0.1:5173/'
if (([int][bool]$Stop + [int][bool]$Status + [int][bool]$UseCurrentBuild) -gt 1) {
    throw 'Choose only one of -Stop, -Status, or -UseCurrentBuild.'
}

# Hold the shared UI lock until the new server has a recorded identity. A
# concurrent install must not get between dependency validation and launch.
$taskUiLock=if (-not $Status) { Enter-HudSettingsUiLock -UiRoot $taskUi }
try {
    $taskSaved=Read-HudSettingsDevSession -ProjectRoot $taskProject
    $taskServer=Get-HudSettingsDevServer -UiRoot $taskUi -Session $taskSaved
    if ($Stop) {
        if ($taskServer) {
            Stop-Process -Id $taskServer.Id
            if (-not $taskServer.WaitForExit(10000)) { throw 'The Settings Vite server has not exited.' }
            Write-Host 'Settings Vite server stopped. The HUD was preserved.'
        }
        if (Test-Path -LiteralPath $taskSessionFile -PathType Leaf) { [IO.File]::Delete($taskSessionFile) }
        return
    }
    $taskStateFile=Get-HudStudioLaunchStateFile -ProjectRoot $taskProject
    $taskLaunchSession=Get-HudDevelopmentSessionPaths -ProjectRoot $taskProject -StateFile $taskStateFile
    $taskStudio=$null
    if ($taskServer -and $taskSaved.PSObject.Properties['studioPid'] -and
        $taskSaved.PSObject.Properties['studioStartedUtcTicks'] -and $taskSaved.PSObject.Properties['url'] -and
        $taskSaved.PSObject.Properties['project'] -and $taskSaved.url -ceq $taskUrl -and
        [string]::Equals($taskSaved.project,$taskProject,[StringComparison]::OrdinalIgnoreCase)) {
        $taskLaunch=Read-HudSettingsStudioLaunch -Session $taskLaunchSession
        $taskSavedNonce=if ($taskSaved.PSObject.Properties['studioRestartNonce']) { $taskSaved.studioRestartNonce }
        if ($taskLaunch -and $taskLaunch.StudioId -eq $taskSaved.studioPid -and
            $taskLaunch.StartedUtcTicks -ceq $taskSaved.studioStartedUtcTicks -and $taskLaunch.RestartNonce -ceq $taskSavedNonce) {
            $taskStudio=Get-HudSettingsStudio -Launch $taskLaunch -Session $taskLaunchSession
        }
    }
    if ($Status) {
        Write-Host $(if ($taskServer) { "Settings Vite server running (PID $($taskServer.Id))." } else { 'Settings Vite server is not running.' })
        if (-not $taskStudio) { Write-Host 'No Studio HMR session is recorded.' }
        elseif ($taskStudio.Restarted) { Write-Host "A Studio restart is using the existing HMR launch (PID $($taskStudio.Id))." }
        else { Write-Host "Studio is attached to HMR (PID $($taskStudio.Id))." }
        return
    }
    if (-not $taskServer) {
        $taskListener = [Net.Sockets.TcpClient]::new()
        try { $taskListener.Connect('127.0.0.1',5173); $taskPortTaken=$true } catch { $taskPortTaken=$false } finally { $taskListener.Dispose() }
        if ($taskPortTaken) { throw 'Port 5173 is already used by another server. Existing processes were preserved.' }
    }
    $taskNpm=(Get-Command npm.cmd -CommandType Application -ErrorAction Stop).Source
    Initialize-HudSettingsUiDependencies -ProjectRoot $taskProject -NpmCommand $taskNpm
    if ($taskServer -and $taskStudio) {
        if ($taskStudio.Restarted) { Write-Host "The existing Settings HMR launch is preserved after the Studio restart (PID $($taskStudio.Id))." }
        else { Write-Host "Settings HMR is already active (Studio PID $($taskStudio.Id)). Edit ui/src to see changes without rebuilding." }
        return
    }
    if (-not $taskServer) {
        New-Item -ItemType Directory -Path $taskSessionRoot -Force | Out-Null
        $taskNode=(Get-Command node.exe -ErrorAction Stop).Source
        $taskServer=Start-Process -FilePath $taskNode -ArgumentList @(('"'+$taskVite+'"'),'--host','127.0.0.1','--port','5173','--strictPort') `
            -WorkingDirectory $taskUi -WindowStyle Hidden -PassThru `
            -RedirectStandardOutput (Join-Path $taskSessionRoot 'vite.log') -RedirectStandardError (Join-Path $taskSessionRoot 'vite-error.log')
        try {
            Write-HudSettingsDevSession -Path $taskSessionFile -Session ([ordered]@{
                pid=$taskServer.Id;startedUtcTicks=$taskServer.StartTime.ToUniversalTime().Ticks.ToString();project=$taskProject;url=$taskUrl})
        } catch {
            # This is the child started under this lock, before any caller
            # could have observed it as a managed server.
            if (-not $taskServer.HasExited) {
                $taskServer.Kill()
                $null=$taskServer.WaitForExit(10000)
            }
            throw
        }
        $taskWatch=[Diagnostics.Stopwatch]::StartNew()
        do {
            if ($taskServer.HasExited) { throw 'Settings Vite server exited. Read out/settings-dev/vite-error.log.' }
            $taskConnection=[Net.Sockets.TcpClient]::new()
            try { $taskConnection.Connect('127.0.0.1',5173); $taskReady=$true } catch { $taskReady=$false } finally { $taskConnection.Dispose() }
            if ($taskReady) { break }
            Start-Sleep -Milliseconds 100
        } while ($taskWatch.Elapsed.TotalSeconds -lt 20)
        if (-not $taskReady) { throw 'Settings Vite server is still starting. Read out/settings-dev/vite.log.' }
    }
    $taskServerId=$taskServer.Id
    $taskServerStartedUtcTicks=$taskServer.StartTime.ToUniversalTime().Ticks.ToString()
} finally {
    if ($taskUiLock) {
        $taskUiLock.ReleaseMutex()
        $taskUiLock.Dispose()
    }
}

# The launcher can now build using this same UI lock. Only it and its
# replacement HUD inherit the opt-in development URL.
$taskPreviousUrl=[Environment]::GetEnvironmentVariable('DMH_SETTINGS_DEV_URL','Process')
$taskPreviousNonce=[Environment]::GetEnvironmentVariable('DMH_SETTINGS_RESTART_NONCE','Process')
$taskNonce=[Guid]::NewGuid().ToString('N')
try {
    [Environment]::SetEnvironmentVariable('DMH_SETTINGS_DEV_URL',$taskUrl,'Process')
    [Environment]::SetEnvironmentVariable('DMH_SETTINGS_RESTART_NONCE',$taskNonce,'Process')
    $taskLauncherArguments=@('-NoProfile','-ExecutionPolicy','Bypass','-File',(Join-Path $PSScriptRoot 'run-image-probe.ps1'))
    if ($UseCurrentBuild) { $taskLauncherArguments+='-LaunchOnly' }
    if ($taskStateFile) { $taskLauncherArguments+=@('-StateFile',$taskStateFile) }
    & powershell.exe @taskLauncherArguments
    if ($LASTEXITCODE -ne 0) { throw 'HUD update was not applied. Its existing process was preserved.' }
    $taskLaunch=Read-HudSettingsStudioLaunch -Session $taskLaunchSession
    if (-not $taskLaunch -or $taskLaunch.RestartNonce -cne $taskNonce -or
        -not (Get-HudSettingsStudio -Launch $taskLaunch -Session $taskLaunchSession)) {
        throw 'The selected Studio HMR launch could not be verified. No attachment was recorded.'
    }
    $taskUiLock=Enter-HudSettingsUiLock -UiRoot $taskUi
    try {
        $taskSaved=Read-HudSettingsDevSession -ProjectRoot $taskProject
        $taskServer=Get-HudSettingsDevServer -UiRoot $taskUi -Session $taskSaved
        if (-not $taskServer -or $taskServer.Id -ne $taskServerId -or $taskSaved.startedUtcTicks -ne $taskServerStartedUtcTicks) {
            throw 'The Settings Vite server changed during Studio launch. Run the Settings HMR launcher again to attach it.'
        }
        Write-HudSettingsDevSession -Path $taskSessionFile -Session ([ordered]@{
            pid=$taskServerId;startedUtcTicks=$taskServerStartedUtcTicks;project=$taskProject;url=$taskUrl;
            studioPid=$taskLaunch.StudioId;studioStartedUtcTicks=$taskLaunch.StartedUtcTicks;studioRestartNonce=$taskNonce})
    } finally {
        $taskUiLock.ReleaseMutex()
        $taskUiLock.Dispose()
    }
    Write-Host "Settings HMR: $taskUrl"
    Write-Host 'Edit ui/src; the native settings window reloads through Vite. Native actions use the current development scene.'
} finally {
    [Environment]::SetEnvironmentVariable('DMH_SETTINGS_DEV_URL',$taskPreviousUrl,'Process')
    [Environment]::SetEnvironmentVariable('DMH_SETTINGS_RESTART_NONCE',$taskPreviousNonce,'Process')
}
