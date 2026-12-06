param([string]$OutDir=(Join-Path $PSScriptRoot '..\bin'))
$ErrorActionPreference='Stop'
$OutDir=[IO.Path]::GetFullPath($OutDir)
[void][IO.Directory]::CreateDirectory($OutDir)
$framework=Join-Path $env:windir 'Microsoft.NET\Framework64\v4.0.30319'
$metadata=Join-Path $env:windir 'System32\WinMetadata'
$refs=@('System.dll','System.Core.dll','System.Xaml.dll','System.Xml.dll','System.Web.Extensions.dll','System.Drawing.dll',
    'System.Windows.Forms.dll','System.Management.dll','Microsoft.CSharp.dll','System.Runtime.dll','System.Runtime.InteropServices.WindowsRuntime.dll') |
    ForEach-Object { "/r:$framework\$_" }
$refs+=@('PresentationCore.dll','PresentationFramework.dll','WindowsBase.dll','UIAutomationClient.dll','UIAutomationTypes.dll','UIAutomationProvider.dll') | ForEach-Object { "/r:$framework\WPF\$_" }
$refs+=@('Windows.Foundation.winmd','Windows.UI.winmd','Windows.ApplicationModel.winmd','Windows.Data.winmd','Windows.Storage.winmd','Windows.Devices.winmd','Windows.Networking.winmd','Windows.Security.winmd','Windows.Media.winmd') |
    ForEach-Object { "/r:$metadata\$_" }
$sources=@(Get-ChildItem -LiteralPath $PSScriptRoot -Filter '*.cs' -File | ForEach-Object FullName)
$sources+=Join-Path $PSScriptRoot '..\studio\PanelPreferences.cs'
$sources+=@('EdgeShape.cs','IslandFace.cs','IslandPreferences.cs','IslandDashboard.cs','SurfaceMaterial.cs') | ForEach-Object { Join-Path $PSScriptRoot ('..\studio\'+$_) }
# build.ps1 stamps one shared version into every executable.
if($env:DESKTOPSTUDIO_VERSION_SOURCE){$sources=@($sources)+$env:DESKTOPSTUDIO_VERSION_SOURCE}
& "$framework\csc.exe" /nologo /platform:x64 /target:winexe /optimize+ "/win32icon:$PSScriptRoot\..\installer\studio.ico" "/win32manifest:$PSScriptRoot\panels.manifest" "/out:$OutDir\Panels.exe" @refs @sources
if($LASTEXITCODE){throw 'Shell panels build failed.'}
& "$PSScriptRoot\identity\build.ps1" -OutDir $OutDir
Write-Output (Join-Path $OutDir 'Panels.exe')
