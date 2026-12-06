[CmdletBinding()]
param([Parameter(Mandatory)][string]$Package,[Parameter(Mandatory)][string]$CatalogDir,[string]$SigningKey)
$ErrorActionPreference='Stop'
. (Join-Path $PSScriptRoot 'theme-validation.ps1')
Add-Type -AssemblyName System.IO.Compression.FileSystem
$zip=[IO.Compression.ZipFile]::OpenRead([IO.Path]::GetFullPath($Package))
try{
    $index=$zip.GetEntry('manifest.json')
    if(!$index -or $index.Length -gt 32768){throw 'Invalid package manifest'}
    $reader=[IO.StreamReader]::new($index.Open())
    try{$m=$reader.ReadToEnd() | ConvertFrom-Json}finally{$reader.Dispose()}
    if($m.api -ne 1 -or $m.id -cnotmatch '^[a-z][a-z0-9-]{0,32}(\.[a-z][a-z0-9-]{0,32})+$' -or $m.version -notmatch '^\d{1,4}\.\d{1,4}\.\d{1,4}$'){throw 'Invalid package ID or version'}
    if($m.kind -notin 'isolated','native' -or ($m.kind -eq 'native' -and $m.entry -ne 'widget.dll') -or ($m.kind -eq 'isolated' -and $m.entry -notin 'widget.wat','widget.wasm','theme.json')){throw 'Channel and entry do not match'}
    if($zip.Entries.Count -ne 2 -or !$zip.GetEntry($m.entry) -or $zip.GetEntry($m.entry).Length -gt 16MB){throw 'Invalid package entries'}
    if($m.entry -ceq 'theme.json'){Test-ThemeManifest $m;$theme=$zip.GetEntry('theme.json');$stream=$theme.Open();try{Read-StudioTheme -Stream $stream -Length $theme.Length | Out-Null}finally{$stream.Dispose()}}
}finally{$zip.Dispose()}
if($SigningKey){$rsa=[Security.Cryptography.RSACryptoServiceProvider]::new();$rsa.PersistKeyInCsp=$false;$rsa.FromXmlString([IO.File]::ReadAllText([IO.Path]::GetFullPath($SigningKey)))}
else{
    $scope=[Security.Cryptography.CspParameters]::new(24);$scope.KeyContainerName='DesktopStudio.PersonalCatalog.v1'
    $scope.Flags=[Security.Cryptography.CspProviderFlags]::UseExistingKey
    $rsa=[Security.Cryptography.RSACryptoServiceProvider]::new($scope)
}
try{
    $pub=Join-Path $CatalogDir 'publisher.pub'
    if(!(Test-Path -LiteralPath $pub) -or [IO.File]::ReadAllText($pub) -ne $rsa.ToXmlString($false)){throw 'Use the key trusted by this build.'}
    $indexPath=Join-Path $CatalogDir "$($m.kind).json"
    $old=[IO.File]::ReadAllBytes($indexPath);$signature=[Convert]::FromBase64String([IO.File]::ReadAllText("$indexPath.sig"))
    if(!$rsa.VerifyData($old,'SHA256',$signature)){throw 'Existing index signature is invalid'}
    $feed=Get-Content -LiteralPath $indexPath -Raw | ConvertFrom-Json
    $file="$($m.id)-$($m.version).dsaddon";$digest=(Get-FileHash -LiteralPath $Package).Hash.ToLowerInvariant()
    $entry=@{manifest=$m;file=$file;sha256=$digest}
    $destination=Join-Path $CatalogDir $file
    if((Test-Path -LiteralPath $destination) -and (Get-FileHash -LiteralPath $destination).Hash.ToLowerInvariant() -ne $digest){throw 'A published version is immutable; increment the version.'}
    if(!(Test-Path -LiteralPath $destination)){Copy-Item -LiteralPath $Package -Destination $destination}
    $feed.packages=@($feed.packages | Where-Object {$_.manifest.id -ne $m.id})+@($entry)
    $utf8=[Text.UTF8Encoding]::new($false);$bytes=$utf8.GetBytes(($feed | ConvertTo-Json -Depth 10))
    [IO.File]::WriteAllBytes("$indexPath.next",$bytes)
    [IO.File]::WriteAllText("$indexPath.sig.next",[Convert]::ToBase64String($rsa.SignData($bytes,'SHA256')),$utf8)
    Move-Item -LiteralPath "$indexPath.sig.next" -Destination "$indexPath.sig" -Force
    Move-Item -LiteralPath "$indexPath.next" -Destination $indexPath -Force
    Write-Output "Staged $file for the $($m.kind) HTTPS catalog."
}finally{$rsa.Dispose()}
