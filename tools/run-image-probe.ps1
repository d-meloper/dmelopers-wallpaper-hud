[CmdletBinding()]
param(
    [switch]$BuildOnly,
    [switch]$Verify,
    [switch]$LaunchOnly,
    [string]$StateFile,
    [switch]$Hidden
)

Set-StrictMode -Version Latest
$ErrorActionPreference = 'Stop'
$script:probeExitCode = 1
$buildMutex=$null
$ownsBuildMutex=$false
. (Join-Path $PSScriptRoot 'apply-dev-build.ps1')

function Invoke-ProbeBuildTool {
    param(
        [Parameter(Mandatory = $true)][string]$ToolPath,
        [Parameter(Mandatory = $true)][string[]]$Arguments,
        [Parameter(Mandatory = $true)][string]$Stage
    )

    Write-Host "`n[$Stage]"
    & $ToolPath @Arguments
    $nativeExitCode = $LASTEXITCODE
    if ($nativeExitCode -ne 0) {
        $script:probeExitCode = $nativeExitCode
        throw "$Stage failed (exit code $nativeExitCode)."
    }
}

try {
    $projectRoot = [IO.Path]::GetFullPath((Join-Path $PSScriptRoot '..'))
    if ($LaunchOnly -and ($BuildOnly -or $Verify)) {
        throw '-LaunchOnly cannot be combined with -BuildOnly or -Verify.'
    }
    if ($StateFile -or -not $BuildOnly) {
        $StateFile=Get-HudStudioLaunchStateFile -ProjectRoot $projectRoot -StateFile $StateFile
    }
    $buildRoot = Join-Path $projectRoot $(if ($BuildOnly) {'out\image-probe'} else {'out\dev-live\build'})
    $probeExe = Join-Path $buildRoot 'Release\WallpaperHUDStudio.exe'
    # Ordinary development builds and application only target Studio.
    $runningProbes = @(Get-Process -Name WallpaperHUDStudio -ErrorAction SilentlyContinue |
        Where-Object {
            if (-not $_.Path) { return $false }
            $path=[IO.Path]::GetFullPath($_.Path)
            return [string]::Equals($path,$probeExe,[StringComparison]::OrdinalIgnoreCase)
        })
    if (-not $LaunchOnly -and $runningProbes.Count -gt 0) {
        $probeIds = ($runningProbes | ForEach-Object { $_.Id }) -join ', '
        throw "A build target is already running (PID $probeIds). Close its window and run again. It has not been stopped."
    }

    $buildMutex=New-HudBuildMutex -ProjectRoot $projectRoot
    try { $ownsBuildMutex=$buildMutex.WaitOne(60000) } catch [Threading.AbandonedMutexException] { $ownsBuildMutex=$true }
    if (-not $ownsBuildMutex) { throw 'Another development build is still running.' }
    if ($LaunchOnly) {
        $session=Get-HudDevelopmentSession -ProjectRoot $projectRoot -StateFile $StateFile
        $latest=Get-HudLatestStudioBuild -ProjectRoot $projectRoot -AdditionalCandidates @($session.Executable)
        Write-Host "Launching Studio $($latest.BuildId): $($latest.Path)"
        $preparedResources=Get-HudPreparedAssetResources -ProjectRoot $projectRoot -Executable $latest.Path
        Publish-ProbeDevelopment -ProjectRoot $projectRoot -Candidate $latest.Path -ExpectedSha256 $latest.Sha256 -StateFile $StateFile -Hidden:$Hidden -AssetResourcePreparation $preparedResources
        $script:probeExitCode = 0
        return
    }
    $cachePath = Join-Path $buildRoot 'CMakeCache.txt'
    $presetPath = Join-Path $projectRoot 'CMakePresets.json'
    $cmakePath = $null
    $generatorInstance = $null
    $configure = $true
    if ((Test-Path -LiteralPath $cachePath -PathType Leaf) -and
        -not (Test-HudCurrentStudioBuildRoot -ProjectRoot $projectRoot -BuildRoot $buildRoot)) {
        Move-HudRelocatedStudioBuild -ProjectRoot $projectRoot -BuildRoot $buildRoot
    }
    if (Test-Path -LiteralPath $cachePath -PathType Leaf) {
        $cache = Get-Content -LiteralPath $cachePath -Raw -Encoding UTF8
        $cachedCmake = [regex]::Match($cache, '(?m)^CMAKE_COMMAND:INTERNAL=([^\r\n]+)').Groups[1].Value
        if ($cachedCmake -and (Test-Path -LiteralPath $cachedCmake -PathType Leaf)) {
            $cmakePath = $cachedCmake
            $configure = -not (Test-Path -LiteralPath (Join-Path $buildRoot 'WallpaperHUDStudio.vcxproj') -PathType Leaf) -or
                (Get-Item -LiteralPath $presetPath).LastWriteTimeUtc -gt (Get-Item -LiteralPath $cachePath).LastWriteTimeUtc -or
                [regex]::Match($cache,'(?m)^HUD_DISTRIBUTION_BUILD:BOOL=([^\r\n]+)').Groups[1].Value -ne 'OFF'
        }
    }

    # Discover the toolchain only for a fresh build or a removed CMake install.
    if (-not $cmakePath) {
        $toolchain=Get-HudWindowsBuildToolchain
        $generatorInstance=$toolchain.GeneratorInstance
        $cmakePath=$toolchain.Cmake
    }
    Write-Host "Project: $projectRoot"

    Push-Location -LiteralPath $projectRoot
    try {
        if ($configure) {
            $configureArguments = @('--preset', 'windows-image-probe','-B',$buildRoot,'-DHUD_DISTRIBUTION_BUILD:BOOL=OFF')
            if ($generatorInstance) { $configureArguments += "-DCMAKE_GENERATOR_INSTANCE:PATH=$generatorInstance" }
            Invoke-ProbeBuildTool -ToolPath $cmakePath -Stage 'Configure' -Arguments $configureArguments
        }
        $buildArguments = @('--build',$buildRoot,'--config','Release','--parallel','4')
        if (-not $Verify) { $buildArguments += @('--target', 'WallpaperHUDStudio') }
        Invoke-ProbeBuildTool -ToolPath $cmakePath -Stage 'Build Release' -Arguments $buildArguments
        if ($Verify) {
            $ctestPath = Join-Path (Split-Path -Parent $cmakePath) 'ctest.exe'
            Invoke-ProbeBuildTool -ToolPath $ctestPath -Stage 'Object checks' -Arguments @(
                '--test-dir',$buildRoot,'-C','Release','--output-on-failure'
            )
        }
    }
    finally {
        Pop-Location
    }

    if (-not (Test-Path -LiteralPath $probeExe -PathType Leaf)) {
        throw "The build did not produce the expected executable: $probeExe"
    }
    $completedBuild=Register-HudStudioBuild -ProjectRoot $projectRoot -BuildRoot $buildRoot
    # Prepare changed resources only after a successful compilation, while the
    # currently running Studio and its saved profile remain untouched.
    $preparedResources=Get-HudPreparedAssetResources -ProjectRoot $projectRoot -Executable $probeExe
    if ($BuildOnly) {
        if ($preparedResources.Changed) {
            Complete-HudAssetResourceRefresh -ProjectRoot $projectRoot -Executable $probeExe -Preparation $preparedResources -SourceOnly
        }
        Write-Host "`nStudio build completed: $probeExe"
    }
    else {
        Publish-ProbeDevelopment -ProjectRoot $projectRoot -Candidate $probeExe -ExpectedSha256 $completedBuild.Sha256 -StateFile $StateFile -Hidden:$Hidden -AssetResourcePreparation $preparedResources
    }
    $script:probeExitCode = 0
}
catch {
    Write-Host "`n$($_.Exception.Message)" -ForegroundColor Red
}
finally {
    if ($ownsBuildMutex) { $buildMutex.ReleaseMutex() }
    if ($buildMutex) { $buildMutex.Dispose() }
}

exit $script:probeExitCode
