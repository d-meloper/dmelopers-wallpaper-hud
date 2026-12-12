[CmdletBinding()]
param([switch]$SkipBuild, [string]$ProbeExecutable)

Set-StrictMode -Version Latest
$ErrorActionPreference = 'Stop'
$projectRoot = [IO.Path]::GetFullPath((Join-Path $PSScriptRoot '..'))
$probeExe = Join-Path $projectRoot 'out/image-probe/Release/WallpaperHUDStudio.exe'
if ($ProbeExecutable) { $probeExe = [IO.Path]::GetFullPath($ProbeExecutable) }
$evidence = Join-Path $projectRoot ('out/verification/image-probe/' + (Get-Date -Format 'yyyyMMdd-HHmmss'))

if (-not $SkipBuild) {
    & powershell.exe -NoProfile -ExecutionPolicy Bypass -File (Join-Path $PSScriptRoot 'run-image-probe.ps1') -BuildOnly -Verify
    if ($LASTEXITCODE -ne 0) { throw 'Build/object checks failed.' }
}
if (-not (Test-Path -LiteralPath $probeExe -PathType Leaf)) { throw 'Build the probe first.' }
$null = New-Item -ItemType Directory -Path $evidence -Force

# Neutral generated test data; no original assets or user files are changed.
Add-Type -AssemblyName System.Drawing
$bitmap = [Drawing.Bitmap]::new(32, 24, [Drawing.Imaging.PixelFormat]::Format32bppArgb)
try {
    for ($y = 0; $y -lt 24; $y++) {
        for ($x = 0; $x -lt 32; $x++) {
            $alpha = if ($x -lt 8) { 0 } elseif ($x -lt 16) { 128 } else { 255 }
            $bitmap.SetPixel($x, $y, [Drawing.Color]::FromArgb($alpha, ($x * 8), ($y * 10), 96))
        }
    }
    $bitmap.Save((Join-Path $evidence 'fixture.png'), [Drawing.Imaging.ImageFormat]::Png)
    $bitmap.Save((Join-Path $evidence 'fixture.jpg'), [Drawing.Imaging.ImageFormat]::Jpeg)
    $bitmap.Save((Join-Path $evidence 'fixture.bmp'), [Drawing.Imaging.ImageFormat]::Bmp)
}
finally { $bitmap.Dispose() }

$cases = @()
foreach ($extension in @('png', 'jpg', 'bmp', 'no-gpu-metrics', 'missing')) {
    $inputExtension = if ($extension -eq 'no-gpu-metrics') { 'png' } else { $extension }
    $inputPath = Join-Path $evidence "fixture.$inputExtension"
    $reportPath = Join-Path $evidence "$extension.json"
    $start = [Diagnostics.ProcessStartInfo]::new()
    $start.FileName = $probeExe
    $start.WorkingDirectory = $projectRoot
    $start.UseShellExecute = $false
    $start.CreateNoWindow = $true
    # .NET Framework PowerShell has no ArgumentList collection. These paths are
    # generated locally and cannot contain a Windows filename quote character.
    $start.Arguments = '--smoke-image "{0}" --smoke-report "{1}"' -f $inputPath, $reportPath
    if ($extension -eq 'no-gpu-metrics') { $start.Arguments += ' --smoke-no-gpu-metrics' }
    $probeProcess = [Diagnostics.Process]::Start($start)
    try {
        if (-not $probeProcess.WaitForExit(15000)) {
            # This retained Process instance owns this exact test launch.
            $probeProcess.Kill()
            $probeProcess.WaitForExit()
            throw "Native smoke timed out: $extension"
        }
        if (-not (Test-Path -LiteralPath $reportPath -PathType Leaf)) {
            throw "Native smoke produced no report: $extension (exit $($probeProcess.ExitCode))"
        }
        $report = Get-Content -LiteralPath $reportPath -Raw -Encoding UTF8 | ConvertFrom-Json
        $expectedSuccess = $extension -ne 'missing'
        $passed = ($report.ok -eq $expectedSuccess) -and
            ($probeProcess.ExitCode -eq $(if ($expectedSuccess) { 0 } else { 1 }))
        if ($expectedSuccess) {
            # Parent waits for its owned helper's exit before closing its HWND.
            $remainingHelper = Get-Process -Id $report.externalMonitorPid -ErrorAction SilentlyContinue
            $passed = $passed -and ($report.imageWidth -eq 32) -and
                ($report.imageHeight -eq 24) -and ($report.submissions -ge 3) -and
                ($report.edgeMoveChecks -eq 260) -and ($report.edgeMoveSubmissions -eq 0) -and
                $report.contentRefreshVerified -and $report.sharedSceneVerified -and $report.decoderCacheVerified -and
                ($report.bitmapDrawCalls -eq 7) -and ($report.compositionCommits -gt 3) -and
                $report.telemetryTextFits -and $report.detailTogglesVerified -and
                $report.measurementControlsVerified -and $report.instrumentationVerified -and $report.isolatedDragVerified -and
                ($report.externalMonitorPid -gt 0) -and ($report.isolatedSeconds -gt 0) -and
                ($null -eq $remainingHelper) -and
                ($report.telemetry.samples -ge 2) -and
                ($report.telemetry.cpuPercent.validSamples -ge 2) -and
                ($report.telemetry.ramWorkingSetMiB.validSamples -ge 2) -and
                ($report.telemetry.intervalSeconds -ge 0.45) -and
                ($report.telemetry.intervalSeconds -lt 2.0)
            if ($extension -eq 'no-gpu-metrics') {
                $passed = $passed -and $report.telemetry.gpuDisabled -and
                    ($null -eq $report.telemetry.gpuPercent.current) -and
                    ($null -eq $report.telemetry.gpuPercent.average) -and
                    ($null -eq $report.telemetry.gpuLocalMiB.current) -and
                    ($null -eq $report.telemetry.gpuLocalMiB.average)
            }
        }
        $cases += [pscustomobject]@{
            case = $extension
            pass = $passed
            nativeExitCode = $probeProcess.ExitCode
            report = $report
        }
        if (-not $passed) { throw "Native smoke failed: $extension. See $reportPath" }
        Write-Host "PASS: $extension ($($report.detail))"
    }
    finally { $probeProcess.Dispose() }
}

$inputs = @('CMakeLists.txt', 'CMakePresets.json', 'src/core/object.hpp', 'src/core/scene.hpp',
    'src/core/playback.hpp', 'src/native/playback_driver.hpp',
    'src/core/object_graph.hpp', 'src/core/transforms.hpp',
    'src/native/domains/scene/scene_object.hpp', 'src/native/domains/scene/scene_runtime.hpp', 'src/native/domains/editor/object_editor.hpp',
    'src/native/block_skin.hpp', 'src/native/block_skin.cpp',
    'src/native/dev_session.hpp', 'src/native/dev_session.cpp', 'tests/dev_session_tests.cpp',
    'src/native/domains/editor/selection_overlay.hpp', 'src/native/domains/editor/selection_overlay.cpp', 'tests/editor_ui_tests.cpp',
    'tools/apply-dev-build.ps1', 'tools/DevControl.cs',
    'tests/domains/scene/object_graph_tests.cpp', 'tests/scene_tests.cpp', 'tests/scene_ui_tests.cpp',
    'src/native/image.hpp', 'src/native/domains/rendering/image.cpp', 'src/native/image_assets.hpp', 'src/native/image_assets.cpp',
    'tests/domains/animation/animation_tests.cpp', 'tests/animation_ui_tests.cpp', 'tests/real_gif_verification.cpp',
    'src/native/number.hpp', 'src/native/domains/rendering/renderer.hpp',
    'src/native/domains/rendering/renderer.cpp', 'src/native/image_probe.cpp', 'src/native/app.manifest',
    'src/native/telemetry.hpp', 'src/native/telemetry.cpp', 'src/native/diagnostics.hpp',
    'src/native/drag_monitor.hpp', 'src/native/drag_monitor.cpp',
    'src/native/launch.hpp', 'src/native/launch.cpp', 'src/core/activation.hpp',
    'tests/launch_tests.cpp', 'tests/launch_fixture.cpp',
    'src/native/launch_picker.hpp', 'src/native/launch_picker.cpp',
    'src/native/favorites.hpp', 'src/native/favorites.cpp',
    'src/native/domains/persistence/probe_state.hpp', 'src/native/domains/persistence/probe_state.cpp', 'tests/probe_state_tests.cpp',
    'tests/domains/scene/object_tests.cpp', 'tests/telemetry_tests.cpp', 'tools/run-image-probe.ps1', 'tools/verify-image-probe.ps1')
$hashes = foreach ($relative in $inputs) {
    [pscustomobject]@{ file = $relative; sha256 = (Get-FileHash -LiteralPath (Join-Path $projectRoot $relative) -Algorithm SHA256).Hash }
}
$summary = [pscustomobject]@{
    boundary = 'Local native API/geometry smoke; physical input and visual equivalence not verified.'
    executableSha256 = (Get-FileHash -LiteralPath $probeExe -Algorithm SHA256).Hash
    inputs = $hashes
    cases = $cases
}
$summary | ConvertTo-Json -Depth 8 | Set-Content -LiteralPath (Join-Path $evidence 'summary.json') -Encoding UTF8
Write-Host "Native evidence: $evidence"
