param([Parameter(Mandatory=$true)][string]$OutDir)
$ErrorActionPreference = 'Stop'
$identity = Join-Path ([IO.Path]::GetFullPath($OutDir)) 'PanelIdentity'
$assets = Join-Path $identity 'Assets'
[void][IO.Directory]::CreateDirectory($assets)
foreach ($name in @('AppxManifest.xml', 'Register.ps1', 'README.md')) {
    Copy-Item -LiteralPath (Join-Path $PSScriptRoot $name) -Destination (Join-Path $identity $name) -Force
}

# Derive all package logos from the largest PNG frame of the same ICO used by Studio.
Add-Type -AssemblyName System.Drawing
$icon = [IO.File]::ReadAllBytes((Join-Path $PSScriptRoot '..\..\installer\studio.ico'))
$offset = -1
for ($i = 0; $i -lt [BitConverter]::ToUInt16($icon,4); $i++) {
    $entry = 6 + 16 * $i
    if ($icon[$entry] -eq 0 -and $icon[$entry+1] -eq 0) {
        $offset = [BitConverter]::ToInt32($icon,$entry+12)
        $size = [BitConverter]::ToInt32($icon,$entry+8)
        break
    }
}
if ($offset -lt 0) { throw 'Expected a 256 px PNG frame in studio.ico.' }
$stream = [IO.MemoryStream]::new($icon,$offset,$size,$false)
$image = [Drawing.Image]::FromStream($stream)
try {
    foreach ($pair in @(@(44,'Square44'),@(150,'Square150'),@(50,'StoreLogo'))) {
        $length = [int]$pair[0]
        $bitmap = [Drawing.Bitmap]::new($length,$length)
        try {
            $graphics = [Drawing.Graphics]::FromImage($bitmap)
            try {
                $graphics.InterpolationMode = [Drawing.Drawing2D.InterpolationMode]::HighQualityBicubic
                $graphics.PixelOffsetMode = [Drawing.Drawing2D.PixelOffsetMode]::HighQuality
                $graphics.DrawImage($image,0,0,$length,$length)
            } finally { $graphics.Dispose() }
            $bitmap.Save((Join-Path $assets ($pair[1]+'.png')),[Drawing.Imaging.ImageFormat]::Png)
        } finally { $bitmap.Dispose() }
    }
} finally { $image.Dispose(); $stream.Dispose() }

if (-not ('DesktopStudio.Packaging.IdentityPackage' -as [type])) {
    Add-Type -Path (Join-Path $PSScriptRoot 'IdentityPackage.cs')
}
$ready = Join-Path $identity 'DesktopStudio.Panels.unsigned.msix'
$temporary = Join-Path $identity ([guid]::NewGuid().ToString('N')+'.tmp')
try {
    [DesktopStudio.Packaging.IdentityPackage]::Build($identity,$temporary)
    [IO.File]::Copy($temporary,$ready,$true)
} finally { if ([IO.File]::Exists($temporary)) { [IO.File]::Delete($temporary) } }
