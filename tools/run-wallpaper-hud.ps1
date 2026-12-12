[CmdletBinding()]
param()

Set-StrictMode -Version Latest
$ErrorActionPreference = 'Stop'
$buildMutex=$null
$ownsBuildMutex=$false

try {
    $projectRoot = [IO.Path]::GetFullPath((Join-Path $PSScriptRoot '..'))
    . (Join-Path $PSScriptRoot 'apply-dev-build.ps1')
    $stateFile = Get-HudStudioLaunchStateFile -ProjectRoot $projectRoot
    $buildMutex=New-HudBuildMutex -ProjectRoot $projectRoot
    try { $ownsBuildMutex=$buildMutex.WaitOne(60000) } catch [Threading.AbandonedMutexException] { $ownsBuildMutex=$true }
    if (-not $ownsBuildMutex) { throw 'Another development build is still running.' }
    $session = Get-HudDevelopmentSession -ProjectRoot $projectRoot -StateFile $stateFile -AllowMissingBuild
    if ($session.Executable) {
        $latest = Get-HudLatestStudioBuild -ProjectRoot $projectRoot -AdditionalCandidates @($session.Executable)
        $running = if ($session.Process) { Get-HudStudioBuildIdentity -Path $session.Process.Path }
        if ($running -and $running.Sha256 -eq $latest.Sha256) {
            Write-Host "DMeloper's Wallpaper HUD Studio $($latest.BuildId) is already running (PID $($session.Process.Id))."
        } else {
            Write-Host "Launching Studio $($latest.BuildId): $($latest.Path)"
            Publish-ProbeDevelopment -ProjectRoot $projectRoot -Candidate $latest.Path -ExpectedSha256 $latest.Sha256 -StateFile $stateFile
        }
    }
    else {
        Write-Host 'No existing build was found. Building DMeloper''s Wallpaper HUD for the first launch...'
        $buildMutex.ReleaseMutex()
        $ownsBuildMutex=$false
        & (Join-Path $PSScriptRoot 'run-image-probe.ps1')
        exit $LASTEXITCODE
    }
    exit 0
}
catch {
    Write-Host "`n$($_.Exception.Message)" -ForegroundColor Red
    exit 1
} finally {
    if ($ownsBuildMutex) { $buildMutex.ReleaseMutex() }
    if ($buildMutex) { $buildMutex.Dispose() }
}
