function New-HudBuildMutex {
    param([string]$ProjectRoot)
    $hasher=[Security.Cryptography.SHA256]::Create()
    try { $key=([BitConverter]::ToString($hasher.ComputeHash([Text.Encoding]::UTF8.GetBytes($ProjectRoot.ToLowerInvariant())))).Replace('-','') }
    finally { $hasher.Dispose() }
    return [Threading.Mutex]::new($false,('Local\WallpaperHUD.Build.'+$key))
}

function Get-HudWindowsBuildToolchain {
    $vswherePath=Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio\Installer\vswhere.exe'
    if (-not (Test-Path -LiteralPath $vswherePath -PathType Leaf)) {
        throw 'vswhere.exe was not found. Visual Studio 2022 C++ Build Tools are required.'
    }
    $vswhereOutput=& $vswherePath -version '[17.0,18.0)' -products '*' `
        -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -format json -utf8
    if ($LASTEXITCODE -ne 0) { throw 'Visual Studio discovery failed.' }
    $instances=($vswhereOutput -join "`n") | ConvertFrom-Json
    foreach ($instance in $instances) {
        $compiler=Join-Path $instance.installationPath 'VC\Tools\MSVC\14.44.35207\bin\Hostx64\x64\cl.exe'
        $cmake=Join-Path $instance.installationPath 'Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin\cmake.exe'
        if (-not ((Test-Path -LiteralPath $compiler -PathType Leaf) -and (Test-Path -LiteralPath $cmake -PathType Leaf))) { continue }
        $sdkHeader=Join-Path ${env:ProgramFiles(x86)} 'Windows Kits\10\Include\10.0.26100.0\um\Windows.h'
        if (-not (Test-Path -LiteralPath $sdkHeader -PathType Leaf)) {
            throw 'Windows SDK 10.0.26100.0 is required. No tools have been installed or changed.'
        }
        return [pscustomobject]@{Cmake=$cmake;GeneratorInstance=$instance.installationPath}
    }
    throw 'Visual Studio 2022 with MSVC 14.44.35207 and bundled CMake is required. No tools have been installed or changed.'
}
