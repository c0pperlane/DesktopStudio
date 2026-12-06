param([string]$OutDir = (Join-Path $PSScriptRoot '..\bin'))
$ErrorActionPreference = 'Stop'
$OutDir = [IO.Path]::GetFullPath($OutDir)
$framework = Join-Path $env:WINDIR 'Microsoft.NET\Framework64\v4.0.30319'
$metadata = Join-Path $env:WINDIR 'System32\WinMetadata'
New-Item -ItemType Directory -Force $OutDir | Out-Null
$refs = @('System.Runtime.dll','System.Runtime.InteropServices.WindowsRuntime.dll','System.Core.dll','System.Web.Extensions.dll','System.dll') | ForEach-Object { "/r:$framework\$_" }
$refs += @('Windows.Foundation.winmd','Windows.Media.winmd','Windows.Storage.winmd') | ForEach-Object { "/r:$metadata\$_" }
$sources = @(Get-ChildItem -LiteralPath $PSScriptRoot -Filter '*.cs' | ForEach-Object FullName)
# build.ps1 stamps one shared version into every executable.
if($env:DESKTOPSTUDIO_VERSION_SOURCE){$sources=@($sources)+$env:DESKTOPSTUDIO_VERSION_SOURCE}
# Crash logging shared with Addons.exe.
$sources += Join-Path $PSScriptRoot '..\addons\CrashLog.cs'
& "$framework\csc.exe" /nologo /target:exe /platform:x64 /optimize+ "/out:$OutDir\Media.exe" @refs @sources
if ($LASTEXITCODE -ne 0) { throw 'Media provider compilation failed' }

