# Run in Windows PowerShell. Appx deployment calls are replaced with fixtures in this script.
param([Parameter(Mandatory=$true)][string]$OutDir)
$ErrorActionPreference = 'Stop'
$out = [IO.Path]::GetFullPath($OutDir)
$files = Join-Path $out 'PanelIdentity'
$helper = Join-Path $files 'Register.ps1'
& $helper -Check

Add-Type -AssemblyName System.IO.Compression.FileSystem
Add-Type -AssemblyName System.Drawing
$msix = [IO.Compression.ZipFile]::OpenRead((Join-Path $files 'DesktopStudio.Panels.unsigned.msix'))
function Read-XmlEntry([string]$Name) {
    $reader = [IO.StreamReader]::new($msix.GetEntry($Name).Open())
    try { return [xml]$reader.ReadToEnd() } finally { $reader.Dispose() }
}
try {
    $doc = Read-XmlEntry 'AppxManifest.xml'
    $map = Read-XmlEntry 'AppxBlockMap.xml'
    $executable = [Text.Encoding]::UTF8.GetString([IO.File]::ReadAllBytes((Join-Path $out 'Panels.exe')))
    $match = [regex]::Match($executable,'(?s)<assembly\s+xmlns="urn:schemas-microsoft-com:asm.v1".*?</assembly>')
    if (-not $match.Success) { throw 'Panels.exe lacks an embedded Win32 manifest.' }
    $binding = ([xml]$match.Value).assembly.msix
    if ($doc.Package.Identity.Name -ne $binding.packageName -or $doc.Package.Identity.Publisher -ne $binding.publisher -or
        $doc.Package.Applications.Application.Id -ne $binding.applicationId -or
        $doc.Package.Capabilities.Capability.Name -notcontains 'userNotificationListener') { throw 'Package and process manifests disagree.' }
    $hash = [Security.Cryptography.SHA256]::Create()
    try {
        foreach ($entry in $map.BlockMap.File) {
            $stream = $msix.GetEntry($entry.Name.Replace('\','/')).Open()
            try {
                if ([Convert]::ToBase64String($hash.ComputeHash($stream)) -ne $entry.Block.Hash) {
                    throw "SHA-256 block mismatch in $($entry.Name)."
                }
            } finally { $stream.Dispose() }
        }
    } finally { $hash.Dispose() }
    foreach ($logo in @(@('Square44',44),@('Square150',150),@('StoreLogo',50))) {
        $bitmap = [Drawing.Image]::FromFile((Join-Path $files ('Assets\'+$logo[0]+'.png')))
        try {
            if ($bitmap.Width -ne $logo[1] -or $bitmap.Height -ne $logo[1]) { throw 'Unexpected logo dimensions.' }
        } finally { $bitmap.Dispose() }
    }
} finally { $msix.Dispose() }

# Simulate ownership queries and record removals. These local functions shadow the system cmdlets.
$state = @{ Packages=@(); Paths=@{}; Removed=@() }
function Get-AppxPackage([string]$Name) { $state.Packages | Where-Object { $_.Name -eq $Name } }
function New-Object([string]$TypeName) {
    if ($TypeName -ne 'Windows.Management.Deployment.PackageManager') { throw "Unexpected fixture activation: $TypeName" }
    $manager = [pscustomobject]@{}
    Add-Member -InputObject $manager -MemberType ScriptMethod -Name FindPackageForUser -Value {
        param($sid,$fullName)
        [pscustomobject]@{ EffectiveExternalPath=$state.Paths[$fullName] }
    }
    return $manager
}
function Remove-AppxPackage([string]$Package) { $state.Removed += $Package }
& $helper -RemoveIfOwned
if ($state.Removed.Count) { throw 'Cleanup touched an absent registration.' }
$state.Packages = @(
    [pscustomobject]@{ Name='DesktopStudio.Panels'; Publisher='CN=Desktop Studio'; PackageFullName='otherCopy' },
    [pscustomobject]@{ Name='DesktopStudio.Panels'; Publisher='CN=Another vendor'; PackageFullName='otherPublisher' },
    [pscustomobject]@{ Name='DesktopStudio.Panels'; Publisher='CN=Desktop Studio'; PackageFullName='thisCopy' })
$state.Paths = @{ otherCopy=(Join-Path $out 'another'); otherPublisher=$out; thisCopy=$out }
& $helper -RemoveIfOwned -InstallDirectory $out
if ($state.Removed.Count -ne 1 -or $state.Removed[0] -ne 'thisCopy') { throw 'Uninstall ownership check failed.' }
Write-Output 'PASS panel manifest binding, MSIX hashes, logo sizes, and copy-specific uninstall'
