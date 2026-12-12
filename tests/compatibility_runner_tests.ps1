[CmdletBinding()]
param([string]$ProjectRoot,[string]$OutputRoot)
Set-StrictMode -Version Latest
$ErrorActionPreference='Stop'
if (-not $ProjectRoot) { $ProjectRoot=Split-Path -Parent $PSScriptRoot }
$ProjectRoot=[IO.Path]::GetFullPath($ProjectRoot)
$CandidateRoot='unit-parent-candidate-sentinel'
. (Join-Path $ProjectRoot 'tools/check-content-compatibility.ps1')
if ($CandidateRoot -cne 'unit-parent-candidate-sentinel') { throw 'Dot-sourcing the runner changed the packager candidate path.' }
if (-not $OutputRoot) { $OutputRoot=Join-Path $ProjectRoot ('out\cmp-tests\'+[Guid]::NewGuid().ToString('N')) }
$OutputRoot=[IO.Path]::GetFullPath($OutputRoot)
$null=New-Item -ItemType Directory -Path $OutputRoot -Force
$candidate=Join-Path $OutputRoot 'candidate'
$profile=Join-Path $OutputRoot 'profile'
$expectedPath=Join-Path $OutputRoot 'expected.json'
$reportPath=Join-Path $OutputRoot 'report.json'
$null=New-Item -ItemType Directory -Path $candidate,$profile -Force
$casesPassed=[Collections.Generic.List[string]]::new()
$casesPassed.Add('dot-sourcing preserves the packager candidate path')
$watch=[Diagnostics.Stopwatch]::StartNew()

function New-GuardFixture {
    # This is a receipt-validation unit fixture, never an executable candidate.
    [IO.File]::WriteAllText((Join-Path $candidate 'WallpaperHUD.exe'),'UNIT FIXTURE - NEVER EXECUTE')
    [IO.File]::WriteAllText((Join-Path $profile 'scene.bin'),'UNIT PROFILE')
    Write-HudCompatibilityJson $expectedPath @{savedValue=7}
    $results=@()
    foreach ($mode in @('prepare','verify','reload')) {
        $results+=@{id=('current-'+$mode);result=@{ok=$true;requestId=($mode+'-unit-request');mode=$mode;
            buildId='1.0.0';hostVersion='1.0.0';userBuild=$true;channel='release';compatibilityPolicy='strict-release';
            sourceFingerprint=('1'*64);buildConfiguration='Release';compiler='unit-fixture'}}
    }
    return @{format='WallpaperHUD.CompatibilityReport';version=1;passed=$true;fixtureOnly=$true;
        runnerSha256=(Get-HudCompatibilityHash (Join-Path $ProjectRoot 'tools/check-content-compatibility.ps1'));
        packagerPath=(Join-Path $ProjectRoot 'tools/build-user-hud.ps1');
        packagerSha256=(Get-HudCompatibilityHash (Join-Path $ProjectRoot 'tools/build-user-hud.ps1'));
        releaseVersion='1.0.0';presetId='unit-preset';cases=$results;
        sourceFingerprint=('1'*64);buildConfiguration='Release';compiler='unit-fixture';
        currentProfileRoot=$profile;currentProfileInventoryHash=(Get-HudCompatibilityDigest @(Get-HudCompatibilityInventory $profile));
        currentExpected=$expectedPath;currentExpectedSha256=(Get-HudCompatibilityHash $expectedPath);
        candidateInventoryHash=(Get-HudCompatibilityDigest @(Get-HudCompatibilityInventory $candidate))}
}
function Save-GuardFixture {
    param($Value)
    Write-HudCompatibilityJson $reportPath $Value
    [IO.File]::WriteAllText(($reportPath+'.sha256'),(Get-HudCompatibilityHash $reportPath))
}
function Check-Rejected {
    param([string]$Name,[scriptblock]$Arrange,[string]$Reason)
    $fixture=New-GuardFixture
    & $Arrange $fixture
    Save-GuardFixture $fixture
    $caught=''
    try { $null=Assert-HudCandidateCompatibility -CandidateRoot $candidate -ReportPath $reportPath }
    catch { $caught=$_.Exception.Message }
    if (-not $caught.Contains($Reason)) { throw "Guard failed: $Name; observed: $caught" }
    $casesPassed.Add($Name)
}

Check-Rejected 'failed case is not a release pass' {param($r) $r.cases[1].result.ok=$false} 'Missing or failed'
Check-Rejected 'unexecuted case is not a release pass' {param($r) $r.cases=@($r.cases[0],$r.cases[1])} 'required release cases'
Check-Rejected 'duplicate case does not fill a missing case' {param($r) $r.cases[2]=$r.cases[1]} 'omitted, duplicated'
Check-Rejected 'substituted native mode is rejected' {param($r) $r.cases[2].result.mode='verify'} 'omitted, duplicated'
Check-Rejected 'reused native response is rejected' {param($r) $r.cases[2].result.requestId=$r.cases[1].result.requestId} 'omitted, duplicated'
Check-Rejected 'development result cannot approve a release' {param($r) $r.cases[0].result.channel='development'} 'Missing or failed'
Check-Rejected 'different compiled input cannot approve a release' {param($r) $r.cases[1].result.sourceFingerprint=('2'*64)} 'Missing or failed'
Check-Rejected 'runtime provider version must match the EXE stamp' {param($r) $r.cases[1].result.hostVersion='0.9.0'} 'Missing or failed'
Check-Rejected 'candidate replacement invalidates the result' {param($r) [IO.File]::WriteAllText((Join-Path $candidate 'WallpaperHUD.exe'),'CHANGED UNIT BYTES')} 'final candidate'
Check-Rejected 'profile replacement invalidates the result' {param($r) [IO.File]::WriteAllText((Join-Path $profile 'scene.bin'),'CHANGED PROFILE')} 'verified profile'
Check-Rejected 'expected-value replacement invalidates the result' {param($r) Write-HudCompatibilityJson $expectedPath @{savedValue=8}} 'frozen expectations'
Check-Rejected 'an extra case cannot be added to the current release receipt' {param($r) $r.cases+=@{id='extra-case'}} 'required release cases'

$fixture=New-GuardFixture
Save-GuardFixture $fixture
Add-Content -LiteralPath $reportPath -Value ' '
$rejected=$false
try { $null=Assert-HudCandidateCompatibility -CandidateRoot $candidate -ReportPath $reportPath }
catch { $rejected=$_.Exception.Message.Contains('report changed') }
if (-not $rejected) { throw 'Report-byte mutation was not rejected.' }
$casesPassed.Add('report-byte mutation invalidates the result')

$rejected=$false
try { $null=Resolve-HudCompatibilityChild $OutputRoot '../outside' } catch { $rejected=$true }
if (-not $rejected) { throw 'Relative path escape was not rejected.' }
$casesPassed.Add('relative path escape is rejected')

$bundle=Join-Path $candidate 'content\bundle.json'
Write-HudCompatibilityJson $bundle @{format='WallpaperHUD.Bundle';version=2;preset=@{id='unit-preset'}}
$imageRelative='images/managed '+[char]::ConvertFromUtf32(0x1f5bc)+'.png'
$trackRelative='audio/managed.wav'
$mockCalls=[Collections.Generic.List[object]]::new()
$script:overridePreviousVerify=$null
function Invoke-HudCompatibilityCase {
    param([string]$Executable,[string]$Mode,[string]$ProfileRoot,[string]$WorkRoot,
        [string]$Bundle,[string]$Expected,[string]$WriterProfileRoot,[string]$WriterVersion)
    $mockCalls.Add([pscustomobject]@{executable=$Executable;mode=$Mode;profile=$ProfileRoot;bundle=$Bundle;expected=$Expected;
        writerProfileRoot=$WriterProfileRoot;writerVersion=$WriterVersion})
    # Model the reader's managed-path check. The scene here is a JSON test double,
    # never an instance of the native scene codec.
    $scene=Join-Path $ProfileRoot 'probe-state.bin'
    $image=Resolve-HudCompatibilityChild $ProfileRoot $imageRelative
    $track=Resolve-HudCompatibilityChild $ProfileRoot $trackRelative
    $originalSceneSha256=$null
    $reloadExpectedSha256=$null
    if ($Mode -ceq 'prepare') {
        foreach ($media in @($image,$track)) {
            $null=[IO.Directory]::CreateDirectory((ConvertTo-HudCompatibilityIoPath ([IO.Path]::GetDirectoryName($media))))
            [IO.File]::WriteAllText((ConvertTo-HudCompatibilityIoPath $media),'UNIT MANAGED MEDIA')
        }
        Write-HudCompatibilityJson $scene @{imagePath=$image;trackPath=$track;caption=$image}
    } else {
        $originalSceneSha256=Get-HudCompatibilityHash $scene
        $saved=Read-HudCompatibilityJson $scene
        $expectations=Read-HudCompatibilityJson $Expected
        if ($WriterProfileRoot) {
            $writerImage=Resolve-HudCompatibilityChild $WriterProfileRoot $imageRelative
            $writerTrack=Resolve-HudCompatibilityChild $WriterProfileRoot $trackRelative
            if ($Mode -cne 'verify' -or $saved.imagePath -cne $writerImage -or
                $saved.trackPath -cne $writerTrack -or $expectations.trackPath -cne $writerTrack) {
                throw 'Required resource escapes the isolated profile.'
            }
            $saved.imagePath=$image
            $saved.trackPath=$track
            $expectations.trackPath=$track
            Write-HudCompatibilityJson $scene $saved
            $reloadExpected=Join-Path $WorkRoot 'expected-for-reload.json'
            Write-HudCompatibilityJson $reloadExpected $expectations
            $reloadExpectedSha256=Get-HudCompatibilityHash $reloadExpected
        }
        if ($saved.imagePath -cne $image) { throw 'Required resource escapes the isolated profile.' }
        if ($expectations.savedValue -ne 7 -or $expectations.imagePath -cne ('$PROFILE/'+$imageRelative) -or
            $saved.trackPath -cne $track -or $expectations.trackPath -cne $track -or
            (Get-HudCompatibilityHash $image) -cne $expectations.imageSha256 -or $saved.caption -cne $expectations.caption) {
            throw 'The reader did not retain its own expectations.'
        }
    }
    $reply=[ordered]@{ok=$true;requestId=($Mode+'-mock-request');mode=$Mode;buildId='1.0.0';hostVersion='1.0.0';
        userBuild=$true;channel='release';compatibilityPolicy='strict-release';sourceFingerprint=('1'*64);
        buildConfiguration='Release';compiler='unit-fixture';semantic=@{savedValue=7;imagePath=('$PROFILE/'+$imageRelative);
            imageSha256=(Get-HudCompatibilityHash $image);trackPath=$track;caption=$image};semanticMatchesExpected=($Mode -cne 'prepare');
        originalSceneSha256=$originalSceneSha256;writerProfileRelocated=[bool]$WriterProfileRoot;
        reloadExpectedSha256=$reloadExpectedSha256}
    if ($WriterProfileRoot -and $script:overridePreviousVerify) { & $script:overridePreviousVerify $reply $WorkRoot }
    return [pscustomobject]$reply
}
$report=Invoke-HudCandidateCompatibility -CandidateRoot $candidate -ReportPath $reportPath
if (-not $report.passed) { throw ('Current candidate mock failed: '+$report.error) }
if (($mockCalls.mode -join ',') -cne 'prepare,verify,reload' -or
    @($mockCalls | Where-Object { $_.executable -cne (Join-Path $candidate 'WallpaperHUD.exe') -or
        $_.profile -cne $report.currentProfileRoot -or $_.writerProfileRoot -or $_.writerVersion -or
        ($_.mode -ceq 'prepare' -and $_.bundle -cne $bundle) -or
        ($_.mode -cne 'prepare' -and $_.bundle) }).Count -ne 0) {
    throw 'Unexpected case or input in the current candidate run.'
}
$null=Assert-HudCandidateCompatibility -CandidateRoot $candidate -ReportPath $reportPath
$promoted=Join-Path $OutputRoot 'promoted'
[IO.Directory]::Move($candidate,$promoted)
$null=Assert-HudCandidateCompatibility -CandidateRoot $promoted -ReportPath $reportPath
$casesPassed.Add('current candidate prepares, verifies, reloads, and retains its checks after promotion')

$baseline=Join-Path $OutputRoot 'writer-baseline'
$null=New-HudCompatibilityBaseline -CandidateRoot $promoted -WriterReport $reportPath -BaselineRoot $baseline
$baselineScene=Join-Path $baseline 'profile\probe-state.bin'
$sceneHash=Get-HudCompatibilityHash $baselineScene
$baselineHash=Get-HudCompatibilityDigest @(Get-HudCompatibilityInventory $baseline)
foreach ($entry in @($imageRelative,$trackRelative,'probe-state.bin')) {
    [IO.File]::Delete((ConvertTo-HudCompatibilityIoPath (Resolve-HudCompatibilityChild $report.currentProfileRoot $entry)))
}
$mockCalls.Clear()
$historical=Invoke-HudPreviousWriterCompatibility -CandidateRoot $promoted -BaselineRoot $baseline -ReportPath (Join-Path $OutputRoot 'historical.json')
if (-not $historical.passed) { throw ('Historical candidate mock failed: '+$historical.error) }
if (($mockCalls.mode -join ',') -cne 'verify,reload' -or
    $mockCalls[0].profile -ceq (Join-Path $baseline 'profile') -or $mockCalls[0].profile -ceq $report.currentProfileRoot -or
    $mockCalls[0].profile -cne $mockCalls[1].profile -or
    $mockCalls[0].writerProfileRoot -cne $report.currentProfileRoot -or $mockCalls[1].writerProfileRoot -or
    $mockCalls[0].writerVersion -cne $report.releaseVersion -or $mockCalls[1].writerVersion -or
    $mockCalls[0].expected -cne (Join-Path $historical.workRoot 'expected.json') -or
    $mockCalls[1].expected -cne (Join-Path $historical.workRoot 'expected-for-reload.json') -or
    $historical.cases[0].result.originalSceneSha256 -cne $sceneHash -or
    (Get-HudCompatibilityHash $mockCalls[0].expected) -cne $report.currentExpectedSha256 -or
    (Get-HudCompatibilityDigest @(Get-HudCompatibilityInventory $baseline)) -cne $baselineHash) {
    throw 'The previous writer run changed its input or used the wrong copy or expectations.'
}
$casesPassed.Add('previous writer verification relocates managed paths in a copy and preserves the original archive')

function Check-PreviousVerifyRejected {
    param([string]$Name,[scriptblock]$Override)
    $mockCalls.Clear()
    $script:overridePreviousVerify=$Override
    try {
        $path=Join-Path $OutputRoot ([Guid]::NewGuid().ToString('N')+'.json')
        $result=Invoke-HudPreviousWriterCompatibility -CandidateRoot $promoted -BaselineRoot $baseline -ReportPath $path
    } finally { $script:overridePreviousVerify=$null }
    if ($result.passed -or $result.error -cne 'The reader did not confirm relocation of the archived writer scene.' -or
        $mockCalls.Count -ne 1 -or $mockCalls[0].mode -cne 'verify') {
        throw "Previous writer guard failed: $Name"
    }
    $casesPassed.Add($Name)
}
Check-PreviousVerifyRejected 'a reader without relocation support cannot pass historical verification' {
    param($reply) $reply.Remove('writerProfileRelocated')
}
Check-PreviousVerifyRejected 'reader must identify the original archived scene bytes' {
    param($reply) $reply.originalSceneSha256=('0'*64)
}
Check-PreviousVerifyRejected 'reader must produce the expectations for the cold reload' {
    param($reply,$work) [IO.File]::Delete((ConvertTo-HudCompatibilityIoPath (Join-Path $work 'expected-for-reload.json')))
}
Check-PreviousVerifyRejected 'changed cold reload expectations cannot be used' {
    param($reply,$work) [IO.File]::AppendAllText((ConvertTo-HudCompatibilityIoPath (Join-Path $work 'expected-for-reload.json')),' ')
}

[IO.File]::WriteAllText($baselineScene, 'changed original')
$mockCalls.Clear()
$caught=''
try { $null=Invoke-HudPreviousWriterCompatibility -CandidateRoot $promoted -BaselineRoot $baseline -ReportPath (Join-Path $OutputRoot 'changed.json') }
catch { $caught=$_.Exception.Message }
if ($caught -notlike '*baseline*changed*' -or $mockCalls.Count -ne 0) { throw 'A changed historical baseline reached the reader.' }
$casesPassed.Add('historical profile byte changes fail before starting the reader')

$result=@{format='WallpaperHUD.CompatibilityRunnerUnitResult';version=1;passed=$true;
    checks=$casesPassed.Count;cases=@($casesPassed.ToArray());elapsedMilliseconds=$watch.ElapsedMilliseconds;
    coverage='PowerShell receipt/inventory guards and mocked current and previous writer cases; no native candidate process';
    runnerSha256=(Get-HudCompatibilityHash (Join-Path $ProjectRoot 'tools/check-content-compatibility.ps1'))}
Write-HudCompatibilityJson (Join-Path $OutputRoot 'result.json') $result
$result | ConvertTo-Json -Depth 8
