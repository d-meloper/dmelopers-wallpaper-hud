[CmdletBinding()]
param(
    [string]$Asset,
    [string]$StateFile,
    [switch]$SourceOnly,
    [switch]$Hidden
)

Set-StrictMode -Version Latest
$ErrorActionPreference='Stop'
. (Join-Path $PSScriptRoot 'apply-dev-build.ps1')
$projectRoot=[IO.Path]::GetFullPath((Join-Path $PSScriptRoot '..'))
if ($Asset -and $Asset -notmatch '^[a-z0-9]+(?:-[a-z0-9]+)*$') { throw '-Asset must be an asset folder slug such as sponge-hud.' }
if ($StateFile) {
    $userRoot=[IO.Path]::GetFullPath((Join-Path $env:LOCALAPPDATA 'DMeloper\WallpaperHUD\dev'))
    if ([string]::Equals($userRoot,[IO.Path]::GetDirectoryName([IO.Path]::GetFullPath($StateFile)),[StringComparison]::OrdinalIgnoreCase)) {
        throw 'The resource launcher cannot operate on the user HUD profile.'
    }
}
$hasher=[Security.Cryptography.SHA256]::Create()
try { $lockKey=([BitConverter]::ToString($hasher.ComputeHash([Text.Encoding]::UTF8.GetBytes($projectRoot.ToLowerInvariant())))).Replace('-','') }
finally { $hasher.Dispose() }
$buildMutex=[Threading.Mutex]::new($false,('Local\WallpaperHUD.Build.'+$lockKey))
$ownsBuildMutex=$false
try {
    try { $ownsBuildMutex=$buildMutex.WaitOne(60000) } catch [Threading.AbandonedMutexException] { $ownsBuildMutex=$true }
    if (-not $ownsBuildMutex) { throw 'Another development build or resource refresh is still running.' }
    $session=Get-HudDevelopmentSession -ProjectRoot $projectRoot -StateFile $StateFile
    $latest=Get-HudLatestStudioBuild -ProjectRoot $projectRoot -AdditionalCandidates @($session.Executable)
    $prepared=Get-HudPreparedAssetResources -ProjectRoot $projectRoot -Executable $latest.Path -Asset $Asset
    if ($SourceOnly) {
        if ($prepared.Changed) {
            Complete-HudAssetResourceRefresh -ProjectRoot $projectRoot -Executable $latest.Path -Preparation $prepared -SourceOnly
            Write-Host 'Asset resource sources updated. Studio was left running.'
        } else { Write-Host 'Asset resource sources are unchanged. No save or restart was needed.' }
        return
    }
    if (Test-HudAssetResourcesApplied -ProjectRoot $projectRoot -StateFile $StateFile -Preparation $prepared) {
        Write-Host 'Asset resources are unchanged. No save or restart was needed.'
        return
    }
    Publish-ProbeDevelopment -ProjectRoot $projectRoot -Candidate $latest.Path -ExpectedSha256 $latest.Sha256 -StateFile $StateFile -Hidden:$Hidden -AssetResourcePreparation $prepared
} finally {
    if ($ownsBuildMutex) { $buildMutex.ReleaseMutex() }
    $buildMutex.Dispose()
}
