#requires -Version 5.1
[CmdletBinding(DefaultParameterSetName='Register')]
param(
    [Parameter(ParameterSetName='Check',Mandatory=$true)][switch]$Check,
    [Parameter(ParameterSetName='Remove',Mandatory=$true)][switch]$Remove,
    [Parameter(ParameterSetName='Cleanup',Mandatory=$true)][switch]$RemoveIfOwned,
    [Parameter(ParameterSetName='Cleanup')][string]$InstallDirectory
)
$ErrorActionPreference = 'Stop'
$external = [IO.Directory]::GetParent($PSScriptRoot).FullName
if ($InstallDirectory) { $external = [IO.Path]::GetFullPath($InstallDirectory) }
$manifest = Join-Path $PSScriptRoot 'AppxManifest.xml'
$signed = Join-Path $PSScriptRoot 'DesktopStudio.Panels.msix'
$name = 'DesktopStudio.Panels'
$publisher = 'CN=Desktop Studio'

function Get-Identity {
    @(Get-AppxPackage -Name $name | Where-Object { $_.Name -eq $name -and $_.Publisher -eq $publisher })
}

function Get-ExternalPath($Package) {
    $manager = New-Object Windows.Management.Deployment.PackageManager
    $registered = $manager.FindPackageForUser('', $Package.PackageFullName)
    return $registered.EffectiveExternalPath
}
function Assert-ThisCopy($Package) {
    $path = Get-ExternalPath $Package
    if (-not $path -or [IO.Path]::GetFullPath($path).TrimEnd('\') -ne $external.TrimEnd('\')) {
        throw "Windows associates this identity with a different folder ($path). Use Register.ps1 -Remove in that folder first."
    }
}

try {
    if (-not (Get-Command Add-AppxPackage).Parameters.ContainsKey('ExternalLocation')) {
        throw 'This version of Windows lacks external-location package support.'
    }
    $null = [Windows.Management.Deployment.PackageManager,Windows.Management.Deployment,ContentType=WindowsRuntime]
} catch {
    if ($RemoveIfOwned) { return }
    throw
}
if ($RemoveIfOwned) {
    try {
        $owned = @(Get-Identity | Where-Object {
            $path = Get-ExternalPath $_
            $path -and [IO.Path]::GetFullPath($path).TrimEnd('\') -eq $external.TrimEnd('\')
        })
    } catch { return }
    foreach ($package in $owned) {
        try { Remove-AppxPackage -Package $package.PackageFullName }
        catch { [Console]::Error.WriteLine($_.Exception.Message); exit 12 }
    }
    return
}
if ($Remove) {
    foreach ($entry in (Get-Identity)) {
        Assert-ThisCopy $entry
        Remove-AppxPackage -Package $entry.PackageFullName
    }
    Write-Output 'Desktop Studio Panels identity removed for this copy.'
    return
}

if (-not [IO.File]::Exists((Join-Path $external 'Panels.exe'))) { throw 'Place PanelIdentity next to Panels.exe before registering.' }
[xml]$document = [IO.File]::ReadAllText($manifest)
$identity = $document.Package.Identity
$app = $document.Package.Applications.Application
if ($identity.Name -ne $name -or $identity.Publisher -ne $publisher -or $app.Id -ne 'Panels' -or $app.Executable -ne 'Panels.exe') {
    throw 'The identity manifest does not match Desktop Studio Panels.'
}
foreach ($logo in @($document.Package.Properties.Logo,$app.VisualElements.Square44x44Logo,$app.VisualElements.Square150x150Logo)) {
    if (-not [IO.File]::Exists((Join-Path $external $logo))) { throw "Missing package logo: $logo" }
}
if ($Check) {
    Write-Output 'Desktop Studio Panels identity files are ready.'
    return
}

$existing = @(Get-Identity)
if ($existing.Count) {
    foreach ($entry in $existing) { Assert-ThisCopy $entry }
    Write-Output 'Desktop Studio Panels identity is already registered for this copy.'
    return
}
if ([IO.File]::Exists($signed)) {
    Add-Type -AssemblyName System.IO.Compression.FileSystem
    $archive = [IO.Compression.ZipFile]::OpenRead($signed)
    try {
        $reader = [IO.StreamReader]::new($archive.GetEntry('AppxManifest.xml').Open())
        try { [xml]$packaged = $reader.ReadToEnd() } finally { $reader.Dispose() }
        if ($packaged.Package.Identity.Name -ne $name -or $packaged.Package.Identity.Publisher -ne $publisher -or
            $packaged.Package.Applications.Application.Id -ne $app.Id -or $packaged.Package.Applications.Application.Executable -ne $app.Executable -or
            $packaged.Package.Capabilities.Capability.Name -notcontains 'userNotificationListener') { throw 'Unexpected signed panel identity.' }
    } finally { $archive.Dispose() }
    Add-AppxPackage -Path $signed -ExternalLocation $external
} else {
    try { Add-AppxPackage -Register -Path $manifest -ExternalLocation $external }
    catch {
        $first = ($_.Exception.Message -split "`r?`n" | Where-Object { $_.Trim() } | Select-Object -First 1)
        throw "Windows only registers unsigned apps with Developer Mode on (Settings > System > For developers). Windows reported: $first"
    }
}
$entries = @(Get-Identity)
if (-not $entries.Count) { throw 'Windows did not return the newly registered identity.' }
foreach ($entry in $entries) { Assert-ThisCopy $entry }
Write-Output 'Registered Desktop Studio Panels. Reopen the notification panel to request access from Windows.'
