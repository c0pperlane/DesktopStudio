[CmdletBinding()]
param([Parameter(Mandatory,Position=0)][ValidateSet('create','validate','preview','pack','dev')][string]$Command,
      [Parameter(Mandatory,Position=1)][string]$Project,
      [ValidateSet('isolated','native','rust','theme')][string]$Template='isolated',[string]$Output,[string]$Wasmtime,[string]$Compiler,[string]$Profile)
$ErrorActionPreference='Stop'
 . (Join-Path $PSScriptRoot 'theme-validation.ps1')
$projectPath=[IO.Path]::GetFullPath($Project)
if($Command -eq 'create'){
    if(Test-Path -LiteralPath $projectPath){throw 'Choose a new project directory.'}
    Copy-Item -LiteralPath (Join-Path $PSScriptRoot $Template) -Destination $projectPath -Recurse
    Write-Output $projectPath
    return
}
$m=Get-Content -Raw -LiteralPath (Join-Path $projectPath 'manifest.json') | ConvertFrom-Json
if($m.api -ne 1 -or $m.id -cnotmatch '^[a-z][a-z0-9-]{0,32}(\.[a-z][a-z0-9-]{0,32})+$' -or $m.version -notmatch '^\d{1,4}\.\d{1,4}\.\d{1,4}$' -or !$m.publisher -or !$m.name){throw 'Invalid manifest identity, version, or publisher.'}
if(($m.kind -eq 'isolated' -and $m.entry -notin 'widget.wat','widget.wasm','theme.json') -or ($m.kind -eq 'native' -and $m.entry -ne 'widget.dll') -or $m.kind -notin 'isolated','native'){throw 'Entry does not match the declared channel.'}
$isTheme = $m.entry -ceq 'theme.json'
if($isTheme) { Test-ThemeManifest $m }
elseif($m.refreshSeconds -lt 1 -or $m.refreshSeconds -gt 86400 -or @($m.capabilities | Where-Object {$_ -and $_ -notin 'clock','uptime','memory','settings','https','input'}).Count){throw 'Unsupported cadence or capability.'}
$entry=Join-Path $projectPath $m.entry
if($Compiler -and $m.kind -eq 'native'){
    & $Compiler -O2 -shared -static (Join-Path $projectPath 'widget.cpp') -o $entry
    if($LASTEXITCODE){throw "Native build failed ($LASTEXITCODE)"}
}
if(!(Test-Path -LiteralPath $entry -PathType Leaf)){throw "Build the project entry first: $entry"}
if((Get-Item -LiteralPath $entry).Length -gt 16MB){throw 'Entry exceeds 16 MiB.'}
if($isTheme){$stream=[IO.File]::OpenRead($entry);try{$themeValues=Read-StudioTheme -Stream $stream -Length $stream.Length}finally{$stream.Dispose()}}
if($Command -eq 'validate'){Write-Output "Valid $($m.kind) addon $($m.id) $($m.version)";return}
if($Command -eq 'dev'){
    $app=Join-Path (Split-Path $PSScriptRoot -Parent) 'Addons.exe'
    if(!(Test-Path -LiteralPath $app)){$app=Join-Path (Split-Path $PSScriptRoot -Parent) 'bin\Addons.exe'}
    $arguments=@('--dev',('"'+$projectPath+'"'))
    if($Profile){$arguments+=@('--profile',('"'+[IO.Path]::GetFullPath($Profile)+'"'))}
    $dev=Start-Process $app -ArgumentList $arguments -NoNewWindow -PassThru
    try{$dev.WaitForExit();if($dev.ExitCode){throw "Development host failed ($($dev.ExitCode))"}}
    finally{if(!$dev.HasExited){$dev.Kill()};$dev.Dispose()}
    return
}
if($Command -eq 'preview'){
    if($isTheme){$themeValues | ConvertTo-Json;return}
    if($m.kind -eq 'native'){throw 'For native preview, package and install in the experimental catalog. It runs under your Windows account.'}
    if(!$Wasmtime){$Wasmtime=Join-Path (Split-Path $PSScriptRoot -Parent) 'wasmtime.exe'}
    '{"uptimeSeconds":3600}' | & $Wasmtime run -C 'cache=n' -W 'fuel=5000000' -W 'max-memory-size=16777216' $entry
    if($LASTEXITCODE){throw 'Isolated preview failed.'}
    return
}
if(!$Output){$Output=Join-Path $projectPath "$($m.id)-$($m.version).dsaddon"}
if(Test-Path -LiteralPath $Output){throw "Output exists: $Output"}
Add-Type -AssemblyName System.IO.Compression
Add-Type -AssemblyName System.IO.Compression.FileSystem
$zip=[IO.Compression.ZipFile]::Open([IO.Path]::GetFullPath($Output),[IO.Compression.ZipArchiveMode]::Create)
try{foreach($name in @('manifest.json',$m.entry)){[IO.Compression.ZipFileExtensions]::CreateEntryFromFile($zip,(Join-Path $projectPath $name),$name) | Out-Null}}finally{$zip.Dispose()}
Write-Output ([IO.Path]::GetFullPath($Output))
