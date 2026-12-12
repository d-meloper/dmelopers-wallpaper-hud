[CmdletBinding(DefaultParameterSetName='StudioPreset')]
param(
    [Parameter(Mandatory=$true,ParameterSetName='StudioPreset')]
    [ValidatePattern('^[a-z0-9][a-z0-9-]{0,127}$')][string]$PresetId,
    [Parameter(ParameterSetName='StudioPreset')]
    [ValidatePattern('^r1\.dev\.[1-9][0-9]*$')][string]$DevRevision,
    [Parameter(Mandatory=$true,ParameterSetName='Core')][switch]$CoreOnly,
    [Parameter(Mandatory=$true,ParameterSetName='Export')][string]$ExportDescriptor,
    [Parameter(ParameterSetName='Export')][string]$ExportRoot,
    [ValidatePattern('^RW[A-Za-z0-9+/]{54}$')][string]$PublicContentKey,
    [ValidateSet('stable','test')][string]$AppUpdateChannel='stable',
    [ValidatePattern('^[a-z0-9][a-z0-9-]{0,38}/[a-z0-9][a-z0-9_.-]{0,99}$')][string]$AppUpdateRepository,
    [ValidatePattern('^[1-9][0-9]{0,15}$')][string]$AppUpdateRepositoryId,
    [Parameter(ParameterSetName='Core')][switch]$Distribution
)

Set-StrictMode -Version Latest
$ErrorActionPreference='Stop'
. (Join-Path $PSScriptRoot 'hud-build-tools.ps1')

function Invoke-CheckedTool {
    param([string]$Executable,[string[]]$Arguments,[string]$Stage)
    Write-Host "[$Stage]"
    & $Executable @Arguments | Out-Host
    if ($LASTEXITCODE -ne 0) { throw "$Stage failed (exit code $LASTEXITCODE)." }
}
function Get-HudBundleDescriptor {
    param($Value)
    if ($Value -and $Value.PSObject.Properties['operation']) {
        if ($Value.ok -ne $true) { throw 'The Studio export response did not succeed.' }
        $matches=@($Value.operation.diagnostics | Where-Object { $_ -and $_.PSObject.Properties['kind'] -and $_.kind -ceq 'bundle' })
        if ($matches.Count -ne 1) { throw 'The Studio response must contain one bundle descriptor.' }
        $Value=$matches[0]
    }
    if (-not $Value -or $Value.kind -cne 'bundle' -or -not $Value.preset -or $Value.assets -isnot [Array]) {
        throw 'The bundle descriptor must contain a preset and an array of assets.'
    }
    if ($Value.PSObject.Properties['builtinAssets']) {
        if ($Value.builtinAssets -isnot [Array] -or $Value.builtinAssets.Count -ne 1) {
            throw 'The bundle descriptor must supply exactly one manifest pin for its app-provided asset.'
        }
        $pin=$Value.builtinAssets[0]
        if (-not $pin -or @($pin.PSObject.Properties).Count -ne 3 -or
            $pin.assetId -isnot [string] -or $pin.assetId -cnotmatch '^[a-z0-9][a-z0-9-]{0,127}$' -or
            $pin.devRevision -isnot [string] -or $pin.devRevision -cnotmatch '^r1\.dev\.[1-9][0-9]*$' -or
            $pin.hash -isnot [string] -or $pin.hash -cnotmatch '^[0-9a-f]{64}$') {
            throw 'The app-provided asset pin is invalid.'
        }
    }
    return $Value
}

function Copy-HudBundlePackage {
    param([string]$SourceRoot,[string]$ContentRoot,[string]$Kind,$Entry)
    $idField=if ($Kind -eq 'preset') { 'id' } else { 'assetId' }
    $extension=if ($Kind -eq 'preset') { '.hudpreset' } else { '.hudasset' }
    $format=if ($Kind -eq 'preset') { 'WallpaperHUD.HudPreset' } else { 'WallpaperHUD.Asset' }
    $id=$Entry.$idField
    $revision=$Entry.devRevision
    $hash=$Entry.hash
    if ($id -isnot [string] -or $id -cnotmatch '^[a-z0-9][a-z0-9-]{0,127}$' -or
        $revision -isnot [string] -or $revision -cnotmatch '^r1\.dev\.[1-9][0-9]*$' -or
        $hash -isnot [string] -or $hash -cnotmatch '^[0-9a-f]{64}$') {
        throw "Invalid $Kind identity in the bundle descriptor."
    }
    $directory=$Kind+'s'
    $file="$id-$($revision.Substring(7))$extension"
    $relative="$directory/$file"
    if ($Entry.file -cne $relative) { throw "Bundle $Kind path does not match its exported identity: $relative" }
    $sourceDirectory=Join-Path $SourceRoot $directory
    $source=Join-Path $sourceDirectory $file
    foreach ($path in @($SourceRoot,$sourceDirectory,$source)) {
        $item=Get-Item -LiteralPath $path
        if ($item.Attributes -band [IO.FileAttributes]::ReparsePoint) { throw "Bundle input cannot be a reparse point: $path" }
    }
    if (-not (Test-Path -LiteralPath $source -PathType Leaf)) { throw "Bundle file is missing: $relative" }

    $targetDirectory=Join-Path $ContentRoot $directory
    $null=[IO.Directory]::CreateDirectory($targetDirectory)
    $target=Join-Path $targetDirectory $file
    [IO.File]::Copy($source,$target,$false)
    # Inspect the bytes that will be promoted. Native validation remains the
    # authority for package payloads, capabilities and exact-pin application.
    $stream=[IO.File]::OpenRead($target)
    try {
        $archive=[IO.Compression.ZipArchive]::new($stream,[IO.Compression.ZipArchiveMode]::Read,$true)
        try {
            $entries=@($archive.Entries | Where-Object { $_.FullName -ceq 'manifest.json' })
            if ($entries.Count -ne 1 -or $entries[0].Length -gt 16MB) {
                throw "Invalid manifest in exported package: $relative"
            }
            $bytes=[byte[]]::new([int]$entries[0].Length)
            $manifestStream=$entries[0].Open()
            try {
                $offset=0
                while ($offset -lt $bytes.Length) {
                    $read=$manifestStream.Read($bytes,$offset,$bytes.Length-$offset)
                    if ($read -eq 0) { throw "Truncated manifest in exported package: $relative" }
                    $offset+=$read
                }
                if ($manifestStream.ReadByte() -ne -1) { throw "Invalid manifest size in exported package: $relative" }
            } finally { $manifestStream.Dispose() }
            $manifest=[Text.UTF8Encoding]::new($false,$true).GetString($bytes) | ConvertFrom-Json
            if ($manifest.format -cne $format -or $manifest.$idField -cne $id -or
                $manifest.devRevision -cne $revision -or $manifest.hash -cne $hash) {
                throw "Exported package does not match its bundle pin: $relative"
            }
        } finally { $archive.Dispose() }
    } finally { $stream.Dispose() }
    $pin=[ordered]@{file=$relative}
    $pin[$idField]=$id
    $pin.devRevision=$revision
    $pin.hash=$hash
    return $pin
}

function Export-HudStudioBundle {
    param([string]$ProjectRoot,[string]$SourceRoot)
    . (Join-Path $PSScriptRoot 'studio-bootstrap-contract.ps1')
    $bootstrapContract=Read-HudStudioBootstrapContract -ProjectRoot $ProjectRoot
    & (Join-Path $PSScriptRoot 'run-image-probe.ps1') -Hidden | Out-Host
    if ($LASTEXITCODE -ne 0) { throw 'Studio build/start failed; user build was not started.' }
    $currentBootstrapContract=Read-HudStudioBootstrapContract -ProjectRoot $ProjectRoot
    if ($currentBootstrapContract.Version -ne $bootstrapContract.Version -or
        $currentBootstrapContract.SourceImportMarker -cne $bootstrapContract.SourceImportMarker) {
        throw 'Studio bootstrap contract changed during startup. User build was not started.'
    }
    $studioProfileRoot=Join-Path $env:LOCALAPPDATA 'DMeloper\WallpaperHUD\dev\studio'
    $studioMarker=Get-HudStudioSourceImportMarkerPath -ProfileRoot $studioProfileRoot -Contract $bootstrapContract
    $watch=[Diagnostics.Stopwatch]::StartNew()
    while (-not (Test-Path -LiteralPath $studioMarker -PathType Leaf)) {
        if ($watch.Elapsed.TotalSeconds -ge 120) {
            throw 'Studio source import did not complete. Inspect the Studio status before building a user app.'
        }
        Start-Sleep -Milliseconds 200
    }
    $command=@{action='preset.exportBundle';id=$PresetId;path=$SourceRoot}
    if ($DevRevision) { $command.devRevision=$DevRevision }
    $currentBootstrapContract=Read-HudStudioBootstrapContract -ProjectRoot $ProjectRoot
    if ($currentBootstrapContract.Version -ne $bootstrapContract.Version -or
        $currentBootstrapContract.SourceImportMarker -cne $bootstrapContract.SourceImportMarker) {
        throw 'Studio bootstrap contract changed before export. User build was not started.'
    }
    $responseText=& (Join-Path $PSScriptRoot 'invoke-hud-command.ps1') -Command $command
    if ($LASTEXITCODE -ne 0) { throw 'Studio could not export the selected preset.' }
    $descriptor=Get-HudBundleDescriptor (($responseText | Out-String) | ConvertFrom-Json)
    if ($descriptor.preset.id -cne $PresetId -or ($DevRevision -and $descriptor.preset.devRevision -cne $DevRevision)) {
        throw 'Studio exported a different preset revision.'
    }
    $descriptorPath=Join-Path $SourceRoot 'bundle-descriptor.json'
    [IO.File]::WriteAllText($descriptorPath,($descriptor | ConvertTo-Json -Depth 64),[Text.UTF8Encoding]::new($false))
    Write-Host "Studio bundle descriptor: $descriptorPath"
    return $descriptor
}

function Read-HudStaticPeImports {
    param([string]$Dumpbin,[string]$Executable)
    $lines=@(& $Dumpbin /nologo /headers /imports $Executable)
    if ($LASTEXITCODE -ne 0 -or -not ($lines -match '^\s*8664 machine \(x64\)\s*$') -or
        -not ($lines -match '^\s*20B magic # \(PE32\+\)\s*$')) {
        throw 'The formal executable is not a readable x64 PE32+ image.'
    }
    $imports=[Collections.Generic.List[string]]::new()
    $delayed=[Collections.Generic.List[string]]::new()
    $section=$null
    foreach ($line in $lines) {
        switch -Regex ($line) {
            '^\s*Section contains the following imports:\s*$' { $section=$imports; break }
            '^\s*Section contains the following delay load imports:\s*$' { $section=$delayed; break }
            '^\s*Summary\s*$' { $section=$null; break }
            '^ {4}([A-Za-z0-9._-]+\.dll)\s*$' {
                if ($null -ne $section) { $section.Add($Matches[1].ToLowerInvariant()) }
            }
        }
    }
    $delayDirectory=@($lines -match '^\s*[0-9A-F]+\s+\[\s*[0-9A-F]+\]\s+RVA \[size\] of Delay Import Directory\s*$')
    if (-not $imports.Count -or $delayDirectory.Count -ne 1 -or
        ($delayDirectory[0] -notmatch '^\s*0\s+\[\s*0\]' -and -not $delayed.Count)) {
        throw 'Could not inspect the formal executable import and delay-import tables.'
    }
    $runtime=@($imports.ToArray()+$delayed.ToArray() -match '^(?:api-ms-win-crt-|msvcp|msvcr|msvcm|vcruntime|vccorlib|concrt|ucrtbase)')
    if ($runtime.Count) { throw ('The formal executable imports a dynamic CRT: '+(($runtime | Sort-Object -Unique) -join ', ')) }
    return [ordered]@{imports=@($imports | Sort-Object -Unique);delayImports=@($delayed | Sort-Object -Unique)}
}

function Read-HudNativeBuildEvidence {
    param([string]$BuildRoot)
    $root=[IO.Path]::GetFullPath($BuildRoot).TrimEnd('\')+'\'
    $pending=[Collections.Generic.Queue[string]]::new()
    $seen=[Collections.Generic.HashSet[string]]::new([StringComparer]::OrdinalIgnoreCase)
    $results=[Collections.Generic.List[object]]::new()
    $pending.Enqueue((Join-Path $root 'WallpaperHUD.vcxproj'))
    while ($pending.Count) {
        $project=[IO.Path]::GetFullPath($pending.Dequeue())
        if (-not $project.StartsWith($root,[StringComparison]::OrdinalIgnoreCase)) {
            throw 'A formal native project references another build root.'
        }
        if (-not $seen.Add($project)) { continue }
        $directory=Split-Path -Parent $project
        [xml]$document=[IO.File]::ReadAllText($project)
        foreach ($reference in $document.SelectNodes("//*[local-name()='ItemGroup']/*[local-name()='ProjectReference' and @Include]")) {
            $pending.Enqueue([IO.Path]::Combine($directory,$reference.GetAttribute('Include')))
        }
        $release=@($document.SelectNodes("//*[local-name()='ItemDefinitionGroup']") | Where-Object {
            $_.GetAttribute('Condition').EndsWith("'Release|x64'",[StringComparison]::Ordinal)
        })
        if ($release.Count -ne 1) { throw 'A formal native project has no unique x64 Release settings.' }
        $compile=$release[0].SelectSingleNode("*[local-name()='ClCompile']")
        if ($null -eq $compile) { continue }
        $runtime=$compile.SelectSingleNode("*[local-name()='RuntimeLibrary']")
        $name=[IO.Path]::GetFileNameWithoutExtension($project)
        if ($null -eq $runtime -or $runtime.InnerText -cne 'MultiThreaded') {
            throw "A formal native target does not select /MT: $name"
        }
        $logRoot=Join-Path $directory "$name.dir\Release"
        $commandLogs=@(Get-ChildItem -LiteralPath $logRoot -Filter 'CL.command.1.tlog' -Recurse -File)
        if ($commandLogs.Count -ne 1) { throw "No unique compiler command log: $name" }
        $commands=@(Get-Content -LiteralPath $commandLogs[0].FullName | Where-Object { $_ -and -not $_.StartsWith('^') })
        if (-not $commands.Count) { throw "The native compiler command log is empty: $name" }
        foreach ($command in $commands) {
            $mode=[regex]::Matches($command,'(?i)(?:^|\s)/M[TD]d?(?=\s|$)')
            if ($mode.Count -ne 1 -or $mode[0].Value.Trim() -ine '/MT') {
                throw "A compiled command did not use the sole /MT mode: $name"
            }
        }
        $results.Add([ordered]@{
            target=$name
            project=$project.Substring($root.Length).Replace('\','/')
            runtimeLibrary=$runtime.InnerText
            compilerLog=$commandLogs[0].FullName.Substring($root.Length).Replace('\','/')
            compilerLogSha256=(Get-FileHash -LiteralPath $commandLogs[0].FullName -Algorithm SHA256).Hash.ToLowerInvariant()
            compilerCommands=$commands.Count
        })
    }
    foreach ($required in @('WallpaperHUD','wallpaper_hud_audio','wallpaper_hud_content_user',
        'wallpaper_hud_release_transport','wallpaper_hud_text')) {
        if ($required -cnotin @($results | ForEach-Object { $_.target })) { throw "Missing formal native target: $required" }
    }
    return $results.ToArray()
}

function Get-HudMinisignKeyFingerprint {
    param([string]$PublicKey)
    if (-not $PublicKey) { return $null }
    if ($PublicKey -cnotmatch '\ARW[A-Za-z0-9+/]{54}\z') { throw 'Expected a canonical Ed25519 Minisign public key.' }
    $bytes=[Convert]::FromBase64String($PublicKey)
    if ($bytes.Length -ne 42 -or $bytes[0] -ne 69 -or $bytes[1] -ne 100 -or
        [Convert]::ToBase64String($bytes) -cne $PublicKey) {
        throw 'Expected a canonical Ed25519 Minisign public key.'
    }
    # This is the same ASCII Base64-body fingerprint used by app_release.py.
    $body=[IO.MemoryStream]::new([Text.Encoding]::ASCII.GetBytes($PublicKey))
    try { return (Get-FileHash -InputStream $body -Algorithm SHA256).Hash.ToLowerInvariant() }
    finally { $body.Dispose() }
}

function Read-HudCompiledReleaseTrust {
    param([string]$BuildRoot,[string]$Cache,[string]$ContentCompilerLog)
    $configured=@{}
    foreach ($entry in @('HUD_APP_UPDATE_CHANNEL','HUD_APP_UPDATE_REPOSITORY','HUD_APP_UPDATE_REPOSITORY_ID',
        'HUD_PUBLIC_CONTENT_KEY')) {
        $rows=[regex]::Matches($Cache,('(?m)^'+$entry+':STRING=([^\r\n]*)\r?$'))
        if ($rows.Count -ne 1) { throw "Missing or repeated release CMake setting: $entry" }
        $configured[$entry]=$rows[0].Groups[1].Value
    }

    $policyFile=Join-Path $BuildRoot 'generated\hud_app_update_policy.hpp'
    $policy=[IO.File]::ReadAllText($policyFile)
    $channelLine=[regex]::Matches($policy,'(?m)^inline constexpr auto installedChannel = Channel::(stable|test);\r?$')
    $policyLine=[regex]::Matches($policy,
        '(?m)^[ \t]+return \{installedChannel, "([^"\r\n]+)", (0|[1-9][0-9]{0,15})ULL, "[^"\r\n]+", "[^"\r\n]+"\};\r?$')
    if ($channelLine.Count -ne 1 -or $policyLine.Count -ne 1) { throw 'Missing or ambiguous generated app update policy.' }
    $channel=$channelLine[0].Groups[1].Value
    $repository=$policyLine[0].Groups[1].Value
    $idText=$policyLine[0].Groups[2].Value
    $officialRepo='d-meloper/dmelopers-wallpaper-hud'
    $expectedRepo=if ($channel -ceq 'stable') { $officialRepo } else { $configured.HUD_APP_UPDATE_REPOSITORY }
    $expectedId=if ($configured.HUD_APP_UPDATE_REPOSITORY_ID) { $configured.HUD_APP_UPDATE_REPOSITORY_ID } else { '0' }
    if ($channel -cne $configured.HUD_APP_UPDATE_CHANNEL -or $repository -cne $expectedRepo -or
        $idText -cne $expectedId -or
        ($channel -ceq 'stable' -and $configured.HUD_APP_UPDATE_REPOSITORY -and
            $configured.HUD_APP_UPDATE_REPOSITORY -cne $officialRepo)) {
        throw 'Generated app update policy differs from the configured trust inputs.'
    }
    if ($repository -cnotmatch '\A[a-z0-9][a-z0-9-]{0,38}/[a-z0-9][a-z0-9_.-]{0,99}\z' -or $repository.EndsWith('.') -or
        ($channel -ceq 'test' -and ($repository -ceq $officialRepo -or
            $repository -cmatch '/dmelopers-wallpaper-hud-assets(-downloads)?\z' -or $configured.HUD_PUBLIC_CONTENT_KEY))) {
        throw 'The configured repository or content pin does not belong to this release channel.'
    }

    $commands=@(Get-Content -LiteralPath $ContentCompilerLog | Where-Object { $_ -and -not $_.StartsWith('^') })
    if (-not $commands.Count) { throw 'Missing public content compiler commands for the formal USER.' }
    foreach ($command in $commands) {
        $keyDefinition=[regex]::Matches($command,'(?:^|\s)/D\s+"HUD_PUBLIC_CONTENT_KEY=\\"((?:RW[A-Za-z0-9+/]{54})?)\\""(?=\s|$)')
        if ($keyDefinition.Count -ne 1 -or $keyDefinition[0].Groups[1].Value -cne $configured.HUD_PUBLIC_CONTENT_KEY -or
            $command -cnotmatch '(?:^|\s)/D\s+"?HUD_RELEASE_TRANSPORT_AVAILABLE=1"?(?=\s|$)') {
            throw 'The public content compiler trust definition differs from the configured pin.'
        }
    }

    $repoId=if ($idText -cne '0') { [long]$idText } else { $null }
    $contentFingerprint=Get-HudMinisignKeyFingerprint -PublicKey $configured.HUD_PUBLIC_CONTENT_KEY
    if ($null -ne $repoId -and ($repoId -gt 9007199254740991 -or
        (($channel -ceq 'stable') -ne ($repoId -eq 1488742530)))) {
        throw 'The compiled GitHub repository ID does not belong to the app update channel.'
    }
    $appUpdateTrust=if ($null -ne $repoId) {
        [ordered]@{channel=$channel;repository=$repository;repositoryId=$repoId;source='github-immutable-release'}
    }
    return [ordered]@{
        appUpdateTrust=$appUpdateTrust
        releaseTrust=[ordered]@{
            channel=$channel
            readyForPublication=[bool]($channel -ceq 'stable' -and $appUpdateTrust -and $contentFingerprint)
            app=[ordered]@{
                repository=$repository;repositoryId=if ($null -ne $repoId) { $idText } else { $null }
                source=if ($null -ne $repoId) { 'github-immutable-release' } else { $null }
            }
            content=[ordered]@{publicKeySha256=$contentFingerprint}
        }
        appPolicySha256=(Get-FileHash -LiteralPath $policyFile -Algorithm SHA256).Hash.ToLowerInvariant()
    }
}

function Write-HudUserCoreReceipt {
    param([string]$ProjectRoot,[string]$BuildRoot,[string]$Executable,$Toolchain)
    $nativeTargets=@(Read-HudNativeBuildEvidence -BuildRoot $BuildRoot)
    $cache=[IO.File]::ReadAllText((Join-Path $BuildRoot 'CMakeCache.txt'))
    $contentTarget=$nativeTargets | Where-Object { $_.target -ceq 'wallpaper_hud_content_user' }
    $trust=Read-HudCompiledReleaseTrust -BuildRoot $BuildRoot -Cache $cache `
        -ContentCompilerLog (Join-Path $BuildRoot $contentTarget.compilerLog)
    $toolset=[regex]::Match($cache,'(?m)^CMAKE_GENERATOR_TOOLSET:INTERNAL=([a-zA-Z0-9.,=]+)\r?$').Groups[1].Value
    [xml]$applicationProject=[IO.File]::ReadAllText((Join-Path $BuildRoot 'WallpaperHUD.vcxproj'))
    $sdk=$applicationProject.SelectSingleNode("//*[local-name()='WindowsTargetPlatformVersion']")
    if (-not $toolset -or $null -eq $sdk -or $sdk.InnerText -cnotmatch '^[0-9.]+$') {
        throw 'The formal build has no recognized Windows build toolchain.'
    }
    $installerChannel=if ($trust.releaseTrust.channel -ceq 'stable') {'official'} else {'test'}
    $loaderVersion=[regex]::Match($cache,'(?m)^HUD_RELEASE_WEBVIEW2_VERSION:INTERNAL=([0-9.]+)\r?$').Groups[1].Value
    $loaderHash=[regex]::Match($cache,'(?m)^HUD_RELEASE_WEBVIEW2_LOADER_SHA256:INTERNAL=([0-9a-f]{64})\r?$').Groups[1].Value
    $loader=(Get-Item -LiteralPath (Join-Path $ProjectRoot 'out\dependencies\webview2\build\native\x64\WebView2LoaderStatic.lib'))
    if (-not $loaderVersion -or -not $loaderHash -or
        (Get-FileHash -LiteralPath $loader.FullName -Algorithm SHA256).Hash.ToLowerInvariant() -cne $loaderHash) {
        throw 'The linked WebView2 static loader must still match the pinned SDK.'
    }
    $logs=@(Get-ChildItem -LiteralPath (Join-Path $BuildRoot 'WallpaperHUD.dir\Release') -Filter 'link.command.1.tlog' -Recurse -File)
    if ($logs.Count -ne 1) { throw 'No unique formal USER linker command log.' }
    $link=[IO.File]::ReadAllText($logs[0].FullName)
    $rustProject=[IO.File]::ReadAllText((Join-Path $BuildRoot 'wallpaper_hud_minisign_build.vcxproj'))
    $rustBuildScript=Get-Item -LiteralPath (Join-Path $ProjectRoot 'cmake\build-release-verifier.cmake')
    $rustBuild=[IO.File]::ReadAllText($rustBuildScript.FullName)
    $rustLibrary=Get-Item -LiteralPath (Join-Path $BuildRoot 'release-transport-rust\x86_64-pc-windows-msvc\release\hud_minisign.lib')
    $linkedLibraries=[Collections.Generic.HashSet[string]]::new([StringComparer]::OrdinalIgnoreCase)
    foreach ($argument in [regex]::Matches($link,'(?i)(?:^|\s)(?:"([^"\r\n]+\.lib)"|([^"\s]+\.lib))(?=\s|$)')) {
        $libraryPath=if ($argument.Groups[1].Success) {$argument.Groups[1].Value} else {$argument.Groups[2].Value}
        $null=$linkedLibraries.Add([IO.Path]::GetFullPath([IO.Path]::Combine($BuildRoot,$libraryPath)))
    }
    if ($linkedLibraries | Where-Object { [IO.Path]::GetFileName($_) -ieq 'wallpaper_hud_logging.lib' }) {
        throw 'The formal USER executable must not link the development diagnostics writer.'
    }
    if (-not $linkedLibraries.Contains($loader.FullName) -or -not $linkedLibraries.Contains($rustLibrary.FullName) -or
        $rustProject.Replace('/','\').IndexOf($rustBuildScript.FullName,[StringComparison]::OrdinalIgnoreCase) -lt 0 -or
        $rustBuild -cnotmatch 'target-feature=\+crt-static' -or
        $rustBuild -cnotmatch 'set\(ENV\{CARGO_ENCODED_RUSTFLAGS\}' -or
        $rustBuild -cnotmatch '--target\s+x86_64-pc-windows-msvc\s+--release\s+--locked' -or
        $link -match '(?i)(?:^|\s)/(?:NODEFAULTLIB|FORCE)(?=[:\s]|$)') {
        throw 'The formal linker command must use the pinned WebView2 and static Rust inputs without overriding CRT checks.'
    }
    $header=[IO.File]::ReadAllText((Join-Path $BuildRoot 'generated\hud_build_info.hpp'))
    $version=[regex]::Match($header,'inline constexpr char id\[\]="([0-9]+\.[0-9]+\.[0-9]+)";').Groups[1].Value
    $fingerprint=[regex]::Match($header,'inline constexpr char sourceFingerprint\[\]="([0-9a-f]{64})";').Groups[1].Value
    $compiler=[regex]::Match($header,'inline constexpr char compiler\[\]="([A-Za-z0-9.-]+)";').Groups[1].Value
    if (-not $version -or -not $fingerprint -or -not $compiler -or
        $header -cnotmatch 'inline constexpr char configuration\[\]="Release";' -or
        $header -cnotmatch 'inline constexpr bool distributionBuild=true;') {
        throw 'The formal executable build identity is missing or incomplete.'
    }
    $versionInfo=[Diagnostics.FileVersionInfo]::GetVersionInfo($Executable)
    if ($versionInfo.ProductVersion -cne $version) { throw 'Formal executable version resource differs from the build identity.' }

    $dumpbin=Join-Path $Toolchain.GeneratorInstance 'VC\Tools\MSVC\14.44.35207\bin\Hostx64\x64\dumpbin.exe'
    $stream=[IO.File]::Open($Executable,[IO.FileMode]::Open,[IO.FileAccess]::Read,[IO.FileShare]::Read)
    try {
        $imports=Read-HudStaticPeImports -Dumpbin $dumpbin -Executable $Executable
        $fileRecord=[ordered]@{
            name='WallpaperHUD.exe';source='Release/WallpaperHUD.exe'
            sizeBytes=$stream.Length;sha256=(Get-FileHash -InputStream $stream -Algorithm SHA256).Hash.ToLowerInvariant()
            imports=$imports.imports;delayImports=$imports.delayImports
        }
    } finally { $stream.Dispose() }
    $receipt=[ordered]@{
        schemaVersion=1;version=$version;architecture='win-x64';distributionBuild=$true;crt='static';channel=$installerChannel
        target='WallpaperHUD';configuration='Release';compiler=$compiler;sourceFingerprint=$fingerprint
        toolset=$toolset;windowsSdk=$sdk.InnerText
        appUpdateTrust=$trust.appUpdateTrust;releaseTrust=$trust.releaseTrust;appPolicySha256=$trust.appPolicySha256
        executable=$fileRecord;nativeTargets=@($nativeTargets | Sort-Object { $_.target })
        linkerLog=$logs[0].FullName.Substring(([IO.Path]::GetFullPath($BuildRoot).TrimEnd('\')+'\').Length).Replace('\','/')
        linkerLogSha256=(Get-FileHash -LiteralPath $logs[0].FullName -Algorithm SHA256).Hash.ToLowerInvariant()
        webView2StaticLoader=[ordered]@{version=$loaderVersion;sizeBytes=$loader.Length;sha256=$loaderHash}
        rustVerifier=[ordered]@{
            target='x86_64-pc-windows-msvc';targetFeature='+crt-static'
            source='release-transport-rust/x86_64-pc-windows-msvc/release/hud_minisign.lib';sizeBytes=$rustLibrary.Length
            sha256=(Get-FileHash -LiteralPath $rustLibrary.FullName -Algorithm SHA256).Hash.ToLowerInvariant()
            buildScriptSha256=(Get-FileHash -LiteralPath $rustBuildScript.FullName -Algorithm SHA256).Hash.ToLowerInvariant()
        }
        additionalNativeFiles=@()
    }
    $path=Join-Path $BuildRoot 'core-receipt.json'
    [IO.File]::WriteAllText($path+'.tmp',($receipt | ConvertTo-Json -Depth 10),[Text.UTF8Encoding]::new($false))
    [IO.File]::Move($path+'.tmp',$path)
    return $path
}

function Build-HudUserCore {
    param([string]$ProjectRoot,[string]$BuildRoot)
    $toolchain=Get-HudWindowsBuildToolchain
    $distributionValue=if ($Distribution) { 'ON' } else { 'OFF' }
    $buildMutex=New-HudBuildMutex -ProjectRoot $ProjectRoot
    $ownsBuildMutex=$false
    try {
        try { $ownsBuildMutex=$buildMutex.WaitOne(60000) } catch [Threading.AbandonedMutexException] { $ownsBuildMutex=$true }
        if (-not $ownsBuildMutex) { throw 'Another development build is still running.' }
        Push-Location -LiteralPath $ProjectRoot
        try {
            $query=Join-Path $BuildRoot '.cmake\api\v1\query'
            $null=[IO.Directory]::CreateDirectory($query)
            [IO.File]::WriteAllText((Join-Path $query 'codemodel-v2'),'')
            $configuration=@(
                '--preset','windows-image-probe','-B',$BuildRoot,"-DHUD_DISTRIBUTION_BUILD:BOOL=$distributionValue",
                "-DCMAKE_GENERATOR_INSTANCE:PATH=$($toolchain.GeneratorInstance)")
            if ($PublicContentKey) { $configuration+="-DHUD_PUBLIC_CONTENT_KEY:STRING=$PublicContentKey" }
            if ($Distribution) {
                $configuration+="-DHUD_APP_UPDATE_CHANNEL:STRING=$AppUpdateChannel"
                if ($AppUpdateRepository) { $configuration+="-DHUD_APP_UPDATE_REPOSITORY:STRING=$AppUpdateRepository" }
                if ($AppUpdateRepositoryId) { $configuration+="-DHUD_APP_UPDATE_REPOSITORY_ID:STRING=$AppUpdateRepositoryId" }
            }
            Invoke-CheckedTool -Executable $toolchain.Cmake -Stage 'Configure isolated user build' -Arguments $configuration
            Invoke-CheckedTool -Executable $toolchain.Cmake -Stage 'Build generic WallpaperHUD.exe' -Arguments @(
                '--build',$BuildRoot,'--config','Release','--parallel','12','--target','WallpaperHUD')
            $userExe=Join-Path $BuildRoot 'Release\WallpaperHUD.exe'
            if (-not (Test-Path -LiteralPath $userExe -PathType Leaf)) { throw 'Generic user executable was not produced.' }
            $receipt=if ($Distribution) { Write-HudUserCoreReceipt -ProjectRoot $ProjectRoot -BuildRoot $BuildRoot -Executable $userExe -Toolchain $toolchain }
            return [pscustomobject]@{Executable=$userExe;Receipt=$receipt}
        } finally { Pop-Location }
    } finally {
        if ($ownsBuildMutex) { $buildMutex.ReleaseMutex() }
        $buildMutex.Dispose()
    }
}

$projectRoot=[IO.Path]::GetFullPath((Join-Path $PSScriptRoot '..'))
$AppUpdateChannel=$AppUpdateChannel.ToLowerInvariant()
if (-not $Distribution -and ($PublicContentKey -or $AppUpdateChannel -cne 'stable' -or
    $AppUpdateRepository -or $AppUpdateRepositoryId)) {
    throw 'Release trust and channel options require a distribution build.'
}
if ($AppUpdateChannel -ceq 'test' -and $PublicContentKey) {
    throw 'An app-update test build cannot use the official public content key.'
}
$buildId=[Guid]::NewGuid().ToString('N')
$buildRoot=Join-Path $projectRoot "out\user-build\cmake\$buildId"
if (Test-Path -LiteralPath $buildRoot) { throw "Fresh output path already exists: $buildRoot" }
if ($PSCmdlet.ParameterSetName -eq 'Core') {
    $core=Build-HudUserCore -ProjectRoot $projectRoot -BuildRoot $buildRoot
    Write-Host "User core ready: $($core.Executable)"
    if ($core.Receipt) { $core.Receipt }
    return
}

$outputRoot=Join-Path $projectRoot "out\user-build\bundles\$buildId"
$candidateRoot=Join-Path $projectRoot "out\user-build\staging\$buildId"
foreach ($path in @($outputRoot,$candidateRoot)) {
    if (Test-Path -LiteralPath $path) { throw "Fresh output path already exists: $path" }
}
if ($PSCmdlet.ParameterSetName -eq 'StudioPreset') {
    $packageRoot=Join-Path $projectRoot "out\user-build\exports\$buildId"
    $bundle=Export-HudStudioBundle -ProjectRoot $projectRoot -SourceRoot $packageRoot
} else {
    $descriptorFile=Get-Item -LiteralPath $ExportDescriptor
    if ($descriptorFile.PSIsContainer -or $descriptorFile.Length -gt 16MB) { throw 'Invalid export descriptor file.' }
    $descriptorText=[IO.File]::ReadAllText($descriptorFile.FullName,[Text.UTF8Encoding]::new($false,$true))
    $bundle=Get-HudBundleDescriptor ($descriptorText | ConvertFrom-Json)
    $packageRoot=if ($ExportRoot) { [IO.Path]::GetFullPath($ExportRoot) } else { $descriptorFile.DirectoryName }
}
Add-Type -AssemblyName System.IO.Compression
$contentRoot=Join-Path $candidateRoot 'content'
$preset=Copy-HudBundlePackage -SourceRoot $packageRoot -ContentRoot $contentRoot -Kind preset -Entry $bundle.preset
$assetIds=[Collections.Generic.HashSet[string]]::new([StringComparer]::OrdinalIgnoreCase)
$assets=@(foreach ($entry in $bundle.assets) {
    $pin=Copy-HudBundlePackage -SourceRoot $packageRoot -ContentRoot $contentRoot -Kind asset -Entry $entry
    if (-not $assetIds.Add($pin.assetId)) { throw "Bundle repeats the asset ID: $($pin.assetId)" }
    $pin
})
$core=Build-HudUserCore -ProjectRoot $projectRoot -BuildRoot $buildRoot
if ($bundle.PSObject.Properties['builtinAssets']) {
    $requiredBuiltin=$bundle.builtinAssets[0]
    $embeddedBuiltin=Get-Content -LiteralPath (Join-Path $buildRoot 'builtin-assets\pin.json') -Raw -Encoding UTF8 | ConvertFrom-Json
    if ($assetIds.Contains($requiredBuiltin.assetId) -or $embeddedBuiltin.assetId -cne $requiredBuiltin.assetId -or
        $embeddedBuiltin.devRevision -cne $requiredBuiltin.devRevision -or $embeddedBuiltin.hash -cne $requiredBuiltin.hash) {
        throw 'The USER executable does not provide the exact built-in asset required by this preset.'
    }
}
Copy-Item -LiteralPath $core.Executable -Destination (Join-Path $candidateRoot 'WallpaperHUD.exe')
$manifest=[ordered]@{
    format='WallpaperHUD.Bundle'
    version=2
    buildId=$buildId
    preset=$preset
    assets=$assets
}
if ($bundle.PSObject.Properties['builtinAssets']) { $manifest.builtinAssets=$bundle.builtinAssets }
[IO.File]::WriteAllText((Join-Path $contentRoot 'bundle.json'),
    ($manifest | ConvertTo-Json -Depth 64),[Text.UTF8Encoding]::new($false))
$null=New-Item -ItemType Directory -Path (Split-Path -Parent $outputRoot) -Force
[IO.Directory]::Move($candidateRoot,$outputRoot)
Write-Host "User build ready: $outputRoot"
