# Pure contract helpers. Dot-sourcing this file only declares functions.
function Assert-HudStudioBootstrapContract {
    [CmdletBinding()]
    param([Parameter(Mandatory=$true)]$Contract)

    if ($null -eq $Contract) { throw 'Studio bootstrap contract must be an object.' }
    $properties=@($Contract.PSObject.Properties)
    if ($properties.Count -ne 2 -or
        -not ($properties.Name -ccontains 'Version') -or
        -not ($properties.Name -ccontains 'SourceImportMarker')) {
        throw 'Studio bootstrap contract must contain exactly Version and SourceImportMarker.'
    }
    $version=$Contract.Version
    $integer=($version -is [byte] -or $version -is [sbyte] -or
        $version -is [int16] -or $version -is [uint16] -or
        $version -is [int32] -or $version -is [uint32] -or
        $version -is [int64] -or $version -is [uint64])
    if (-not $integer -or $version -ne 1) {
        throw 'Studio bootstrap contract version must be integer 1.'
    }
    if ($Contract.SourceImportMarker -isnot [string] -or
        -not [regex]::IsMatch($Contract.SourceImportMarker,
            '\Asource-import-v[1-9][0-9]*\.done\z',
            [Text.RegularExpressions.RegexOptions]::CultureInvariant)) {
        throw 'Studio bootstrap contract sourceImportMarker must be an ASCII source-import-vN.done leaf name.'
    }
}

function Read-HudStudioBootstrapContract {
    [CmdletBinding()]
    param([Parameter(Mandatory=$true)][ValidateNotNullOrEmpty()][string]$ProjectRoot)

    $contractPath=Join-Path $ProjectRoot 'contracts\studio-bootstrap.json'
    try {
        $bytes=[IO.File]::ReadAllBytes($contractPath)
        $text=[Text.UTF8Encoding]::new($false,$true).GetString($bytes)
        # A strict two-member JSON grammar also rejects duplicate keys,
        # comments and trailing commas before PowerShell's permissive decoder.
        $jsonString='"(?:[^"\\\x00-\x1F]|\\(?:["\\/bfnrt]|u[0-9a-fA-F]{4}))*"'
        $jsonNumber='-?(?:0|[1-9][0-9]*)(?:\.[0-9]+)?(?:[eE][+-]?[0-9]+)?'
        $value='(?:'+$jsonString+'|'+$jsonNumber+'|true|false|null)'
        $space='[ \t\r\n]*'
        $pattern='\A'+$space+'\{'+$space+'(?<key1>'+$jsonString+')'+$space+':'+$space+
            '(?<value1>'+$value+')'+$space+','+$space+'(?<key2>'+$jsonString+')'+$space+':'+$space+
            '(?<value2>'+$value+')'+$space+'\}'+$space+'\z'
        $match=[regex]::Match($text,$pattern,[Text.RegularExpressions.RegexOptions]::CultureInvariant)
        if (-not $match.Success) { throw 'Expected exactly two strict JSON object members.' }
        $versionToken=$null;$markerToken=$null
        foreach ($index in @(1,2)) {
            $key=ConvertFrom-Json -InputObject $match.Groups["key$index"].Value -ErrorAction Stop
            $token=$match.Groups["value$index"].Value
            if ($key -ceq 'version' -and $null -eq $versionToken) { $versionToken=$token }
            elseif ($key -ceq 'sourceImportMarker' -and $null -eq $markerToken) { $markerToken=$token }
            else { throw 'Expected unique version and sourceImportMarker members only.' }
        }
        if ($versionToken -cne '1') { throw 'version must be integer 1.' }
        if ($null -eq $markerToken -or -not $markerToken.StartsWith('"')) {
            throw 'sourceImportMarker must be a string.'
        }
        $contract=[pscustomobject]@{
            Version=1
            SourceImportMarker=(ConvertFrom-Json -InputObject $markerToken -ErrorAction Stop)
        }
        Assert-HudStudioBootstrapContract -Contract $contract
        return $contract
    } catch {
        throw "Invalid Studio bootstrap contract '$contractPath': $($_.Exception.Message)"
    }
}

function Get-HudStudioSourceImportMarkerPath {
    [CmdletBinding()]
    param(
        [Parameter(Mandatory=$true)][ValidateNotNullOrEmpty()][string]$ProfileRoot,
        [Parameter(Mandatory=$true)]$Contract
    )

    Assert-HudStudioBootstrapContract -Contract $Contract
    return (Join-Path $ProfileRoot $Contract.SourceImportMarker)
}
