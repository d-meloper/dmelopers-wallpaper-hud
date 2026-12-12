[CmdletBinding()]
param(
    [Parameter(Mandatory=$true)][string[]]$Images,
    [switch]$SkipBuild,
    [string]$ProbeExecutable
)
Set-StrictMode -Version Latest
$ErrorActionPreference='Stop'
if ($Images.Count -ne 2) { throw 'Provide exactly two original GIF paths.' }
$projectRoot=[IO.Path]::GetFullPath((Join-Path $PSScriptRoot '..'))
if (-not $SkipBuild) {
    & powershell.exe -NoProfile -ExecutionPolicy Bypass -File (Join-Path $PSScriptRoot 'run-image-probe.ps1') -BuildOnly -Verify
    if ($LASTEXITCODE -ne 0) { throw 'Build failed.' }
}
$probeExe=if ($ProbeExecutable) {[IO.Path]::GetFullPath($ProbeExecutable)} else {Join-Path $projectRoot 'out/image-probe/Release/WallpaperHUDStudio.exe'}
$testRoot=Split-Path -Parent $probeExe
$native=Join-Path $testRoot 'RealGifVerification.exe'
$ui=Join-Path $testRoot 'AnimationUiTests.exe'
foreach ($path in @($probeExe,$native,$ui)+$Images) {
    if (-not (Test-Path -LiteralPath $path -PathType Leaf)) { throw "Missing verification input: $path" }
}
$evidence=Join-Path $projectRoot ('out/verification/gif/'+(Get-Date -Format 'yyyyMMdd-HHmmss-fff'))
$null=New-Item -ItemType Directory -Path $evidence -Force
$before=@($Images | ForEach-Object { Get-FileHash -LiteralPath $_ -Algorithm SHA256 })
& python (Join-Path $PSScriptRoot 'verify-gif-reference.py') $Images[0] $Images[1] $evidence
if ($LASTEXITCODE -ne 0) { throw 'Independent Pillow reference generation failed.' }
& $native $Images[0] $Images[1] $evidence
if ($LASTEXITCODE -ne 0) { throw "Native real-GIF verification failed. Evidence: $evidence" }
& $ui $probeExe $Images[0] $Images[1]
if ($LASTEXITCODE -ne 0) { throw 'Real GIF UI/settings/restart/deletion verification failed.' }
& python (Join-Path $PSScriptRoot 'verify-gif-reference.py') --preview $evidence
if ($LASTEXITCODE -ne 0) { throw 'Verified-frame preview failed.' }
$after=@($Images | ForEach-Object { Get-FileHash -LiteralPath $_ -Algorithm SHA256 })
for ($index=0;$index -lt 2;$index++) {
    if ($before[$index].Hash -ne $after[$index].Hash) { throw 'Original GIF changed during verification.' }
}
$summary=[ordered]@{
    boundary='Independent Pillow pixel oracle, native GPU reuse, real app UI/restart/deletion; physical pointer and compositor screenshot not verified.'
    sourceFiles=@($after | Select-Object Path,Hash)
    native=(Get-Content -LiteralPath (Join-Path $evidence 'native.json') -Raw -Encoding UTF8 | ConvertFrom-Json)
    originalFilesUnchanged=$true
    realGifUiVerified=$true
    executableSha256=(Get-FileHash -LiteralPath $probeExe -Algorithm SHA256).Hash
    verificationInputs=@(@($native,$ui,(Join-Path $PSScriptRoot 'verify-gif-reference.py'),$PSCommandPath) | ForEach-Object {
        [ordered]@{path=$_;sha256=(Get-FileHash -LiteralPath $_ -Algorithm SHA256).Hash}
    })
}
$summary | ConvertTo-Json -Depth 8 | Set-Content -LiteralPath (Join-Path $evidence 'summary.json') -Encoding UTF8
Write-Host "Real GIF evidence: $evidence"
