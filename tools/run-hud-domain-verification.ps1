<#
.SYNOPSIS
Selects the headless native and Node checks used for the domain refactor.
.DESCRIPTION
List shows exact cases, their build targets and availability. Snapshot records
inputs before a coordinated native build. Seal uses that build's successful MSBuild
log and linked executable identities. Run requires a seal for native checks.
A seal does not replace review of the build log for actual compilation of
affected translation units, especially after copying older source timestamps.
The runner never starts a product executable, runs CTest or installs packages.
#>
[CmdletBinding()]
param(
    [ValidateSet('List','Snapshot','Seal','Run')][string]$Mode='List',
    [string[]]$Case,
    [string]$ProjectRoot=(Join-Path $PSScriptRoot '..'),
    [string]$BuildRoot,
    [ValidateSet('Release','Debug','RelWithDebInfo','MinSizeRel')][string]$Configuration='Release',
    [string]$EvidenceRoot,
    [string]$BuildLog,
    [int]$BuildExitCode,
    [string]$BuildReceipt
)

Set-StrictMode -Version Latest
$ErrorActionPreference='Stop'

$nativeCases=[ordered]@{
    NativeAssetUpdateAll=@{targets=@('NativeAssetUpdateAllFixtureSetup','NativeAssetUpdateAllTests'); fixture='asset-update'}
    NativeAssetPresetRoundTrip=@{targets=@('NativeAssetUpdateAllFixtureSetup','NativeAssetUpdateAllTests'); fixture='asset-preset-roundtrip'}
    NativeUserLibraryTests=@{
        targets=@('NativeUserLibraryFixtureSetup','NativeUserLibraryTests')
        unavailableReason='its retained fixture uses removed model fields such as sharedVariables'
        alternatives=@('NativeAssetUpdateAll','NativeAssetPresetRoundTrip')
    }
    NativeStudioStaggeredShow=@{targets=@('NativeStudioSeparationTests'); fixture='studio-staggered'}
    HudSlotDragContentTests=@{targets=@('HudSlotDragContentTests'); fixture='slot-drag'}
    HudSlotDragEditExposure=@{targets=@('HudSlotDragContentTests'); fixture='slot-drag'; mode='--edit-exposure-only'}
    HudSlotDragHotbarActions=@{targets=@('HudSlotDragContentTests'); fixture='slot-drag'; mode='--hotbar-actions'}
    HudSlotDragOriginAuthority=@{targets=@('HudSlotDragContentTests'); fixture='slot-drag'; mode='--slot-origin-authority'}
    HudSlotDragForeignInertAlias=@{targets=@('HudSlotDragContentTests'); fixture='slot-drag'; mode='--foreign-inert-alias'}
    CanvasContextMenuTests=@{targets=@('CanvasContextMenuTests')}
    HierarchyPointerSelectionTests=@{targets=@('HierarchyPointerSelectionTests')}
    EditorRenderOrderTests=@{targets=@('EditorRenderOrderTests')}
    RenderCompositionCacheTests=@{targets=@('RenderCompositionCacheTests')}
    SettingsLoadStateTests=@{targets=@('SettingsLoadStateTests')}
    ItemSurfacePresentationRegressionTests=@{targets=@('ItemSurfacePresentationRegressionTests')}
    SceneSnapshotPersistenceTests=@{targets=@('SceneSnapshotPersistenceTests'); fixture='isolated'}
    EditModeSceneTests=@{targets=@('EditModeSceneTests')}
    DetailSceneTests=@{targets=@('DetailSceneTests')}
    EditOriginAssetTests=@{targets=@('EditOriginAssetTests'); fixture='project'}
    InteractiveUserEditRuntimeTests=@{targets=@('InteractiveUserEditRuntimeTests'); fixture='interactive-user-runtime'}
    ObjectEditorImageGalleryTests=@{targets=@('ObjectEditorImageGalleryTests'); fixture='project-and-isolated'}
}
$nodeCases=[ordered]@{
    InteractiveUserEditUi='tests/interactive_user_edit_ui_tests.mjs'
    NativePresentationUi='tests/native_presentation_ui_tests.mjs'
    ObjectEditorCloseUi='tests/object_editor_close_ui_tests.mjs'
    ObjectEditorGalleryUi='tests/object_editor_gallery_ui_tests.mjs'
    ObjectEditorGroupPrefabUi='tests/object_editor_group_prefab_ui_tests.mjs'
}
if ($Mode -eq 'List') {
    foreach ($name in $nativeCases.Keys) {
        $test=$nativeCases[$name]
        $availability=if ($test['unavailableReason']) { 'Historical (unavailable)' } else { 'Available' }
        [pscustomobject]@{
            Case=$name; Kind='native'; Targets=($test.targets -join ' ')
            Availability=$availability; Alternatives=($test['alternatives'] -join ', ')
        }
    }
    foreach ($name in $nodeCases.Keys) {
        [pscustomobject]@{ Case=$name; Kind='node'; Targets=$nodeCases[$name]; Availability='Available'; Alternatives='' }
    }
    return
}

$selected=@($Case | Where-Object { $_ } | Select-Object -Unique)
if ($Mode -ne 'Seal' -and !$selected.Count) { throw 'Select exact case names from -Mode List.' }
foreach ($name in $selected) {
    if ($nativeCases.Contains($name)) {
        $test=$nativeCases[$name]
        if ($Mode -ne 'Seal' -and $test['unavailableReason']) {
            throw "Historical case '$name' is unavailable because $($test['unavailableReason']). Select $($test['alternatives'] -join ' or ')."
        }
    } elseif (!$nodeCases.Contains($name)) {
        throw "Unknown verification case: $name"
    }
}

function Get-OrdinaryPath([string]$Path) {
    if (-not $Path -or $Path -notmatch '^(?:[a-z]:[\\/]|\\\\[^\\]+\\[^\\]+)') {
        throw 'An absolute path is required.'
    }
    $full=[IO.Path]::GetFullPath($Path)
    for ($ancestor=$full; $ancestor; $ancestor=[IO.Path]::GetDirectoryName($ancestor)) {
        $item=Get-Item -LiteralPath $ancestor -Force -ErrorAction SilentlyContinue
        if ($item -and ($item.Attributes -band [IO.FileAttributes]::ReparsePoint)) {
            throw "Verification cannot use a redirected path: $ancestor"
        }
    }
    return $full
}

function Test-Within([string]$Parent,[string]$Child) {
    return $Child.StartsWith($Parent.TrimEnd('\','/')+'\',[StringComparison]::OrdinalIgnoreCase)
}

function Get-Identity([string]$Path) {
    $item=Get-Item -LiteralPath $Path -ErrorAction Stop
    if ($item.PSIsContainer -or ($item.Attributes -band [IO.FileAttributes]::ReparsePoint)) {
        throw "Expected a regular file: $Path"
    }
    $stream=[IO.File]::OpenRead($item.FullName)
    $sha=$null
    try {
        $sha=[Security.Cryptography.SHA256]::Create()
        $digest=([BitConverter]::ToString($sha.ComputeHash($stream))).Replace('-','')
        return [ordered]@{
            path=$item.FullName
            size=$stream.Length
            sha256=$digest
            lastWriteUtc=$item.LastWriteTimeUtc.ToString('O')
        }
    } finally {
        if ($sha) { $sha.Dispose() }
        $stream.Dispose()
    }
}

function Write-NewJson([string]$Path,$Object) {
    $bytes=[Text.UTF8Encoding]::new($false).GetBytes(($Object | ConvertTo-Json -Depth 12))
    $file=[IO.File]::Open($Path,[IO.FileMode]::CreateNew,[IO.FileAccess]::Write)
    try { $file.Write($bytes,0,$bytes.Length) } finally { $file.Dispose() }
}

function Get-Manifest([string]$Root,[string[]]$Directories,[string[]]$SelectedFiles) {
    [string[]]$paths=@(
        foreach ($directory in $Directories) {
            $base=Join-Path $Root $directory
            if (Test-Path -LiteralPath $base -PathType Container) {
                Get-ChildItem -LiteralPath $base -File -Recurse -Force | ForEach-Object FullName
            }
        }
        foreach ($filename in $SelectedFiles) { Join-Path $Root $filename }
    )
    $hashes=[Collections.Generic.List[string]]::new()
    [Array]::Sort($paths,[StringComparer]::Ordinal)
    $files=@(foreach ($file in $paths) {
        $value=Get-Identity $file
        $relative=$value.path.Substring($Root.TrimEnd('\','/').Length+1).Replace('\','/')
        $hashes.Add($relative+':'+$value.sha256+[char]10)
        [pscustomobject]@{ path=$relative; sha256=$value.sha256; size=$value.size }
    })
    $sha=[Security.Cryptography.SHA256]::Create()
    try {
        $digest=([BitConverter]::ToString($sha.ComputeHash([Text.Encoding]::UTF8.GetBytes(($hashes -join ''))))).Replace('-','')
        return [ordered]@{ sha256=$digest; files=$files }
    } finally { $sha.Dispose() }
}

function Get-InputManifest {
    $contentRoots=@(foreach ($group in @('assets','presets')) {
        $parent=Join-Path $ProjectRoot ('content/'+$group)
        if (Test-Path -LiteralPath $parent -PathType Container) {
            foreach ($entry in (Get-ChildItem -LiteralPath $parent -Directory)) {
                'content/'+$group+'/'+$entry.Name+'/revisions/r1.dev.40'
            }
        }
    })
    $paths=@('CMakeLists.txt','CMakePresets.json','ui/index.html','ui/package.json','ui/package-lock.json',
        'ui/tsconfig.json','ui/uno.config.ts','ui/vite.config.ts','ui/NOTICES.md')
    foreach ($tool in @('tools/hud-node-test-loader.mjs','tools/settings-ui-build.ps1')) {
        if (Test-Path -LiteralPath (Join-Path $ProjectRoot $tool) -PathType Leaf) { $paths+=$tool }
    }
    return Get-Manifest $ProjectRoot (@('src','cmake','contracts','tests','ui/src','ui/public')+$contentRoots) $paths
}

function Get-NodeInputs {
    $paths=@($nodeCases.Values)+@('ui/package.json','ui/package-lock.json','ui/tsconfig.json',
        'content/assets/sponge-hud/revisions/r1.dev.40/object-editor-layouts.json')
    foreach ($file in @('tools/hud-node-test-loader.mjs','ui/node_modules/.wallpaper-hud-ci',
        'ui/node_modules/typescript/package.json','ui/node_modules/@vue/compiler-sfc/package.json',
        'ui/node_modules/vue/package.json')) {
        if (Test-Path -LiteralPath (Join-Path $ProjectRoot $file) -PathType Leaf) { $paths+=$file }
    }
    return Get-Manifest $ProjectRoot @('ui/src','contracts') $paths
}

function Get-EmbeddedBundle {
    # The NativeProbeTestHost consumes the native inline settings bundle.
    $paths=@()
    $inline=Join-Path $ProjectRoot 'ui/dist/index.html'
    if (Test-Path -LiteralPath $inline -PathType Leaf) { $paths+='ui/dist/index.html' }
    return Get-Manifest $ProjectRoot @() $paths
}

function Assert-BuildBinding {
    if (-not ((Test-Within (Join-Path $ProjectRoot 'out') $BuildRoot) -or
        (Test-Within (Join-Path $ProjectRoot '.cache') $BuildRoot))) {
        throw 'The isolated build must be below the selected checkout out or cache directory.'
    }
    $cache=Get-Content -LiteralPath (Join-Path $BuildRoot 'CMakeCache.txt') -Raw -Encoding UTF8
    $configuredSourceRoot=[regex]::Match($cache,'(?m)^CMAKE_HOME_DIRECTORY:INTERNAL=([^\r\n]+)').Groups[1].Value
    $directory=[regex]::Match($cache,'(?m)^CMAKE_CACHEFILE_DIR:INTERNAL=([^\r\n]+)').Groups[1].Value
    if ((Get-OrdinaryPath $configuredSourceRoot) -ine $ProjectRoot -or (Get-OrdinaryPath $directory) -ine $BuildRoot -or
        $cache -notmatch '(?m)^HUD_DISTRIBUTION_BUILD:BOOL=OFF\r?$') {
        throw 'CMake cache does not describe the selected checkout and a development build.'
    }
}

function Get-TargetPath([string]$Target) {
    return Join-Path (Join-Path $BuildRoot $Configuration) ($Target+'.exe')
}

$ProjectRoot=(Get-OrdinaryPath $ProjectRoot).TrimEnd('\','/')
$EvidenceRoot=Get-OrdinaryPath $EvidenceRoot
foreach ($required in @('CMakeLists.txt','contracts/content/source.json')) {
    if (-not (Test-Path -LiteralPath (Join-Path $ProjectRoot $required) -PathType Leaf)) {
        throw "Not a Wallpaper HUD checkout: $ProjectRoot"
    }
}

$targets=@(foreach ($name in $selected) {
    if ($nativeCases.Contains($name)) { $nativeCases[$name].targets }
})
$targets=@($targets | Select-Object -Unique)
if ($Mode -ne 'Run' -or $targets.Count) {
    $BuildRoot=(Get-OrdinaryPath $BuildRoot).TrimEnd('\','/')
    Assert-BuildBinding
}

if ($Mode -eq 'Snapshot') {
    if (!$targets.Count) { throw 'A native build snapshot needs at least one native case.' }
    if (Test-Path -LiteralPath $EvidenceRoot) { throw "Evidence directory already exists: $EvidenceRoot" }
    $inputs=Get-InputManifest
    $null=New-Item -ItemType Directory -Path $EvidenceRoot
    Write-NewJson (Join-Path $EvidenceRoot 'build-inputs.json') ([ordered]@{
        projectRoot=$ProjectRoot; buildRoot=$BuildRoot; configuration=$Configuration; targets=$targets
        inputs=$inputs; startedUtc=[DateTimeOffset]::UtcNow.ToString('O')
    })
    return
}

if ($Mode -eq 'Seal') {
    if (-not $PSBoundParameters.ContainsKey('BuildExitCode') -or $BuildExitCode -ne 0) {
        throw 'Seal requires the observed successful build exit code.'
    }
    $inputPath=Join-Path $EvidenceRoot 'build-inputs.json'
    $snapshot=Get-Content -LiteralPath $inputPath -Raw -Encoding UTF8 | ConvertFrom-Json
    $inputs=Get-InputManifest
    if ($snapshot.projectRoot -ine $ProjectRoot -or $snapshot.buildRoot -ine $BuildRoot -or
        $snapshot.configuration -cne $Configuration -or $snapshot.inputs.sha256 -cne $inputs.sha256) {
        throw 'The build consumed a different source, path or configuration from the recorded inputs.'
    }
    $buildLogIdentity=Get-Identity (Get-OrdinaryPath $BuildLog)
    if ([DateTimeOffset]$buildLogIdentity.lastWriteUtc -lt [DateTimeOffset]$snapshot.startedUtc) {
        throw 'The build log predates the recorded inputs.'
    }
    $log=(Get-Content -LiteralPath $buildLogIdentity.path -Raw -Encoding UTF8).Replace('/','\')
    $allowedTargets=@($nativeCases.Values | ForEach-Object { $_.targets })
    $artifacts=@(foreach ($target in $snapshot.targets) {
        if ($allowedTargets -cnotcontains $target) { throw "The snapshot names an unapproved executable: $target" }
        $file=Get-Identity (Get-TargetPath $target)
        $linkRecord=$target+'.vcxproj -> '+$file.path
        if ([DateTimeOffset]$file.lastWriteUtc -lt [DateTimeOffset]$snapshot.startedUtc -or
            $log.IndexOf($linkRecord,[StringComparison]::OrdinalIgnoreCase) -lt 0) {
            throw "No fresh linked executable matches the observed build output: $target"
        }
        [pscustomobject]@{ target=$target; file=$file }
    })
    if (!$artifacts.Count) { throw 'The snapshot does not contain native verification targets.' }
    $logCopy=Join-Path $EvidenceRoot 'observed-build.log'
    if ($buildLogIdentity.path -ine $logCopy) {
        [IO.File]::Copy($buildLogIdentity.path,$logCopy)
        if ((Get-Identity $logCopy).sha256 -cne $buildLogIdentity.sha256) {
            throw 'The observed build log changed during collection.'
        }
    }
    $header=Join-Path $BuildRoot 'generated/hud_build_info.hpp'
    $buildInfo=if (Test-Path -LiteralPath $header -PathType Leaf) { Get-Identity $header }
    Write-NewJson (Join-Path $EvidenceRoot 'build-receipt.json') ([ordered]@{
        projectRoot=$ProjectRoot; buildRoot=$BuildRoot; configuration=$Configuration; inputs=$inputs.sha256
        bundle=(Get-EmbeddedBundle); artifacts=$artifacts; buildLog=(Get-Identity $logCopy); buildExitCode=$BuildExitCode; buildInfo=$buildInfo
        cache=(Get-Identity (Join-Path $BuildRoot 'CMakeCache.txt')); snapshot=(Get-Identity $inputPath)
        sealedUtc=[DateTimeOffset]::UtcNow.ToString('O')
    })
    return
}

if (Test-Path -LiteralPath $EvidenceRoot) { throw "Evidence directory already exists: $EvidenceRoot" }
$inputs=if ($targets.Count) { Get-InputManifest } else { Get-NodeInputs }
$bundle=if ($targets.Count) { Get-EmbeddedBundle }
$sealedArtifacts=@{}
if ($targets.Count) {
    $receiptPath=Get-OrdinaryPath $BuildReceipt
    $receipt=Get-Content -LiteralPath $receiptPath -Raw -Encoding UTF8 | ConvertFrom-Json
    $cache=Get-Identity (Join-Path $BuildRoot 'CMakeCache.txt')
    if ($receipt.projectRoot -ine $ProjectRoot -or $receipt.buildRoot -ine $BuildRoot -or
        $receipt.configuration -cne $Configuration -or $receipt.inputs -cne $inputs.sha256 -or
        $receipt.bundle.sha256 -cne $bundle.sha256 -or $receipt.cache.sha256 -cne $cache.sha256) {
        throw 'Build receipt does not match the current source, bundle, or CMake configuration.'
    }
    foreach ($target in $targets) {
        $matched=@($receipt.artifacts | Where-Object { $_.target -ceq $target })
        if ($matched.Count -ne 1) { throw "Build receipt does not cover $target." }
        $sealedArtifacts[$target]=$matched[0].file
    }
}

$node=if (@($selected | Where-Object { $nodeCases.Contains($_) }).Count) {
    (Get-Command node.exe -CommandType Application -ErrorAction Stop | Select-Object -First 1).Source
}
$null=New-Item -ItemType Directory -Path $EvidenceRoot
$fixtureParent=Get-OrdinaryPath (Join-Path $ProjectRoot 'out/ns')
$token=[Guid]::NewGuid().ToString('N').Substring(0,10)
$sandbox=Get-OrdinaryPath (Join-Path $fixtureParent ('domain-'+$token))
if (-not (Test-Within $fixtureParent $sandbox) -or (Test-Path -LiteralPath $sandbox)) {
    throw 'Verification must own a fresh out/ns fixture.'
}
$scratch=Join-Path $sandbox 'tmp'
$null=[IO.Directory]::CreateDirectory($scratch)
$results=[Collections.Generic.List[object]]::new()

function Invoke-CaseProcess([string]$Label,[string]$Executable,[string[]]$Arguments,[int]$Timeout) {
    $argsQuoted=foreach ($argument in $Arguments) {
        if ($argument.Contains('"')) { throw 'A fixture argument cannot contain a quote.' }
        '"' + ($argument -replace '\\+$','$0$0') + '"'
    }
    $logName=Join-Path $EvidenceRoot $Label
    $start=[Diagnostics.ProcessStartInfo]::new()
    $start.FileName=$Executable
    $start.Arguments=$argsQuoted -join ' '
    $start.WorkingDirectory=$ProjectRoot
    $start.UseShellExecute=$false
    $start.CreateNoWindow=$true
    $start.RedirectStandardOutput=$true
    $start.RedirectStandardError=$true
    $start.StandardOutputEncoding=[Text.Encoding]::UTF8
    $start.StandardErrorEncoding=[Text.Encoding]::UTF8
    $start.EnvironmentVariables['TEMP']=$scratch
    $start.EnvironmentVariables['TMP']=$scratch
    $start.EnvironmentVariables['DMH_SETTINGS_DEV_URL']=''
    $identity=Get-Identity $Executable
    $target=[IO.Path]::GetFileNameWithoutExtension($Executable)
    if ($sealedArtifacts.ContainsKey($target)) {
        $sealed=$sealedArtifacts[$target]
        if ($sealed.path -ine $identity.path -or $sealed.sha256 -cne $identity.sha256 -or
            $sealed.size -ne $identity.size -or [DateTimeOffset]$sealed.lastWriteUtc -ne [DateTimeOffset]$identity.lastWriteUtc) {
            throw "The executable no longer matches its observed build: $target"
        }
    }
    $timer=[Diagnostics.Stopwatch]::StartNew()
    $process=[Diagnostics.Process]::Start($start)
    try {
        $stdout=$process.StandardOutput.ReadToEndAsync()
        $stderr=$process.StandardError.ReadToEndAsync()
        $timedOut=-not $process.WaitForExit($Timeout*1000)
        if ($timedOut -and -not $process.HasExited) {
            # The retained Process object belongs to this explicit fixture launch.
            $process.Kill()
            if (-not $process.WaitForExit(10000)) { throw "Fixture process did not stop: $Label" }
        }
        if (-not [Threading.Tasks.Task]::WaitAll([Threading.Tasks.Task[]]@($stdout,$stderr),10000)) {
            throw "Fixture output did not close: $Label"
        }
        [IO.File]::WriteAllText($logName+'.stdout.log',$stdout.Result,[Text.UTF8Encoding]::new($false))
        [IO.File]::WriteAllText($logName+'.stderr.log',$stderr.Result,[Text.UTF8Encoding]::new($false))
        $results.Add([ordered]@{ case=$Label; executable=$identity; arguments=@($Arguments)
            exitCode=$process.ExitCode; timedOut=$timedOut; elapsedMs=$timer.ElapsedMilliseconds })
        return (-not $timedOut -and $process.ExitCode -eq 0)
    } finally { $process.Dispose() }
}

function Invoke-NativeCase([string]$Name) {
    $test=$nativeCases[$Name]
    $fixture=[string]$test['fixture']
    $path=Join-Path $sandbox $Name
    switch ($fixture) {
        'asset-update' {
            $path=Join-Path $sandbox 'native-asset-update-all-pair'
            $passes=Invoke-CaseProcess ($Name+'-setup') (Get-TargetPath $test.targets[0]) @($path) 120
            if ($passes) { $passes=Invoke-CaseProcess ($Name+'-user') (Get-TargetPath $test.targets[1]) @($path) 120 }
            $reports=@('setup-report.json','user-report.json')
        }
        'asset-preset-roundtrip' {
            $path=Join-Path $sandbox 'native-asset-update-all-preset-roundtrip'
            $passes=Invoke-CaseProcess ($Name+'-setup') (Get-TargetPath $test.targets[0]) @('--preset-roundtrip',$path) 120
            if ($passes) { $passes=Invoke-CaseProcess ($Name+'-user') (Get-TargetPath $test.targets[1]) @('--preset-roundtrip',$path) 120 }
            if ($passes) { $passes=Invoke-CaseProcess ($Name+'-cold') (Get-TargetPath $test.targets[1]) @('--preset-roundtrip-cold',$path) 120 }
            $reports=@('setup-report.json','user-report.json','cold-report.json')
        }
        default {
            $arguments=@()
            switch ($fixture) {
                'slot-drag' { $arguments=@($ProjectRoot,$path); if ($test['mode']) { $arguments+=$test['mode'] } }
                'studio-staggered' { $arguments=@('--staggered-show',$path) }
                'isolated' { $arguments=@($path) }
                'interactive-user-runtime' {
                    $path=Join-Path $sandbox 'interactive-user-edit-runtime-check'
                    $arguments=@($path)
                }
                'project' { $arguments=@($ProjectRoot) }
                'project-and-isolated' { $arguments=@($ProjectRoot,$path); $null=[IO.Directory]::CreateDirectory($path) }
            }
            $passes=Invoke-CaseProcess $Name (Get-TargetPath $test.targets[0]) $arguments 360
            $reports=@('result.json')
        }
    }
    foreach ($report in $reports) {
        $source=Join-Path $path $report
        if (Test-Path -LiteralPath $source -PathType Leaf) {
            [IO.File]::Copy((Get-OrdinaryPath $source),(Join-Path $EvidenceRoot ($Name+'-'+$report)))
        }
    }
    return $passes
}

$passed=$true
$failure=$null
$cleaned=$false
try {
    foreach ($name in $selected) {
        Write-Host "Running $name"
        $success=if ($nativeCases.Contains($name)) { Invoke-NativeCase $name }
            else { Invoke-CaseProcess $name $node @((Join-Path $ProjectRoot $nodeCases[$name])) 120 }
        if (-not $success) { $passed=$false }
    }
} catch {
    $failure=$_.Exception.Message
    $passed=$false
} finally {
    try {
        $sandbox=Get-OrdinaryPath $sandbox
        if (-not (Test-Within $fixtureParent $sandbox) -or (Split-Path -Leaf $sandbox) -cne ('domain-'+$token) -or
            @(Get-ChildItem -LiteralPath $sandbox -Recurse -Force | Where-Object { $_.Attributes -band [IO.FileAttributes]::ReparsePoint }).Count) {
            throw 'Refusing cleanup of an unowned or redirected fixture directory.'
        }
        Remove-Item -LiteralPath $sandbox -Recurse -Force
        $cleaned=-not (Test-Path -LiteralPath $sandbox)
    } catch {
        Write-Warning ("Fixture cleanup failed: "+$_.Exception.Message)
    }
    $receiptIdentity=if ($targets.Count) { Get-Identity $receiptPath }
    Write-NewJson (Join-Path $EvidenceRoot 'run.json') ([ordered]@{
        passed=$passed; failure=$failure; projectRoot=$ProjectRoot; inputs=$inputs; bundle=$bundle
        buildReceipt=$receiptIdentity; runner=(Get-Identity $PSCommandPath); runs=@($results.ToArray())
        cleaned=$cleaned; fixtureRoot=$sandbox
    })
}
if (-not $passed -or -not $cleaned) { throw "Verification or fixture cleanup was incomplete. See $EvidenceRoot." }
