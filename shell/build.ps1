param([string]$OutDir = (Join-Path $PSScriptRoot '..\bin'))
$ErrorActionPreference = 'Stop'
$framework = Join-Path $env:WINDIR 'Microsoft.NET\Framework64\v4.0.30319'
$OutDir = [IO.Path]::GetFullPath($OutDir)
New-Item -ItemType Directory -Force $OutDir | Out-Null
$sources = @(Get-ChildItem -LiteralPath $PSScriptRoot -Filter '*.cs'|ForEach-Object FullName)
# build.ps1 stamps one shared version into every executable.
if($env:DESKTOPSTUDIO_VERSION_SOURCE){$sources=@($sources)+$env:DESKTOPSTUDIO_VERSION_SOURCE}
& "$framework\csc.exe" /nologo /target:winexe "/win32icon:$PSScriptRoot\..\installer\studio.ico" "/win32manifest:$PSScriptRoot\app.manifest" /platform:x64 /optimize+ "/out:$OutDir\ShellSettings.exe" /r:System.Core.dll /r:System.Windows.Forms.dll /r:System.Drawing.dll /r:System.Web.Extensions.dll @sources
if($LASTEXITCODE -ne 0){throw 'Shell settings compilation failed'}

