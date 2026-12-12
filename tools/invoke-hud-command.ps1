[CmdletBinding(DefaultParameterSetName='Action')]
param(
    [Parameter(Mandatory=$true,ParameterSetName='Action')][string]$Action,
    [Parameter(ParameterSetName='Action')][string]$Name,
    [Parameter(ParameterSetName='Action')][string]$Id,
    [Parameter(ParameterSetName='Action')][string]$InstanceId,
    [Parameter(ParameterSetName='Action')][string]$SceneId,
    [Parameter(ParameterSetName='Action')][Nullable[UInt64]]$ExpectedGeneration,
    [Parameter(ParameterSetName='Action')][UInt64[]]$Selection,
    [Parameter(Mandatory=$true,ParameterSetName='Command')][System.Collections.IDictionary]$Command,
    [Parameter(Mandatory=$true,ParameterSetName='Json')][string]$CommandJson,
    [string]$StateFile,
    [string]$RequestId,
    [switch]$NoRestart
)
Set-StrictMode -Version Latest
$ErrorActionPreference='Stop'
function Test-HudRequestIdentity {
    param($Value)
    if (-not ($Value -is [string]) -or -not $Value -or $Value.IndexOf([char]0) -ge 0) { return $false }
    $codePoints=0
    for ($index=0;$index -lt $Value.Length;$index++) {
        if ([char]::IsHighSurrogate($Value[$index])) {
            if ($index+1 -ge $Value.Length -or -not [char]::IsLowSurrogate($Value[$index+1])) { return $false }
            $index++
        } elseif ([char]::IsLowSurrogate($Value[$index])) { return $false }
        $codePoints++
        if ($codePoints -gt 256) { return $false }
    }
    return $true
}
. (Join-Path $PSScriptRoot 'apply-dev-build.ps1')
$projectRoot=[IO.Path]::GetFullPath((Join-Path $PSScriptRoot '..'))
if ($StateFile) {
    $userRoot=[IO.Path]::GetFullPath((Join-Path $env:LOCALAPPDATA 'DMeloper\WallpaperHUD\dev'))
    $stateRoot=[IO.Path]::GetDirectoryName([IO.Path]::GetFullPath($StateFile))
    if ([string]::Equals($userRoot,$stateRoot,[StringComparison]::OrdinalIgnoreCase)) {
        throw 'The Studio CLI cannot operate on the user HUD profile. Use Studio or a separate fixture state.'
    }
}
$session=Get-HudDevelopmentSession -ProjectRoot $projectRoot -StateFile $StateFile
if (-not $session.Executable) { throw 'Build Studio first with tools/run-image-probe.ps1 -BuildOnly.' }
$commandBuild=Get-HudLatestStudioBuild -ProjectRoot $projectRoot -AdditionalCandidates @($session.Executable)
$commandExecutable=$commandBuild.Path
$commandStateFile=$session.StateFile
if ($PSCmdlet.ParameterSetName -eq 'Action') {
    $Command=@{action=$Action}
    if ($PSBoundParameters.ContainsKey('Name')) { $Command.name=$Name }
    if ($PSBoundParameters.ContainsKey('Id')) { $Command.id=$Id }
    if ($PSBoundParameters.ContainsKey('InstanceId')) { $Command.instanceId=$InstanceId }
    if ($PSBoundParameters.ContainsKey('SceneId')) { $Command.sceneId=$SceneId }
    if ($PSBoundParameters.ContainsKey('ExpectedGeneration')) { $Command.expectedGeneration=[UInt64]$ExpectedGeneration }
    if ($PSBoundParameters.ContainsKey('Selection')) { $Command.selection=@($Selection) }
}
if ($PSCmdlet.ParameterSetName -eq 'Json') { $payload=$CommandJson | ConvertFrom-Json }
else { $payload=$Command }
if (-not $payload -or -not $payload.action) { throw 'A command object with an action is required.' }
if ($payload.action -in @('scene.history','scene.undo','scene.redo','scene.animationLoop')) {
    throw 'Scene history is session-only. Use the running HUD native typed/JSON commands; this shutdown-based adapter cannot invoke them. HUD was not stopped.'
}
if ($payload -is [System.Collections.IDictionary]) {
    if ($RequestId) { $payload.requestId=$RequestId }
    elseif (-not $payload.Contains('requestId')) { $payload.requestId=[Guid]::NewGuid().ToString('N') }
} else {
    if ($RequestId) { $payload | Add-Member -NotePropertyName requestId -NotePropertyValue $RequestId -Force }
    elseif (-not $payload.PSObject.Properties['requestId']) { $payload | Add-Member -NotePropertyName requestId -NotePropertyValue ([Guid]::NewGuid().ToString('N')) }
}
if (-not (Test-HudRequestIdentity $payload.requestId)) { throw 'requestId must contain 1 to 256 Unicode code points.' }
$requestPath=Join-Path ([IO.Path]::GetTempPath()) ('hud-command-'+[Guid]::NewGuid().ToString('N')+'.json')
$resultPath=$requestPath+'.result.json'
$restart=$false
$runningProcess=$session.Process
try {
    [IO.File]::WriteAllText($requestPath,($payload | ConvertTo-Json -Depth 64),[Text.UTF8Encoding]::new($false))
    $commandExecutable=Copy-HudDevelopmentBuild -Session $session -Candidate $commandExecutable -ExpectedSha256 $commandBuild.Sha256
    if ($runningProcess) { Stop-HudDevelopmentSession ([pscustomobject]@{Process=$runningProcess}) }
    $restart=($null -ne $runningProcess -and -not $NoRestart)
    $arguments=@('--command-file',('"'+$requestPath+'"'),'--command-result',('"'+$resultPath+'"'))
    if ($commandStateFile) { $arguments+=@('--probe-state-file',('"'+$commandStateFile+'"')) }
    $commandProcess=Start-Process -FilePath $commandExecutable -ArgumentList $arguments -WorkingDirectory $projectRoot -WindowStyle Hidden -PassThru
    # Do not reopen the profile while its native command still owns it.
    $commandProcess.WaitForExit()
    if (-not (Test-Path -LiteralPath $resultPath -PathType Leaf)) {
        if ($commandProcess.ExitCode -eq 3) { throw 'HUD could not write the result file. The requested operation may already be durable; inspect app.snapshot before retrying.' }
        throw "HUD did not return a command result (exit code $($commandProcess.ExitCode))."
    }
    $responseText=[IO.File]::ReadAllText($resultPath,[Text.Encoding]::UTF8)
    Write-Output $responseText
    $response=$responseText | ConvertFrom-Json
    if (-not $response.PSObject.Properties['requestId'] -or -not [string]::Equals($response.requestId,$payload.requestId,[StringComparison]::Ordinal) -or
        -not $response.PSObject.Properties['terminal'] -or -not $response.terminal) { throw 'HUD returned an incomplete or mismatched command result.' }
    if ($commandProcess.ExitCode -ne 0 -or -not $response.ok) { throw 'HUD command failed; see the JSON result.' }
} finally {
    Remove-Item -LiteralPath $requestPath,$resultPath -Force -ErrorAction SilentlyContinue
    if ($restart) {
        $null=Start-HudDevelopmentSession $session $commandExecutable
    }
}
