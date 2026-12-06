function Read-StudioTheme {
    param([Parameter(Mandatory)][IO.Stream]$Stream,[Parameter(Mandatory)][long]$Length)
    if ($Length -lt 2 -or $Length -gt 8192) { throw 'Themes must be 2–8192 UTF-8 bytes.' }
    $encoding = [Text.UTF8Encoding]::new($false,$true)
    $reader = [IO.StreamReader]::new($Stream,$encoding,$false,1024,$true)
    try { $json = $reader.ReadToEnd().TrimStart([char]0xfeff) }
    finally { $reader.Dispose() }
    $themeValues = ConvertFrom-Json -InputObject $json
    if ($themeValues -isnot [pscustomobject] -or @($themeValues.psobject.Properties).Count -eq 0) {
        throw 'A theme must contain at least one visual property.'
    }
    foreach ($property in $themeValues.psobject.Properties) {
        $value = $property.Value
        if ($property.Name -cin @('background','panel','text','muted','border','accent','accent2')) {
            if ($value -isnot [string] -or $value -cnotmatch '\A#[0-9A-Fa-f]{6}\z') { throw "Invalid color for $($property.Name)." }
        } elseif ($property.Name -ceq 'finish') {
            if ($value -isnot [string] -or $value -cnotin 'soft','tonal','outline','glass') { throw 'Unknown surface finish.' }
        } elseif ($property.Name -ceq 'radius') {
            if (($value -isnot [int] -and $value -isnot [long]) -or $value -lt 0 -or $value -gt 64) { throw 'Radius must be an integer from 0 to 64.' }
        } elseif ($property.Name -ceq 'font') {
            if ($value -isnot [string] -or $value -cne $value.Trim() -or $value -cnotmatch '\A[\p{L}\p{N}][\p{L}\p{M}\p{N} ._-]{0,63}\z') { throw 'Invalid local font family.' }
        } else {
            throw "Unsupported theme property $($property.Name)."
        }
    }
    return $themeValues
}
function Test-ThemeManifest {
    param([Parameter(Mandatory)]$Manifest)
    if ($Manifest.kind -cne 'isolated' -or $Manifest.entry -cne 'theme.json' -or
        ($null -ne $Manifest.refreshSeconds -and $Manifest.refreshSeconds -ne 0) -or
        ($null -ne $Manifest.capabilities -and @($Manifest.capabilities).Count -gt 0) -or $Manifest.endpoint) {
        throw 'A theme must use the isolated channel and declare visual properties only.'
    }
}
