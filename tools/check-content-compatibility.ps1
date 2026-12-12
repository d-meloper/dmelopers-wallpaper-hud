[CmdletBinding()]
param(
    [Alias('CandidateRoot')][string]$CompatibilityCandidateRoot,
    [Alias('ReportPath')][string]$CompatibilityReportPath,
    [Alias('BaselineRoot')][string]$CompatibilityBaselineRoot,
    [Alias('WriterReport')][string]$CompatibilityWriterReport
)

Set-StrictMode -Version Latest
$ErrorActionPreference='Stop'
$script:HudCompatibilityRunnerPath=$PSCommandPath

function ConvertTo-HudCompatibilityIoPath {
    param([string]$Path)
    if ($Path.StartsWith('\\?\',[StringComparison]::Ordinal)) { return $Path }
    $full=[IO.Path]::GetFullPath($Path)
    if ($full.StartsWith('\\',[StringComparison]::Ordinal)) { return '\\?\UNC\'+$full.Substring(2) }
    return '\\?\'+$full
}
function Write-HudCompatibilityJson {
    param([string]$Path,$Value)
    $null=[IO.Directory]::CreateDirectory((ConvertTo-HudCompatibilityIoPath ([IO.Path]::GetDirectoryName($Path))))
    [IO.File]::WriteAllText((ConvertTo-HudCompatibilityIoPath $Path),(ConvertTo-Json -InputObject $Value -Depth 100),[Text.UTF8Encoding]::new($false))
}
function Read-HudCompatibilityJson {
    param([string]$Path)
    return ([IO.File]::ReadAllText((ConvertTo-HudCompatibilityIoPath $Path),[Text.Encoding]::UTF8) | ConvertFrom-Json)
}
function Get-HudCompatibilityHash {
    param([string]$Path)
    return (Get-FileHash -LiteralPath (ConvertTo-HudCompatibilityIoPath $Path) -Algorithm SHA256).Hash.ToLowerInvariant()
}
function Get-HudCompatibilityDigest {
    param($Value)
    $text=ConvertTo-Json -InputObject $Value -Depth 100 -Compress
    $hasher=[Security.Cryptography.SHA256]::Create()
    try { return ([BitConverter]::ToString($hasher.ComputeHash([Text.Encoding]::UTF8.GetBytes($text)))).Replace('-','').ToLowerInvariant() }
    finally { $hasher.Dispose() }
}
function Resolve-HudCompatibilityChild {
    param([string]$Root,[string]$Relative)
    if (-not $Relative -or [IO.Path]::IsPathRooted($Relative) -or
        ($Relative -split '[/\\]' | Where-Object { $_ -eq '..' -or $_ -eq '.' -or $_ -eq '' })) {
        throw 'Compatibility data contains an invalid relative path.'
    }
    $prefix=[IO.Path]::GetFullPath($Root).TrimEnd('\')+'\'
    $resolved=[IO.Path]::GetFullPath((Join-Path $Root $Relative))
    if (-not $resolved.StartsWith($prefix,[StringComparison]::OrdinalIgnoreCase)) { throw 'Compatibility data escaped its root.' }
    return $resolved
}
function Get-HudCompatibilityInventory {
    param([string]$Root)
    $rootPath=[IO.Path]::GetFullPath($Root).TrimEnd('\')
    $ioRoot=ConvertTo-HudCompatibilityIoPath $rootPath
    $rootItem=[IO.DirectoryInfo]::new($ioRoot)
    if (-not $rootItem.Exists -or ($rootItem.Attributes -band [IO.FileAttributes]::ReparsePoint)) {
        throw 'Compatibility root must be a regular directory.'
    }
    $files=[Collections.Generic.Dictionary[string,string]]::new([StringComparer]::Ordinal)
    $windowsNames=[Collections.Generic.HashSet[string]]::new([StringComparer]::OrdinalIgnoreCase)
    $directories=[Collections.Generic.Stack[IO.DirectoryInfo]]::new()
    $directories.Push($rootItem)
    while ($directories.Count) {
        foreach ($item in $directories.Pop().EnumerateFileSystemInfos()) {
            if ($item.Attributes -band [IO.FileAttributes]::ReparsePoint) {
                throw 'Compatibility inputs cannot contain reparse points.'
            }
            if ($item.Attributes -band [IO.FileAttributes]::Directory) { $directories.Push([IO.DirectoryInfo]::new($item.FullName));continue }
            $relative=$item.FullName.Substring($ioRoot.Length+1).Replace('\','/')
            if (-not $windowsNames.Add($relative)) { throw 'Compatibility paths collide on Windows.' }
            $files[$relative]=$item.FullName
        }
    }
    $names=[string[]]@($files.Keys)
    [Array]::Sort($names,[StringComparer]::Ordinal)
    foreach ($name in $names) {
        [pscustomobject][ordered]@{path=$name;sha256=(Get-HudCompatibilityHash $files[$name])}
    }
}
function Invoke-HudCompatibilityCase {
    param([string]$Executable,[string]$Mode,[string]$ProfileRoot,[string]$WorkRoot,
        [string]$Bundle,[string]$Expected,[string]$WriterProfileRoot,[string]$WriterVersion)
    $id=[Guid]::NewGuid().ToString('N')
    $requestPath=Join-Path $WorkRoot ($id+'.case.json')
    $replyPath=Join-Path $WorkRoot ($id+'.result.json')
    $request=[ordered]@{format='WallpaperHUD.CompatibilityCase';version=1;requestId=$id;mode=$Mode;
        workRoot=$WorkRoot;profileRoot=$ProfileRoot;report=$replyPath}
    if ($Bundle) { $request.bundle=$Bundle }
    if ($Expected) { $request.expected=$Expected }
    if ($WriterProfileRoot) { $request.writerProfileRoot=$WriterProfileRoot; $request.writerVersion=$WriterVersion }
    Write-HudCompatibilityJson $requestPath $request
    $process=Start-Process -FilePath $Executable -ArgumentList @('--compatibility-case',('"'+$requestPath+'"')) -WorkingDirectory ([IO.Path]::GetDirectoryName($Executable)) -WindowStyle Hidden -PassThru
    # The case process owns only its isolated profile. Never start a second
    # reader while a timed-out process still owns that directory.
    if (-not $process.WaitForExit(120000)) { throw "Compatibility case $id (PID $($process.Id)) is still running; its isolated process was preserved." }
    if (-not [IO.File]::Exists((ConvertTo-HudCompatibilityIoPath $replyPath))) { throw "Candidate case $id (PID $($process.Id), exit $($process.ExitCode)) returned no compatibility result." }
    $reply=Read-HudCompatibilityJson $replyPath
    if ($reply.format -cne 'WallpaperHUD.CompatibilityCaseResult' -or $reply.version -ne 1 -or
        $reply.requestId -cne $id -or $reply.mode -cne $Mode -or $reply.processId -ne $process.Id -or
        -not [string]::Equals([IO.Path]::GetFullPath($reply.executable),[IO.Path]::GetFullPath($Executable),[StringComparison]::OrdinalIgnoreCase)) {
        throw 'The case result does not identify this exact candidate invocation.'
    }
    if ($reply.channel -cne 'release' -or $reply.compatibilityPolicy -cne 'strict-release' -or
        $reply.userBuild -ne $true -or $reply.hostVersion -cne $reply.buildId -or
        $reply.buildId -notmatch '^(0|[1-9][0-9]*)\.(0|[1-9][0-9]*)\.(0|[1-9][0-9]*)$') {
        throw 'A formal USER release candidate is required.'
    }
    if ($process.ExitCode -ne 0 -or $reply.ok -ne $true) { throw ('Native compatibility case failed: '+($reply | ConvertTo-Json -Depth 8 -Compress)) }
    return $reply
}
function Invoke-HudCandidateCompatibility {
    [CmdletBinding()]
    param([Parameter(Mandatory=$true)][string]$CandidateRoot,[string]$ReportPath)
    $projectRoot=[IO.Path]::GetFullPath((Join-Path $PSScriptRoot '..'))
    $CandidateRoot=[IO.Path]::GetFullPath($CandidateRoot)
    $workRoot=Join-Path $projectRoot ('out\cmp\'+[Guid]::NewGuid().ToString('N'))
    $null=[IO.Directory]::CreateDirectory((ConvertTo-HudCompatibilityIoPath $workRoot))
    if (-not $ReportPath) { $ReportPath=Join-Path $workRoot 'report.json' }
    $ReportPath=[IO.Path]::GetFullPath($ReportPath)
    if ($ReportPath.StartsWith($CandidateRoot.TrimEnd('\')+'\',[StringComparison]::OrdinalIgnoreCase)) {
        throw 'The report must be outside the candidate directory.'
    }
    $watch=[Diagnostics.Stopwatch]::StartNew()
    $report=[ordered]@{format='WallpaperHUD.CompatibilityReport';version=1;passed=$false;reportPath=$ReportPath;
        candidateRoot=$CandidateRoot;workRoot=$workRoot;
        runnerSha256=(Get-HudCompatibilityHash $script:HudCompatibilityRunnerPath);
        packagerPath=(Join-Path $PSScriptRoot 'build-user-hud.ps1');cases=@();
        environment=@{os=[Environment]::OSVersion.VersionString;architecture=$env:PROCESSOR_ARCHITECTURE};
        coverage=@{actualCandidate=$false;contentAndProfile=$false;coldReload=$false;gui=$false;otherOperatingSystems=$false;installerUpgrade=$false}}
    try {
        $start=@(Get-HudCompatibilityInventory $CandidateRoot)
        if (-not $start.Count) { throw 'The candidate is empty.' }
        $report.candidateInventory=$start
        $report.packagerSha256=Get-HudCompatibilityHash $report.packagerPath
        $report.candidateInventoryHash=Get-HudCompatibilityDigest @($start)
        $exe=Resolve-HudCompatibilityChild $CandidateRoot 'WallpaperHUD.exe'
        $bundle=Resolve-HudCompatibilityChild $CandidateRoot 'content/bundle.json'
        $bundleInfo=Read-HudCompatibilityJson $bundle
        if ($bundleInfo.format -cne 'WallpaperHUD.Bundle' -or $bundleInfo.version -ne 2) {
            throw 'Unsupported candidate bundle format.'
        }
        $report.presetId=[string]$bundleInfo.preset.id
        if ($report.presetId -notmatch '^[a-z0-9][a-z0-9-]{0,127}$') { throw 'Invalid candidate preset identity.' }
        $currentProfile=Join-Path $workRoot 'current\profile'
        $expected=Join-Path $workRoot 'current\expected.json'
        $prepared=Invoke-HudCompatibilityCase -Executable $exe -Mode prepare -ProfileRoot $currentProfile -WorkRoot $workRoot -Bundle $bundle
        $report.coverage.actualCandidate=$true
        $report.releaseVersion=$prepared.buildId
        foreach ($field in @('sourceFingerprint','buildConfiguration','compiler')) {
            if (-not $prepared.PSObject.Properties[$field] -or -not $prepared.$field) { throw ('The candidate omitted build provenance: '+$field) }
            $report[$field]=$prepared.$field
        }
        if ($report.sourceFingerprint -notmatch '^[a-f0-9]{64}$' -or $report.buildConfiguration -cne 'Release') {
            throw 'The candidate did not identify a fixed Release build.'
        }
        if (-not $prepared.PSObject.Properties['semantic'] -or -not $prepared.semantic) { throw 'The candidate produced no semantic expectations.' }
        Write-HudCompatibilityJson $expected $prepared.semantic
        $report.cases+=@{id='current-prepare';result=$prepared}
        foreach ($mode in @('verify','reload')) {
            $reply=Invoke-HudCompatibilityCase -Executable $exe -Mode $mode -ProfileRoot $currentProfile -WorkRoot $workRoot -Expected $expected
            if ($reply.buildId -cne $report.releaseVersion) { throw 'Candidate identity changed between processes.' }
            $report.cases+=@{id=('current-'+$mode);result=$reply}
        }
        $report.currentProfileRoot=$currentProfile
        $report.currentExpected=$expected
        if ((Get-HudCompatibilityDigest @(Get-HudCompatibilityInventory $CandidateRoot)) -cne $report.candidateInventoryHash) { throw 'The candidate changed during verification.' }
        $report.currentProfileInventoryHash=Get-HudCompatibilityDigest @(Get-HudCompatibilityInventory $currentProfile)
        $report.currentExpectedSha256=Get-HudCompatibilityHash $expected
        $report.coverage.contentAndProfile=$true
        $report.coverage.coldReload=$true
        $report.passed=$true
    } catch {
        $report.error=$_.Exception.Message
    } finally {
        $report.elapsedMilliseconds=$watch.ElapsedMilliseconds
        Write-HudCompatibilityJson $ReportPath $report
        [IO.File]::WriteAllText((ConvertTo-HudCompatibilityIoPath ($ReportPath+'.sha256')),(Get-HudCompatibilityHash $ReportPath),[Text.UTF8Encoding]::new($false))
    }
    return [pscustomobject]$report
}
function Assert-HudCandidateCompatibility {
    [CmdletBinding()]
    param([Parameter(Mandatory=$true)][string]$CandidateRoot,[Parameter(Mandatory=$true)][string]$ReportPath)
    $report=Read-HudCompatibilityJson $ReportPath
    if ((Get-HudCompatibilityHash $ReportPath) -cne [IO.File]::ReadAllText((ConvertTo-HudCompatibilityIoPath ($ReportPath+'.sha256')),[Text.Encoding]::UTF8).Trim()) {
        throw 'The compatibility report changed after verification.'
    }
    if ($report.format -cne 'WallpaperHUD.CompatibilityReport' -or $report.version -ne 1 -or $report.passed -ne $true -or
        $report.runnerSha256 -cne (Get-HudCompatibilityHash $script:HudCompatibilityRunnerPath) -or
        $report.packagerSha256 -cne (Get-HudCompatibilityHash $report.packagerPath)) { throw 'No passing result from the current compatibility tools.' }
    $required=@{'current-prepare'='prepare';'current-verify'='verify';'current-reload'='reload'}
    if (@($report.cases).Count -ne $required.Count) { throw 'The required release cases are missing or unexpected.' }
    $seen=@{};$requests=@{}
    foreach ($case in $report.cases) {
        if (-not $required.ContainsKey($case.id) -or $seen.ContainsKey($case.id) -or
            $case.result.mode -cne $required[$case.id] -or -not $case.result.requestId -or $requests.ContainsKey($case.result.requestId)) {
            throw 'The report omitted, duplicated or substituted a required case.'
        }
        $seen[$case.id]=$true;$requests[$case.result.requestId]=$true
        if ($case.result.ok -ne $true -or $case.result.buildId -cne $report.releaseVersion -or
            $case.result.hostVersion -cne $report.releaseVersion -or $case.result.userBuild -ne $true -or
            $case.result.channel -cne 'release' -or $case.result.compatibilityPolicy -cne 'strict-release' -or
            $case.result.sourceFingerprint -cne $report.sourceFingerprint -or $case.result.buildConfiguration -cne $report.buildConfiguration -or
            $case.result.compiler -cne $report.compiler) { throw 'Missing or failed candidate case.' }
    }
    if ((Get-HudCompatibilityDigest @(Get-HudCompatibilityInventory $report.currentProfileRoot)) -cne $report.currentProfileInventoryHash -or
        (Get-HudCompatibilityHash $report.currentExpected) -cne $report.currentExpectedSha256) {
        throw 'The verified profile or its frozen expectations changed.'
    }
    if ((Get-HudCompatibilityDigest @(Get-HudCompatibilityInventory $CandidateRoot)) -cne $report.candidateInventoryHash) {
        throw 'The final candidate is different from the verified candidate.'
    }
    return $report
}

function Copy-HudCompatibilityProfile {
    param([string]$Source,[string]$Destination,[object[]]$Inventory)
    $null=[IO.Directory]::CreateDirectory((ConvertTo-HudCompatibilityIoPath $Destination))
    foreach ($entry in $Inventory) {
        $from=Resolve-HudCompatibilityChild $Source $entry.path
        $to=Resolve-HudCompatibilityChild $Destination $entry.path
        $null=[IO.Directory]::CreateDirectory((ConvertTo-HudCompatibilityIoPath ([IO.Path]::GetDirectoryName($to))))
        [IO.File]::Copy((ConvertTo-HudCompatibilityIoPath $from),(ConvertTo-HudCompatibilityIoPath $to))
        if ((Get-HudCompatibilityHash $to) -cne $entry.sha256) { throw 'The compatibility profile changed during the copy.' }
    }
    $digest=Get-HudCompatibilityDigest @(Get-HudCompatibilityInventory $Destination)
    if ($digest -cne (Get-HudCompatibilityDigest $Inventory)) { throw 'The compatibility profile copy differs from its source inventory.' }
}

function New-HudCompatibilityBaseline {
    param([string]$CandidateRoot,[string]$WriterReport,[string]$BaselineRoot)
    $report=Assert-HudCandidateCompatibility -CandidateRoot $CandidateRoot -ReportPath $WriterReport
    if ($report.PSObject.Properties['fixtureOnly'] -and $report.fixtureOnly) { throw 'A synthetic fixture cannot be archived as an official writer baseline.' }
    $baseline=[IO.Path]::GetFullPath($BaselineRoot)
    foreach ($inputRoot in @($CandidateRoot,$report.currentProfileRoot)) {
        $prefix=[IO.Path]::GetFullPath($inputRoot).TrimEnd('\')+'\'
        if (($baseline.TrimEnd('\')+'\').StartsWith($prefix,[StringComparison]::OrdinalIgnoreCase)) {
            throw 'The baseline must be outside the candidate and writer profile.'
        }
    }
    if (Test-Path -LiteralPath $baseline) { throw 'The baseline output must be a new directory.' }
    $profile=Join-Path $baseline 'profile'
    $inventory=@(Get-HudCompatibilityInventory $report.currentProfileRoot)
    if ((Get-HudCompatibilityDigest $inventory) -cne $report.currentProfileInventoryHash) { throw 'The writer profile changed before archival.' }
    Copy-HudCompatibilityProfile $report.currentProfileRoot $profile $inventory
    $expected=Join-Path $baseline 'expected.json'
    $evidence=Join-Path $baseline 'writer-report.json'
    [IO.File]::Copy((ConvertTo-HudCompatibilityIoPath $report.currentExpected),(ConvertTo-HudCompatibilityIoPath $expected))
    [IO.File]::Copy((ConvertTo-HudCompatibilityIoPath $WriterReport),(ConvertTo-HudCompatibilityIoPath $evidence))
    if ((Get-HudCompatibilityHash $expected) -cne $report.currentExpectedSha256 -or
        (Get-HudCompatibilityHash $evidence) -cne [IO.File]::ReadAllText((ConvertTo-HudCompatibilityIoPath ($WriterReport+'.sha256')),[Text.Encoding]::UTF8).Trim()) {
        throw 'The writer evidence changed during archival.'
    }
    $manifest=[ordered]@{format='WallpaperHUD.CompatibilityBaseline';version=1;writerVersion=$report.releaseVersion;
        writerSourceFingerprint=$report.sourceFingerprint;writerCandidateInventoryHash=$report.candidateInventoryHash;
        writerExecutableSha256=(Get-HudCompatibilityHash (Join-Path $CandidateRoot 'WallpaperHUD.exe'));
        profileInventoryHash=$report.currentProfileInventoryHash;expectedSha256=$report.currentExpectedSha256;
        writerReportSha256=(Get-HudCompatibilityHash $evidence)}
    Write-HudCompatibilityJson (Join-Path $baseline 'baseline.json') $manifest
    return [pscustomobject]$manifest
}

function Invoke-HudPreviousWriterCompatibility {
    param([string]$CandidateRoot,[string]$BaselineRoot,[string]$ReportPath)
    $candidate=[IO.Path]::GetFullPath($CandidateRoot)
    $baseline=[IO.Path]::GetFullPath($BaselineRoot)
    $baselineInventory=Get-HudCompatibilityDigest @(Get-HudCompatibilityInventory $baseline)
    $profile=Join-Path $baseline 'profile'
    $expected=Join-Path $baseline 'expected.json'
    $evidence=Join-Path $baseline 'writer-report.json'
    $manifest=Read-HudCompatibilityJson (Join-Path $baseline 'baseline.json')
    $writer=Read-HudCompatibilityJson $evidence
    $inventory=@(Get-HudCompatibilityInventory $profile)
    if ($manifest.format -cne 'WallpaperHUD.CompatibilityBaseline' -or $manifest.version -ne 1 -or
        $writer.format -cne 'WallpaperHUD.CompatibilityReport' -or $writer.version -ne 1 -or $writer.passed -ne $true -or
        ($writer.PSObject.Properties['fixtureOnly'] -and $writer.fixtureOnly) -or
        $writer.releaseVersion -cne $manifest.writerVersion -or $writer.sourceFingerprint -cne $manifest.writerSourceFingerprint -or
        $writer.candidateInventoryHash -cne $manifest.writerCandidateInventoryHash -or
        $writer.currentProfileInventoryHash -cne $manifest.profileInventoryHash -or
        $writer.currentExpectedSha256 -cne $manifest.expectedSha256 -or
        (Get-HudCompatibilityDigest $inventory) -cne $manifest.profileInventoryHash -or
        (Get-HudCompatibilityHash $expected) -cne $manifest.expectedSha256 -or
        (Get-HudCompatibilityHash $evidence) -cne $manifest.writerReportSha256) {
        throw 'The previous writer baseline or its evidence changed.'
    }
    if (-not $writer.PSObject.Properties['currentProfileRoot'] -or $writer.currentProfileRoot -isnot [string] -or
        [string]::IsNullOrWhiteSpace($writer.currentProfileRoot) -or -not [IO.Path]::IsPathRooted($writer.currentProfileRoot)) {
        throw 'The previous writer report has no absolute profile origin.'
    }
    $workRoot=Join-Path (Split-Path -Parent $PSScriptRoot) ('out\cmp\'+[Guid]::NewGuid().ToString('N'))
    if (-not $ReportPath) { $ReportPath=Join-Path $workRoot 'previous-writer.json' }
    $ReportPath=[IO.Path]::GetFullPath($ReportPath)
    foreach ($inputRoot in @($candidate,$baseline)) {
        if ($ReportPath.StartsWith($inputRoot.TrimEnd('\')+'\',[StringComparison]::OrdinalIgnoreCase)) {
            throw 'The report must be outside the candidate and baseline.'
        }
    }
    if ((Test-Path -LiteralPath $ReportPath) -or (Test-Path -LiteralPath ($ReportPath+'.sha256'))) { throw 'The report path must be fresh.' }
    $caseProfile=Join-Path $workRoot 'profile'
    $caseExpected=Join-Path $workRoot 'expected.json'
    $report=[ordered]@{format='WallpaperHUD.PreviousWriterCompatibilityReport';version=1;passed=$false;reportPath=$ReportPath;
        workRoot=$workRoot;baseline=$manifest;baselineInventoryHash=$baselineInventory;cases=@()}
    try {
        $candidateInventory=Get-HudCompatibilityDigest @(Get-HudCompatibilityInventory $candidate)
        $report.candidateInventoryHash=$candidateInventory
        $exe=Resolve-HudCompatibilityChild $candidate 'WallpaperHUD.exe'
        $report.readerExecutableSha256=Get-HudCompatibilityHash $exe
        Copy-HudCompatibilityProfile $profile $caseProfile $inventory
        [IO.File]::Copy((ConvertTo-HudCompatibilityIoPath $expected),(ConvertTo-HudCompatibilityIoPath $caseExpected))
        if ((Get-HudCompatibilityHash $caseExpected) -cne $manifest.expectedSha256) { throw 'The baseline expectations changed during the copy.' }
        $sceneEntry=$inventory | Where-Object { $_.path -ceq 'probe-state.bin' }
        if (-not $sceneEntry) { throw 'The previous writer profile is missing its scene.' }
        foreach ($mode in @('verify','reload')) {
            $relocation=@{}
            if ($mode -ceq 'verify') {
                $relocation.WriterProfileRoot=$writer.currentProfileRoot
                $relocation.WriterVersion=$manifest.writerVersion
            }
            $reply=Invoke-HudCompatibilityCase -Executable $exe -Mode $mode -ProfileRoot $caseProfile -WorkRoot $workRoot -Expected $caseExpected @relocation
            if ($reply.semanticMatchesExpected -ne $true) { throw 'The reader did not preserve the previous writer semantics.' }
            if ($mode -ceq 'verify') {
                $caseExpected=Join-Path $workRoot 'expected-for-reload.json'
                if (-not $reply.PSObject.Properties['writerProfileRelocated'] -or $reply.writerProfileRelocated -ne $true -or
                    $reply.originalSceneSha256 -cne $sceneEntry.sha256 -or -not $reply.PSObject.Properties['reloadExpectedSha256'] -or
                    -not [IO.File]::Exists((ConvertTo-HudCompatibilityIoPath $caseExpected)) -or
                    (Get-HudCompatibilityHash $caseExpected) -cne $reply.reloadExpectedSha256) {
                    throw 'The reader did not confirm relocation of the archived writer scene.'
                }
                $reloadExpectedHash=$reply.reloadExpectedSha256
            } elseif ((Get-HudCompatibilityHash $caseExpected) -cne $reloadExpectedHash) {
                throw 'The previous writer reload expectations changed during verification.'
            }
            $report.cases+=@{id=('previous-'+$mode);result=$reply}
        }
        if ((Get-HudCompatibilityDigest @(Get-HudCompatibilityInventory $candidate)) -cne $candidateInventory -or
            (Get-HudCompatibilityDigest @(Get-HudCompatibilityInventory $baseline)) -cne $baselineInventory) {
            throw 'The candidate or original baseline changed during verification.'
        }
        $report.passed=$true
    } catch {
        $report.error=$_.Exception.Message
    } finally {
        Write-HudCompatibilityJson $ReportPath $report
        [IO.File]::WriteAllText((ConvertTo-HudCompatibilityIoPath ($ReportPath+'.sha256')),(Get-HudCompatibilityHash $ReportPath),[Text.UTF8Encoding]::new($false))
    }
    return [pscustomobject]$report
}

if ($MyInvocation.InvocationName -ne '.') {
    if (-not $CompatibilityCandidateRoot) { throw '-CandidateRoot is required.' }
    if ($CompatibilityWriterReport) {
        if (-not $CompatibilityBaselineRoot -or $CompatibilityReportPath) { throw '-WriterReport requires -BaselineRoot and writes its own manifest.' }
        New-HudCompatibilityBaseline -CandidateRoot $CompatibilityCandidateRoot -WriterReport $CompatibilityWriterReport -BaselineRoot $CompatibilityBaselineRoot |
            ConvertTo-Json -Depth 100
        return
    }
    $result=if ($CompatibilityBaselineRoot) {
        Invoke-HudPreviousWriterCompatibility -CandidateRoot $CompatibilityCandidateRoot -BaselineRoot $CompatibilityBaselineRoot -ReportPath $CompatibilityReportPath
    } else {
        Invoke-HudCandidateCompatibility -CandidateRoot $CompatibilityCandidateRoot -ReportPath $CompatibilityReportPath
    }
    $result | ConvertTo-Json -Depth 100
    if (-not $result.passed) { exit 1 }
}
