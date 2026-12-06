param([Parameter(Mandatory)][string]$Bin,[string]$SigningKey)
$ErrorActionPreference='Stop'
$catalog=Join-Path $Bin 'catalog'
$stage=Join-Path $env:TEMP ('studio-catalog-test-'+[guid]::NewGuid().ToString('N'))
try{
    Copy-Item -LiteralPath $catalog -Destination $stage -Recurse
    $feed=Get-Content -Raw -LiteralPath (Join-Path $stage 'isolated.json') | ConvertFrom-Json
    $entry=$feed.packages | Where-Object { $_.manifest.id -eq 'studio.uptime' } | Select-Object -First 1
    & (Join-Path $PSScriptRoot 'publish.ps1') -Package (Join-Path $catalog $entry.file) -CatalogDir $stage -SigningKey $SigningKey
    $rsa=[Security.Cryptography.RSACryptoServiceProvider]::new();$rsa.PersistKeyInCsp=$false
    try{
        $rsa.FromXmlString([IO.File]::ReadAllText((Join-Path $stage 'publisher.pub')))
        $data=[IO.File]::ReadAllBytes((Join-Path $stage 'isolated.json'))
        $signature=[Convert]::FromBase64String([IO.File]::ReadAllText((Join-Path $stage 'isolated.json.sig')))
        if(!$rsa.VerifyData($data,'SHA256',$signature)){throw 'Published catalog signature did not verify.'}
    }finally{$rsa.Dispose()}
    Write-Output 'PASS   catalog owner can publish a verifiable update'
}finally{
    if((Test-Path -LiteralPath $stage) -and [IO.Path]::GetFullPath($stage).StartsWith([IO.Path]::GetFullPath($env:TEMP)+[IO.Path]::DirectorySeparatorChar,[StringComparison]::OrdinalIgnoreCase)){
        Remove-Item -LiteralPath $stage -Recurse -Force
    }
}
