function Assert-HudRuntimePrerequisites {
    param([string]$ProjectRoot)
    $requirements=Get-Content -LiteralPath (Join-Path $ProjectRoot 'contracts/runtime.json') -Raw -Encoding UTF8 | ConvertFrom-Json
    $architecture=if ($env:PROCESSOR_ARCHITEW6432) {$env:PROCESSOR_ARCHITEW6432} else {$env:PROCESSOR_ARCHITECTURE}
    $operatingSystem=[version](Get-CimInstance Win32_OperatingSystem).Version
    $minimumOs=[version]::new([int]$requirements.windows.major,[int]$requirements.windows.minor,[int]$requirements.windows.minimumBuild)
    if ($architecture -ne 'AMD64' -or $operatingSystem -lt $minimumOs) {
        throw 'DMeloper''s Wallpaper HUD requires Windows 10 22H2 x64 (build 19045) or later.'
    }
    $systemDirectory=Join-Path $env:WINDIR $(if ([Environment]::Is64BitProcess) {'System32'} else {'Sysnative'})
    $minimumRuntime=[version]$requirements.visualCpp.minimumVersion
    foreach ($name in @('msvcp140.dll','msvcp140_atomic_wait.dll','vcruntime140.dll','vcruntime140_1.dll')) {
        $path=Join-Path $systemDirectory $name
        $available=$false
        if (Test-Path -LiteralPath $path -PathType Leaf) {
            $info=[Diagnostics.FileVersionInfo]::GetVersionInfo($path)
            $available=[version]::new($info.FileMajorPart,$info.FileMinorPart,$info.FileBuildPart,$info.FilePrivatePart) -ge $minimumRuntime
        }
        if (-not $available) {
            throw "Microsoft Visual C++ v14 Redistributable x64 $minimumRuntime or later is required ($name). Install or repair it: https://aka.ms/vc14/vc_redist.x64.exe"
        }
    }
}
