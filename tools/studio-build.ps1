Set-StrictMode -Version Latest

function Test-HudCurrentStudioBuildRoot {
    param([string]$ProjectRoot,[string]$BuildRoot)
    $cachePath=Join-Path $BuildRoot 'CMakeCache.txt'
    if (-not (Test-Path -LiteralPath $cachePath -PathType Leaf)) { return $false }
    $cache=Get-Content -LiteralPath $cachePath -Raw -Encoding UTF8
    $homePath=[regex]::Match($cache,'(?m)^CMAKE_HOME_DIRECTORY:INTERNAL=([^\r\n]+)').Groups[1].Value
    $cacheDirectory=[regex]::Match($cache,'(?m)^CMAKE_CACHEFILE_DIR:INTERNAL=([^\r\n]+)').Groups[1].Value
    if (-not $homePath -or -not $cacheDirectory) { return $false }
    return [string]::Equals([IO.Path]::GetFullPath($homePath),[IO.Path]::GetFullPath($ProjectRoot),[StringComparison]::OrdinalIgnoreCase) -and
        [string]::Equals([IO.Path]::GetFullPath($cacheDirectory),[IO.Path]::GetFullPath($BuildRoot),[StringComparison]::OrdinalIgnoreCase)
}

function Move-HudRelocatedStudioBuild {
    param([string]$ProjectRoot,[string]$BuildRoot)
    $buildPath=[IO.Path]::GetFullPath($BuildRoot)
    $outPath=[IO.Path]::GetFullPath((Join-Path $ProjectRoot 'out'))
    $knownRoots=@((Join-Path $outPath 'image-probe'),(Join-Path $outPath 'dev-live\build'))
    if ($buildPath -notin $knownRoots) { throw 'Studio can only archive its designated build directories.' }
    $current=Get-Item -LiteralPath $buildPath -Force
    while ($current.FullName.StartsWith($outPath,[StringComparison]::OrdinalIgnoreCase)) {
        if (-not ($current.Attributes -band [IO.FileAttributes]::Directory) -or
            ($current.Attributes -band [IO.FileAttributes]::ReparsePoint)) {
            throw 'The Studio build path contains a redirected directory. Choose a regular project build path.'
        }
        $current=$current.Parent
    }
    $archived=$buildPath+'.relocated-'+[guid]::NewGuid().ToString('N').Substring(0,8)
    [IO.Directory]::Move($buildPath,$archived)
    Write-Host "Previous Studio build cache kept at $archived. Reconfiguring for the current project path."
}

# Launch and command readers share actual EXE identity. Generated headers may
# already describe a failed build, and build-directory order is not freshness.
function Get-HudStudioBuildIdentity {
    param([Parameter(Mandatory=$true)][string]$Path,[string]$ExpectedBuildId)
    $resolved=[IO.Path]::GetFullPath($Path)
    if (-not (Test-Path -LiteralPath $resolved -PathType Leaf)) { return $null }
    $bytes=[IO.File]::ReadAllBytes($resolved)
    if ($bytes.Length -lt 64 -or $bytes[0] -ne 0x4d -or $bytes[1] -ne 0x5a) { return $null }
    $pe=[BitConverter]::ToInt32($bytes,0x3c)
    if ($pe -lt 64 -or $pe -gt $bytes.Length-4 -or $bytes[$pe] -ne 0x50 -or
        $bytes[$pe+1] -ne 0x45 -or $bytes[$pe+2] -ne 0 -or $bytes[$pe+3] -ne 0) { return $null }
    $text=[Text.Encoding]::ASCII.GetString($bytes)
    $pattern='(?<![0-9A-Za-z.])(?<product>[0-9]+\.[0-9]+\.[0-9]+)-dev\.(?<development>[0-9]+\.[0-9]+\.[0-9]+)(?![0-9A-Za-z.])'
    if ($ExpectedBuildId) {
        $match=[regex]::Match($ExpectedBuildId,('^'+$pattern+'$'))
        if (-not $match.Success -or $text.IndexOf($ExpectedBuildId+[char]0,[StringComparison]::Ordinal) -lt 0) { return $null }
    } else {
        $identities=@([regex]::Matches($text,$pattern) | ForEach-Object { $_.Value } | Sort-Object -Unique)
        if ($identities.Count -ne 1) { return $null }
        $match=[regex]::Match($identities[0],$pattern)
    }
    $hasher=[Security.Cryptography.SHA256]::Create()
    try { $sha=([BitConverter]::ToString($hasher.ComputeHash($bytes))).Replace('-','').ToLowerInvariant() }
    finally { $hasher.Dispose() }
    return [pscustomobject]@{Path=$resolved;BuildId=$match.Value;
        ProductVersion=[version]$match.Groups['product'].Value;
        DevelopmentVersion=[version]$match.Groups['development'].Value;Sha256=$sha;
        LastWriteTimeUtc=(Get-Item -LiteralPath $resolved).LastWriteTimeUtc;RecordedSuccess=$false}
}

function Get-HudStudioBuildRecords {
    param([Parameter(Mandatory=$true)][string]$ProjectRoot)
    $path=Join-Path $ProjectRoot '.cache\development-version\studio-builds.json'
    if (-not (Test-Path -LiteralPath $path -PathType Leaf)) { return @() }
    # This cache can be reconstructed from explicit EXE IDs for older builds.
    # A malformed record never supplies an identity or an executable path.
    try { $value=Get-Content -LiteralPath $path -Raw -Encoding UTF8 | ConvertFrom-Json }
    catch { return @() }
    if (-not $value -or -not $value.PSObject.Properties['version'] -or $value.version -ne 1 -or
        -not $value.PSObject.Properties['builds']) { return @() }
    return @($value.builds | Where-Object {
        $_ -and $_.PSObject.Properties['path'] -and $_.PSObject.Properties['buildId'] -and
        $_.PSObject.Properties['sha256'] -and $_.path -in @('out/dev-live/build/Release/WallpaperHUDStudio.exe','out/image-probe/Release/WallpaperHUDStudio.exe') -and
        $_.buildId -is [string] -and $_.buildId -match '^[0-9]+\.[0-9]+\.[0-9]+-dev\.[0-9]+\.[0-9]+\.[0-9]+$' -and
        $_.sha256 -is [string] -and $_.sha256 -match '^[0-9a-f]{64}$' -and
        (Test-HudCurrentStudioBuildRoot -ProjectRoot $ProjectRoot -BuildRoot (Split-Path -Parent (Split-Path -Parent (Join-Path $ProjectRoot $_.path))))
    })
}

function Register-HudStudioBuild {
    param([Parameter(Mandatory=$true)][string]$ProjectRoot,[Parameter(Mandatory=$true)][string]$BuildRoot)
    $header=Join-Path $BuildRoot 'generated\hud_build_info.hpp'
    $id=[regex]::Match((Get-Content -LiteralPath $header -Raw -Encoding UTF8),'inline constexpr char id\[\]="([0-9]+\.[0-9]+\.[0-9]+-dev\.[0-9]+\.[0-9]+\.[0-9]+)";').Groups[1].Value
    $executable=Join-Path $BuildRoot 'Release\WallpaperHUDStudio.exe'
    $identity=Get-HudStudioBuildIdentity -Path $executable -ExpectedBuildId $id
    if (-not $id -or -not $identity) { throw 'The successful Studio build has no matching embedded build identity.' }
    $relative=if ([string]::Equals([IO.Path]::GetFullPath($BuildRoot),[IO.Path]::GetFullPath((Join-Path $ProjectRoot 'out\image-probe')),[StringComparison]::OrdinalIgnoreCase)) {
        'out/image-probe/Release/WallpaperHUDStudio.exe'
    } elseif ([string]::Equals([IO.Path]::GetFullPath($BuildRoot),[IO.Path]::GetFullPath((Join-Path $ProjectRoot 'out\dev-live\build')),[StringComparison]::OrdinalIgnoreCase)) {
        'out/dev-live/build/Release/WallpaperHUDStudio.exe'
    } else { throw 'Studio build registration is limited to the two development build roots.' }
    $records=@(Get-HudStudioBuildRecords -ProjectRoot $ProjectRoot | Where-Object { $_.path -ne $relative })
    $records+=@([pscustomobject]@{path=$relative;buildId=$identity.BuildId;sha256=$identity.Sha256})
    $directory=Join-Path $ProjectRoot '.cache\development-version'
    $null=New-Item -ItemType Directory -Path $directory -Force
    $path=Join-Path $directory 'studio-builds.json'
    $temporary=$path+'.'+[Guid]::NewGuid().ToString('N')+'.tmp'
    try {
        [IO.File]::WriteAllText($temporary,(@{version=1;builds=$records}|ConvertTo-Json -Depth 6),[Text.UTF8Encoding]::new($false))
        if (Test-Path -LiteralPath $path) { [IO.File]::Replace($temporary,$path,[NullString]::Value) }
        else { [IO.File]::Move($temporary,$path) }
    } finally { if (Test-Path -LiteralPath $temporary) { Remove-Item -LiteralPath $temporary -Force } }
    return $identity
}

function Get-HudLatestStudioBuild {
    param([Parameter(Mandatory=$true)][string]$ProjectRoot,[string[]]$AdditionalCandidates=@(),[switch]$AllowMissing)
    $records=@(Get-HudStudioBuildRecords -ProjectRoot $ProjectRoot)
    $paths=@(foreach ($relative in @('out\dev-live\build','out\image-probe')) {
        $buildRoot=Join-Path $ProjectRoot $relative
        if (Test-HudCurrentStudioBuildRoot -ProjectRoot $ProjectRoot -BuildRoot $buildRoot) {
            Join-Path $buildRoot 'Release\WallpaperHUDStudio.exe'
        }
    })
    $runsPrefix=[IO.Path]::GetFullPath((Join-Path $ProjectRoot 'out\dev-live\sessions')).TrimEnd('\')+'\'
    foreach ($extra in $AdditionalCandidates) {
        if (-not $extra) { continue }
        $resolved=[IO.Path]::GetFullPath($extra)
        if ($resolved.StartsWith($runsPrefix,[StringComparison]::OrdinalIgnoreCase) -and
            [string]::Equals([IO.Path]::GetFileName($resolved),'WallpaperHUDStudio.exe',[StringComparison]::OrdinalIgnoreCase)) { $paths+=$resolved }
    }
    $candidates=@(foreach ($path in @($paths | Select-Object -Unique)) {
        $record=@($records | Where-Object { [string]::Equals([IO.Path]::GetFullPath((Join-Path $ProjectRoot $_.path)),[IO.Path]::GetFullPath($path),[StringComparison]::OrdinalIgnoreCase) })
        $expected=if ($record.Count) { $record[0].buildId } else { $null }
        $identity=Get-HudStudioBuildIdentity -Path $path -ExpectedBuildId $expected
        if (-not $identity) { continue }
        if ($record.Count -and $identity.Sha256 -ne $record[0].sha256) { continue }
        $identity.RecordedSuccess=@($records | Where-Object { $_.buildId -eq $identity.BuildId -and $_.sha256 -eq $identity.Sha256 }).Count -gt 0
        $identity
    })
    $latest=$candidates | Sort-Object @{Expression='ProductVersion';Descending=$true},@{Expression='DevelopmentVersion';Descending=$true},
        @{Expression='RecordedSuccess';Descending=$true},@{Expression='LastWriteTimeUtc';Descending=$true} | Select-Object -First 1
    if (-not $latest) {
        if ($AllowMissing -and $records.Count -eq 0) { return $null }
        throw 'No intact Studio build is available. Build Studio with tools/run-image-probe.ps1 -BuildOnly.'
    }
    foreach ($record in $records) {
        $parts=$record.buildId -split '-dev\.'
        $product=[version]$parts[0];$development=[version]$parts[1]
        if ($product -gt $latest.ProductVersion -or ($product -eq $latest.ProductVersion -and $development -gt $latest.DevelopmentVersion)) {
            throw "The newest successful Studio build ($($record.buildId)) is unavailable or changed. Build Studio again; an older executable was not selected."
        }
    }
    return $latest
}
