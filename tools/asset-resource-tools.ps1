Set-StrictMode -Version Latest

# Native owns conversion, validation, staging and the durable resource transaction.
# These helpers only coordinate the existing Studio launcher and its local receipts.
function Invoke-HudResourceNativeCommand {
    param(
        [Parameter(Mandatory=$true)][string]$ProjectRoot,
        [Parameter(Mandatory=$true)][string]$Executable,
        [Parameter(Mandatory=$true)][System.Collections.IDictionary]$Command,
        [string]$StateFile
    )
    $requestId=[Guid]::NewGuid().ToString('N')
    $Command.requestId=$requestId
    $requestRoot=Join-Path $ProjectRoot '.cache\asset-resources\launcher\requests'
    $null=[IO.Directory]::CreateDirectory($requestRoot)
    $requestPath=Join-Path $requestRoot ($requestId+'.json')
    $resultPath=$requestPath+'.result.json'
    $process=$null
    $preserveResult=$false
    try {
        [IO.File]::WriteAllText($requestPath,($Command | ConvertTo-Json -Depth 64),[Text.UTF8Encoding]::new($false))
        $arguments=@('--command-file',('"'+$requestPath+'"'),'--command-result',('"'+$resultPath+'"'))
        if ($StateFile) { $arguments+=@('--probe-state-file',('"'+[IO.Path]::GetFullPath($StateFile)+'"')) }
        $process=Start-Process -FilePath $Executable -ArgumentList $arguments -WorkingDirectory $ProjectRoot -WindowStyle Hidden -PassThru
        $process.WaitForExit()
        if (-not (Test-Path -LiteralPath $resultPath -PathType Leaf)) {
            if ($process.ExitCode -eq 3) { throw 'Studio could not write the resource result. Inspect the native profile before retrying; the operation may already be durable.' }
            throw "Studio did not return a resource result (exit code $($process.ExitCode)). Rebuild Studio if it predates asset resource commands."
        }
        $response=[IO.File]::ReadAllText($resultPath,[Text.Encoding]::UTF8) | ConvertFrom-Json
        if (-not $response.PSObject.Properties['requestId'] -or $response.requestId -ne $requestId -or
            -not $response.PSObject.Properties['terminal'] -or -not $response.terminal) {
            throw 'Studio returned an incomplete or mismatched resource result.'
        }
        if ($process.ExitCode -ne 0 -or -not $response.ok) {
            $failurePath=Join-Path $requestRoot ('failure-'+$requestId+'.json')
            $preserveResult=$true
            try {
                [IO.File]::Copy($resultPath,$failurePath)
                $preserveResult=$false
            } catch { $failurePath=$resultPath }
            $detail=if ($response.PSObject.Properties['message']) {$response.message} else {'The native resource command was rejected.'}
            $errorCode=if ($response.PSObject.Properties['errorCode']) {$response.errorCode} else {'unknown'}
            $hresult=if ($response.PSObject.Properties['hresult']) {$response.hresult} else {'unknown'}
            throw "Asset resource operation failed: $detail (errorCode=$errorCode, hresult=$hresult). Native result: $failurePath"
        }
        return $response
    } finally {
        if ($process) { $process.Dispose() }
        Remove-Item -LiteralPath $requestPath -Force -ErrorAction SilentlyContinue
        if (-not $preserveResult) { Remove-Item -LiteralPath $resultPath -Force -ErrorAction SilentlyContinue }
    }
}

function Get-HudPreparedAssetResources {
    param(
        [Parameter(Mandatory=$true)][string]$ProjectRoot,
        [Parameter(Mandatory=$true)][string]$Executable,
        [string]$Asset
    )
    $scratchState=Join-Path $ProjectRoot '.cache\asset-resources\launcher\profile\probe-state.bin'
    $command=@{action='asset.prepareResources';projectRoot=[IO.Path]::GetFullPath($ProjectRoot)}
    if ($Asset) { $command.asset=$Asset }
    $response=Invoke-HudResourceNativeCommand -ProjectRoot $ProjectRoot -Executable $Executable -Command $command -StateFile $scratchState
    $prepared=@($response.operation.diagnostics | Where-Object { $_.PSObject.Properties['kind'] -and $_.kind -eq 'asset-resources-prepared' })
    if ($prepared.Count -ne 1 -or -not $prepared[0].PSObject.Properties['preparedPath'] -or
        -not [IO.Path]::IsPathRooted($prepared[0].preparedPath) -or
        -not $prepared[0].PSObject.Properties['changed'] -or $prepared[0].changed -isnot [bool] -or
        -not $prepared[0].PSObject.Properties['fingerprint'] -or $prepared[0].fingerprint -notmatch '^[0-9a-f]{64}$') {
        throw 'Studio returned an invalid asset resource preparation result.'
    }
    $value=$prepared[0]
    Write-Host "Asset resources: $($value.converted) converted, $($value.reused) reused, $($value.missing) missing."
    if ($value.missing -gt 0) { Write-Warning 'Missing resources can produce image fallbacks or silence. Gallery entries with missing sources are omitted. See the native resource diagnostics and log.' }
    return [pscustomobject]@{PreparedPath=$value.preparedPath;Changed=$value.changed;Fingerprint=$value.fingerprint;
        Converted=$value.converted;Reused=$value.reused;Missing=$value.missing;ScratchStateFile=$scratchState;Asset=$Asset}
}

function Get-HudResourceProfileStatePath {
    param([string]$StateFile)
    if ($StateFile) { return [IO.Path]::GetFullPath($StateFile) }
    return [IO.Path]::GetFullPath((Join-Path $env:LOCALAPPDATA 'DMeloper\WallpaperHUD\dev\studio\probe-state.bin'))
}

function Get-HudResourceReceiptPath {
    param([string]$ProjectRoot,[string]$StateFile,[string]$Asset)
    $identity=(Get-HudResourceProfileStatePath -StateFile $StateFile).ToLowerInvariant()+'|'+$Asset
    $hasher=[Security.Cryptography.SHA256]::Create()
    try { $key=([BitConverter]::ToString($hasher.ComputeHash([Text.Encoding]::UTF8.GetBytes($identity)))).Replace('-','').ToLowerInvariant() }
    finally { $hasher.Dispose() }
    return Join-Path $ProjectRoot ('.cache\asset-resources\launcher\applied\'+$key+'.json')
}

function Test-HudAssetResourcesApplied {
    param([string]$ProjectRoot,[string]$StateFile,[Parameter(Mandatory=$true)]$Preparation)
    if ($Preparation.Changed) { return $false }
    $profileState=Get-HudResourceProfileStatePath -StateFile $StateFile
    if (-not (Test-Path -LiteralPath $profileState -PathType Leaf)) { return $false }
    $receiptPath=Get-HudResourceReceiptPath -ProjectRoot $ProjectRoot -StateFile $StateFile -Asset $Preparation.Asset
    try {
        $receipt=[IO.File]::ReadAllText($receiptPath,[Text.Encoding]::UTF8) | ConvertFrom-Json
        return $receipt.version -eq 1 -and $receipt.fingerprint -eq $Preparation.Fingerprint -and
            [string]::Equals($receipt.stateFile,$profileState,[StringComparison]::OrdinalIgnoreCase)
    } catch { return $false }
}

function Complete-HudAssetResourceRefresh {
    param(
        [Parameter(Mandatory=$true)][string]$ProjectRoot,
        [Parameter(Mandatory=$true)][string]$Executable,
        [Parameter(Mandatory=$true)]$Preparation,
        [string]$StateFile,
        [switch]$SourceOnly
    )
    $command=@{action='asset.refreshResources';preparedPath=$Preparation.PreparedPath;sourceOnly=[bool]$SourceOnly}
    $commandState=if ($SourceOnly) {$Preparation.ScratchStateFile} else {$StateFile}
    $response=Invoke-HudResourceNativeCommand -ProjectRoot $ProjectRoot -Executable $Executable -Command $command -StateFile $commandState
    if ($SourceOnly) { return }
    $fingerprint=$Preparation.Fingerprint
    $refreshed=@($response.operation.diagnostics | Where-Object { $_.PSObject.Properties['kind'] -and $_.kind -eq 'asset-resources-refreshed' })
    if ($refreshed.Count -eq 1 -and $refreshed[0].PSObject.Properties['fingerprint'] -and $refreshed[0].fingerprint -match '^[0-9a-f]{64}$') {
        $fingerprint=$refreshed[0].fingerprint
    }
    $receiptPath=Get-HudResourceReceiptPath -ProjectRoot $ProjectRoot -StateFile $StateFile -Asset $Preparation.Asset
    $temporary=$receiptPath+'.'+[Guid]::NewGuid().ToString('N')+'.tmp'
    try {
        $null=[IO.Directory]::CreateDirectory([IO.Path]::GetDirectoryName($receiptPath))
        $receipt=@{version=1;fingerprint=$fingerprint;stateFile=(Get-HudResourceProfileStatePath -StateFile $StateFile)}
        [IO.File]::WriteAllText($temporary,($receipt | ConvertTo-Json),[Text.UTF8Encoding]::new($false))
        if (Test-Path -LiteralPath $receiptPath) { [IO.File]::Replace($temporary,$receiptPath,[NullString]::Value) }
        else { [IO.File]::Move($temporary,$receiptPath) }
    } catch {
        Write-Warning 'Resources were applied, but the local incremental receipt could not be saved. The next refresh will synchronize again.'
    } finally { Remove-Item -LiteralPath $temporary -Force -ErrorAction SilentlyContinue }
}
