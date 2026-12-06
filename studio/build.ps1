param([string]$OutDir = (Join-Path $PSScriptRoot '..\bin'))
$ErrorActionPreference = 'Stop'
$framework = Join-Path $env:windir 'Microsoft.NET\Framework64\v4.0.30319'
$presentation = Join-Path $framework 'WPF'
[void][IO.Directory]::CreateDirectory($OutDir)
$dest = Join-Path $OutDir 'Studio.exe'
$refs = @('System.dll','System.Core.dll','System.Xaml.dll','System.Xml.dll','System.Web.Extensions.dll','System.Windows.Forms.dll','System.Drawing.dll') | ForEach-Object { '/reference:' + (Join-Path $framework $_) }
$refs += @('WindowsBase.dll','PresentationCore.dll','PresentationFramework.dll','UIAutomationTypes.dll','UIAutomationProvider.dll') | ForEach-Object { '/reference:' + (Join-Path $presentation $_) }
$refs += "/resource:$PSScriptRoot\palettes.json,palettes.json"
$sources = Get-ChildItem -LiteralPath $PSScriptRoot -Filter '*.cs' | ForEach-Object { $_.FullName }
# build.ps1 stamps one shared version into every executable.
if($env:DESKTOPSTUDIO_VERSION_SOURCE){$sources=@($sources)+$env:DESKTOPSTUDIO_VERSION_SOURCE}
& (Join-Path $framework 'csc.exe') /nologo /platform:x64 /target:winexe "/win32icon:$PSScriptRoot\..\installer\studio.ico" /optimize+ "/win32manifest:$PSScriptRoot\studio.manifest" "/resource:$PSScriptRoot\Studio.xaml,Studio.xaml" "/out:$dest" @refs @sources
if ($LASTEXITCODE -ne 0) { throw "Studio build failed ($LASTEXITCODE)" }
Write-Output $dest
