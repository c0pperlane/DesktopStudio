[CmdletBinding()]
param([Parameter(Mandatory)][string]$OutDir,[string]$Compiler,[string]$WasmtimeDir,[string]$SigningKey)
$ErrorActionPreference='Stop'
$OutDir=[IO.Path]::GetFullPath($OutDir)
$repo=Split-Path $PSScriptRoot -Parent
if(!$Compiler){$Compiler=Join-Path $env:TEMP 'llvm-mingw-20250430-ucrt-x86_64\bin\clang++.exe'}
if(!$WasmtimeDir){$WasmtimeDir=Join-Path $env:TEMP 'wasmtime-v51.0.0-x86_64-windows'}
New-Item -ItemType Directory -Force -Path $OutDir | Out-Null
$csc=Join-Path $env:WINDIR 'Microsoft.NET\Framework64\v4.0.30319\csc.exe'
$src=@(Get-ChildItem -LiteralPath $PSScriptRoot -Filter '*.cs' | ForEach-Object FullName)
$src+=Join-Path $repo 'shell\StudioChrome.cs'
# build.ps1 stamps one shared version into every executable.
if($env:DESKTOPSTUDIO_VERSION_SOURCE){$src=@($src)+$env:DESKTOPSTUDIO_VERSION_SOURCE}
# App theme opt-in rules shared with Studio, so both decide the same way.
$src+=Join-Path $repo 'studio\AppThemeConsent.cs'
# Lid fold's setting and status text, shared with Studio's Appearance → Effects.
$src+=Join-Path $repo 'studio\LidFold.cs'
& $csc /nologo /platform:x64 /optimize+ /target:winexe "/win32icon:$PSScriptRoot\..\installer\studio.ico" "/out:$OutDir\Addons.exe" /r:System.Windows.Forms.dll /r:System.Drawing.dll /r:System.Web.Extensions.dll /r:System.IO.Compression.dll /r:System.IO.Compression.FileSystem.dll $src
if($LASTEXITCODE){throw 'Addon manager build failed'}
Copy-Item -LiteralPath (Join-Path $WasmtimeDir 'wasmtime.exe') -Destination $OutDir -Force
$licenses=New-Item -ItemType Directory -Force -Path (Join-Path $OutDir 'licenses')
Copy-Item -LiteralPath (Join-Path $WasmtimeDir 'LICENSE') -Destination (Join-Path $licenses 'Wasmtime.txt') -Force
$catalog=New-Item -ItemType Directory -Force -Path (Join-Path $OutDir 'catalog')
$utf8=New-Object Text.UTF8Encoding($false)
if($SigningKey){
    $rsa=[Security.Cryptography.RSACryptoServiceProvider]::new(3072)
    $rsa.PersistKeyInCsp=$false
    $rsa.FromXmlString([IO.File]::ReadAllText($SigningKey))
}else{
    $scope=[Security.Cryptography.CspParameters]::new(24)
    $scope.KeyContainerName='DesktopStudio.PersonalCatalog.v1'
    $rsa=[Security.Cryptography.RSACryptoServiceProvider]::new(3072,$scope)
    $rsa.PersistKeyInCsp=$true
}
try{
    [IO.File]::WriteAllText((Join-Path $catalog 'publisher.pub'),$rsa.ToXmlString($false),$utf8)
    foreach($kind in 'isolated','native'){
        $stage=Join-Path ([IO.Path]::GetTempPath()) ('studio-sample-'+[guid]::NewGuid().ToString('N'))
        Copy-Item -LiteralPath (Join-Path $repo "sdk\$kind") -Destination $stage -Recurse
        try{
            $m=Get-Content -Raw -LiteralPath (Join-Path $stage 'manifest.json') | ConvertFrom-Json
            $file="$($m.id)-$($m.version).dsaddon";$output=Join-Path $stage $file
            & (Join-Path $repo 'sdk\ds.ps1') pack $stage -Compiler $Compiler -Output $output | Out-Null
            Copy-Item -LiteralPath $output -Destination (Join-Path $catalog $file) -Force
            $doc=@{api=1;channel=$kind;packages=@(@{manifest=$m;file=$file;sha256=(Get-FileHash -LiteralPath $output).Hash.ToLowerInvariant()})}
            if($kind -eq 'isolated'){
                $themeProject=Join-Path $repo 'sdk\theme'
                $theme=Get-Content -LiteralPath (Join-Path $themeProject 'manifest.json') -Raw | ConvertFrom-Json
                $themeFile="$($theme.id)-$($theme.version).dsaddon"
                $themeArchive=Join-Path $stage $themeFile
                & (Join-Path $repo 'sdk\ds.ps1') pack $themeProject -Output $themeArchive | Out-Null
                Copy-Item -LiteralPath $themeArchive -Destination (Join-Path $catalog $themeFile) -Force
                $doc.packages+=@{manifest=$theme;file=$themeFile;sha256=(Get-FileHash -LiteralPath $themeArchive).Hash.ToLowerInvariant()}
            }
            $feed=Join-Path $catalog "$kind.json"
            [IO.File]::WriteAllText($feed,($doc | ConvertTo-Json -Depth 8),$utf8)
            [IO.File]::WriteAllText("$feed.sig",[Convert]::ToBase64String($rsa.SignData([IO.File]::ReadAllBytes($feed),'SHA256')),$utf8)
        }finally{if(([IO.Path]::GetFullPath($stage)).StartsWith([IO.Path]::GetFullPath([IO.Path]::GetTempPath()),[StringComparison]::OrdinalIgnoreCase)){Remove-Item -LiteralPath $stage -Recurse -Force}}
    }
}finally{$rsa.Dispose()}
$target=Join-Path $OutDir 'sdk'
New-Item -ItemType Directory -Force -Path $target | Out-Null
Get-ChildItem -LiteralPath (Join-Path $repo 'sdk') | Copy-Item -Destination $target -Recurse -Force
Write-Output 'Built Addons.exe and signed isolated/native sample catalogs.'
