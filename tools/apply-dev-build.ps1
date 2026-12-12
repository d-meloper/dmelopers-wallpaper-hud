Set-StrictMode -Version Latest
. (Join-Path $PSScriptRoot 'runtime-prerequisites.ps1')
. (Join-Path $PSScriptRoot 'studio-build.ps1')
. (Join-Path $PSScriptRoot 'asset-resource-tools.ps1')
. (Join-Path $PSScriptRoot 'hud-build-tools.ps1')

function Get-HudStudioLaunchStateFile {
    param([string]$ProjectRoot,[string]$StateFile)
    if (-not $StateFile) {
        $selection=Join-Path $ProjectRoot '.cache\studio-launch-state-file.txt'
        if (-not (Test-Path -LiteralPath $selection)) { return '' }
        $StateFile=(Get-Content -LiteralPath $selection -Raw -Encoding UTF8).Trim()
        if (-not $StateFile) { throw 'The Studio launch profile selection is empty.' }
        if (-not [IO.Path]::IsPathRooted($StateFile)) { $StateFile=Join-Path $ProjectRoot $StateFile }
    }
    $path=[IO.Path]::GetFullPath($StateFile)
    $userRoot=[IO.Path]::GetFullPath((Join-Path $env:LOCALAPPDATA 'DMeloper\WallpaperHUD\dev'))
    if ([string]::Equals([IO.Path]::GetDirectoryName($path),$userRoot,[StringComparison]::OrdinalIgnoreCase)) {
        throw 'Studio cannot use the user HUD profile as a -StateFile fixture.'
    }
    return $path
}

function Initialize-HudDevControl {
    if ('HudDevControlV2' -as [type]) { return }
    $helperSource=Join-Path $PSScriptRoot 'DevControl.cs'
    if ($PSVersionTable.PSVersion.Major -ge 6) {
        Add-Type -LiteralPath $helperSource
        return
    }
    # Windows PowerShell's CodeDOM output can fail under Unicode TEMP paths.
    # The installed compiler accepts the same source with relative Windows args.
    $helperCompiler=Join-Path ([Runtime.InteropServices.RuntimeEnvironment]::GetRuntimeDirectory()) 'csc.exe'
    $helperRoot=Join-Path ([IO.Path]::GetTempPath()) ('hud-dev-'+[Guid]::NewGuid().ToString('N'))
    $helperProcess=$null
    $null=[IO.Directory]::CreateDirectory($helperRoot)
    try {
        [IO.File]::Copy($helperSource,(Join-Path $helperRoot 'DevControl.cs'))
        $helperStart=[Diagnostics.ProcessStartInfo]::new()
        $helperStart.FileName=$helperCompiler
        $helperStart.Arguments='/nologo /target:library /out:HudDevControlV2.dll DevControl.cs'
        $helperStart.WorkingDirectory=$helperRoot
        $helperStart.UseShellExecute=$false
        $helperStart.CreateNoWindow=$true
        $helperStart.RedirectStandardOutput=$true
        $helperStart.RedirectStandardError=$true
        $helperProcess=[Diagnostics.Process]::Start($helperStart)
        $helperOutput=$helperProcess.StandardOutput.ReadToEndAsync()
        $helperError=$helperProcess.StandardError.ReadToEndAsync()
        $helperProcess.WaitForExit()
        $helperMessages=$helperOutput.GetAwaiter().GetResult()+$helperError.GetAwaiter().GetResult()
        if ($helperProcess.ExitCode -ne 0) { throw "DevControl compiler failed: $helperMessages" }
        $null=[Reflection.Assembly]::Load([IO.File]::ReadAllBytes((Join-Path $helperRoot 'HudDevControlV2.dll')))
    } finally {
        if ($helperProcess) { $helperProcess.Dispose() }
        foreach ($helperName in @('DevControl.cs','HudDevControlV2.dll')) {
            Remove-Item -LiteralPath (Join-Path $helperRoot $helperName) -Force -ErrorAction SilentlyContinue
        }
        try { [IO.Directory]::Delete($helperRoot) } catch {}
    }
}

function Get-HudDevelopmentSessionPaths {
    param([string]$ProjectRoot,[string]$StateFile)
    $sessionKey='default'
    if ($StateFile) {
        $StateFile=[IO.Path]::GetFullPath($StateFile)
        $hasher=[Security.Cryptography.SHA256]::Create()
        try { $sessionKey=([BitConverter]::ToString($hasher.ComputeHash([Text.Encoding]::UTF8.GetBytes($StateFile.ToLowerInvariant())))).Replace('-','').Substring(0,16) }
        finally { $hasher.Dispose() }
    }
    $sessionRoot=Join-Path $ProjectRoot "out\dev-live\sessions\$sessionKey"
    return [pscustomobject]@{ProjectRoot=$ProjectRoot;StateFile=$StateFile;SessionRoot=$sessionRoot;
        RunsRoot=(Join-Path $sessionRoot 'runs');ManifestPath=(Join-Path $sessionRoot 'active.json')}
}

function Get-HudDevelopmentStagedRunDirectory {
    param($Session,[string]$Executable)
    if (-not $Executable -or -not [IO.Path]::IsPathRooted($Executable)) { return }
    $path=[IO.Path]::GetFullPath($Executable)
    $run=[IO.Path]::GetDirectoryName($path)
    if ([string]::Equals([IO.Path]::GetFileName($path),'WallpaperHUDStudio.exe',[StringComparison]::OrdinalIgnoreCase) -and
        [string]::Equals([IO.Path]::GetDirectoryName($run),$Session.RunsRoot,[StringComparison]::OrdinalIgnoreCase)) {
        return $run
    }
}

function Get-HudDevelopmentSession {
    param([string]$ProjectRoot,[string]$StateFile,[switch]$AllowMissingBuild)
    Assert-HudRuntimePrerequisites -ProjectRoot $ProjectRoot
    Initialize-HudDevControl
    $paths=Get-HudDevelopmentSessionPaths -ProjectRoot $ProjectRoot -StateFile $StateFile
    $StateFile=$paths.StateFile
    $runPrefix=[IO.Path]::GetFullPath($paths.RunsRoot).TrimEnd('\')+'\'
    $normalExes=@((Join-Path $ProjectRoot 'out\image-probe\Release\WallpaperHUDStudio.exe'),
        (Join-Path $ProjectRoot 'out\dev-live\build\Release\WallpaperHUDStudio.exe'))
    $running=@(Get-Process -Name WallpaperHUDStudio -ErrorAction SilentlyContinue | Where-Object {
        if (-not $_.Path) { return $false }
        $path=[IO.Path]::GetFullPath($_.Path)
        $command=(Get-CimInstance Win32_Process -Filter "ProcessId = $($_.Id)").CommandLine
        $owned=$path.StartsWith($runPrefix,[StringComparison]::OrdinalIgnoreCase) -or
            (-not $StateFile -and @($normalExes | Where-Object { [string]::Equals($path,$_,[StringComparison]::OrdinalIgnoreCase) }).Count -gt 0)
        if (-not $owned) { return $false }
        return $command -notmatch '--(command-file|smoke-|drag-monitor)' -and
            ($path.StartsWith($runPrefix,[StringComparison]::OrdinalIgnoreCase) -or $command -notmatch '--probe-state-file')
    })
    if ($running.Count -gt 1) { throw 'Multiple development HUD instances found. No process was closed.' }
    $process=if ($running.Count) {$running[0]} else {$null}
    $manifestPath=$paths.ManifestPath
    $executable=if ($process) {$process.Path} else {$null}
    if (-not $executable -and (Test-Path -LiteralPath $manifestPath)) {
        $active=Get-Content -LiteralPath $manifestPath -Raw -Encoding UTF8 | ConvertFrom-Json
        if ($active.executable.StartsWith($runPrefix,[StringComparison]::OrdinalIgnoreCase) -and
            [string]::Equals([IO.Path]::GetFileName($active.executable),'WallpaperHUDStudio.exe',[StringComparison]::OrdinalIgnoreCase) -and
            (Test-Path -LiteralPath $active.executable -PathType Leaf)) { $executable=$active.executable }
    }
    if (-not $executable) {
        $latest=Get-HudLatestStudioBuild -ProjectRoot $ProjectRoot -AllowMissing:$AllowMissingBuild
        if ($latest) { $executable=$latest.Path }
    }
    return [pscustomobject]@{ProjectRoot=$ProjectRoot;StateFile=$StateFile;SessionRoot=$paths.SessionRoot;RunsRoot=$paths.RunsRoot;
        ManifestPath=$manifestPath;Process=$process;Executable=$executable}
}

function Stop-HudDevelopmentSession {
    param($Session)
    if (-not $Session.Process) { return }
    $process=$Session.Process
    $null=$process.Handle
    $window=[HudDevControlV2]::Controls($process.Id)
    if (-not [HudDevControlV2]::RequestShutdown($window)) { throw 'Studio did not accept the shutdown request. Close an active dialog before retrying. The process was preserved.' }
    if (-not $process.WaitForExit(30000)) { throw 'HUD has not finished saving and closing. No command or replacement was started.' }
    if ($process.ExitCode -ne 0) { throw "HUD did not close normally (exit code $($process.ExitCode))." }
}

function Start-HudDevelopmentSession {
    param($Session,[string]$Executable,[switch]$AttachSettingsHmr)
    $arguments=@('--image-probe')
    if ($Session.StateFile) { $arguments+=@('--probe-state-file',('"'+$Session.StateFile+'"')) }
    $nonce=[Environment]::GetEnvironmentVariable('DMH_SETTINGS_RESTART_NONCE','Process')
    $restartDirectory=$null
    if ($AttachSettingsHmr -and $nonce -cmatch '^[0-9a-f]{32}$' -and
        [Environment]::GetEnvironmentVariable('DMH_SETTINGS_DEV_URL','Process') -ceq 'http://127.0.0.1:5173/') {
        $run=Get-HudDevelopmentStagedRunDirectory -Session $Session -Executable $Executable
        if (-not $run) { throw 'The Settings HMR restart record requires this session''s staged Studio executable.' }
        $restartDirectory=[IO.Path]::Combine($run,"settings-hmr-$nonce")
        $null=New-Item -ItemType Directory -Path $restartDirectory
    }
    $previousRestartDirectory=[Environment]::GetEnvironmentVariable('DMH_SETTINGS_RESTART_DIR','Process')
    try {
        [Environment]::SetEnvironmentVariable('DMH_SETTINGS_RESTART_DIR',$restartDirectory,'Process')
        $process=Start-Process -FilePath $Executable -ArgumentList $arguments -WorkingDirectory $Session.ProjectRoot -WindowStyle Hidden -PassThru
    } finally {
        [Environment]::SetEnvironmentVariable('DMH_SETTINGS_RESTART_DIR',$previousRestartDirectory,'Process')
    }
    $startedUtcTicks=$process.StartTime.ToUniversalTime().Ticks.ToString([Globalization.CultureInfo]::InvariantCulture)
    $watch=[Diagnostics.Stopwatch]::StartNew()
    $ready=$false
    do {
        if ($process.HasExited) { throw "HUD exited during startup (code $($process.ExitCode))." }
        $window=[HudDevControlV2]::Controls($process.Id)
        if ([HudDevControlV2]::Ready($window)) { $ready=$true; break }
        Start-Sleep -Milliseconds 100
    } while ($watch.Elapsed.TotalSeconds -lt 60)
    if (-not $ready) { throw 'HUD is still starting. Its process was preserved.' }
    $null=New-Item -ItemType Directory -Path $Session.SessionRoot -Force
    $manifest=@{pid=$process.Id;startedUtcTicks=$startedUtcTicks;executable=$Executable;stateFile=$Session.StateFile}
    if ($restartDirectory) { $manifest.settingsRestartNonce=$nonce }
    $temporary=$Session.ManifestPath+'.tmp'
    $manifest | ConvertTo-Json | Set-Content -LiteralPath $temporary -Encoding UTF8
    if (Test-Path -LiteralPath $Session.ManifestPath) { [IO.File]::Replace($temporary,$Session.ManifestPath,[NullString]::Value) }
    else { [IO.File]::Move($temporary,$Session.ManifestPath) }
    return $process
}

function Get-HudDevelopmentFileSha256 {
    param([string]$Path)
    $sha=[Security.Cryptography.SHA256]::Create()
    try {
        $stream=[IO.File]::OpenRead($Path)
        try { return ([BitConverter]::ToString($sha.ComputeHash($stream))).Replace('-','').ToLowerInvariant() }
        finally { $stream.Dispose() }
    } finally { $sha.Dispose() }
}

function Copy-HudDevelopmentBuild {
    param([Parameter(Mandatory=$true)]$Session,[Parameter(Mandatory=$true)][string]$Candidate,[string]$ExpectedSha256)
    if (-not $ExpectedSha256) { $ExpectedSha256=(Get-HudDevelopmentFileSha256 -Path $Candidate) }
    if ($ExpectedSha256 -notmatch '^[0-9a-fA-F]{64}$') { throw 'The Studio candidate SHA-256 is invalid.' }
    $runRoot=Join-Path $Session.RunsRoot ('run-'+[DateTime]::UtcNow.Ticks+'-'+[Guid]::NewGuid().ToString('N').Substring(0,8))
    $null=New-Item -ItemType Directory -Path $runRoot -Force
    $nextExecutable=Join-Path $runRoot 'WallpaperHUDStudio.exe'
    Copy-Item -LiteralPath $Candidate -Destination $nextExecutable
    if ((Get-HudDevelopmentFileSha256 -Path $nextExecutable) -ne $ExpectedSha256) {
        throw 'The Studio build changed while it was copied. The existing process was preserved; select the build again.'
    }
    return $nextExecutable
}

function Publish-ProbeDevelopment {
    param([string]$ProjectRoot,[string]$Candidate,[string]$ExpectedSha256,[string]$StateFile,[switch]$Hidden,
        $AssetResourcePreparation)
    $session=Get-HudDevelopmentSession -ProjectRoot $ProjectRoot -StateFile $StateFile
    $nextExecutable=Copy-HudDevelopmentBuild -Session $session -Candidate $Candidate -ExpectedSha256 $ExpectedSha256
    $initialStudio=-not $StateFile -and -not (Test-Path -LiteralPath (Join-Path $env:LOCALAPPDATA 'DMeloper\WallpaperHUD\dev\studio') -PathType Container)
    $refreshResources=$AssetResourcePreparation -and -not (Test-HudAssetResourcesApplied -ProjectRoot $ProjectRoot -StateFile $StateFile -Preparation $AssetResourcePreparation)
    # Studio imports the updated sources when it initializes its own profile.
    if ($refreshResources -and $initialStudio) {
        Complete-HudAssetResourceRefresh -ProjectRoot $ProjectRoot -Executable $nextExecutable -Preparation $AssetResourcePreparation -SourceOnly
    }
    Stop-HudDevelopmentSession $session
    try {
        if ($refreshResources -and -not $initialStudio) {
            Complete-HudAssetResourceRefresh -ProjectRoot $ProjectRoot -Executable $nextExecutable -Preparation $AssetResourcePreparation -StateFile $StateFile
        }
        $next=Start-HudDevelopmentSession $session $nextExecutable -AttachSettingsHmr
        Write-Host "Development HUD restarted (PID $($next.Id)). Saved scene loaded."
    } catch {
        $failure=$_
        if ($session.Process) {
            # Failed resource commits roll back natively. Reopen the prior build
            # only if startup has not already left a new Studio process running.
            try {
                $remaining=Get-HudDevelopmentSession -ProjectRoot $ProjectRoot -StateFile $StateFile
                if (-not $remaining.Process) {
                    $previous=Start-HudDevelopmentSession $session $session.Executable
                    Write-Host "Previous Studio restored (PID $($previous.Id))."
                }
            } catch { Write-Warning "Studio could not be reopened automatically: $($_.Exception.Message)" }
        }
        throw $failure
    }
}
