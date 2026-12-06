param([Parameter(Mandatory = $true)][string]$OutDir, [string]$Compiler, [string]$Version = $env:DESKTOPSTUDIO_VERSION)
$ErrorActionPreference = 'Stop'
if (!$Compiler) {
    $available = Get-Command clang++.exe -ErrorAction SilentlyContinue
    if ($available) { $Compiler = $available.Source }
    else { $Compiler = Join-Path $env:TEMP 'llvm-mingw-20250430-ucrt-x86_64\bin\clang++.exe' }
}
if (!(Test-Path -LiteralPath $Compiler)) { throw 'LLVM-MinGW clang++ is required. Pass -Compiler with its full path.' }
if (!$Version) { $Version = '0.2.0.0' }
$parsed = $null
if (![Version]::TryParse($Version, [ref]$parsed) -or $parsed.Revision -lt 0) { throw "Version must have four numbers: $Version" }
[void][IO.Directory]::CreateDirectory($OutDir)
$target = Join-Path $OutDir 'Runtime.exe'
$source = Join-Path $PSScriptRoot 'main.cpp'
$windres = Join-Path (Split-Path -Parent (Get-Command $Compiler).Source) 'windres.exe'
$scratch = Join-Path $env:TEMP ('desktop-studio-runtime-' + [guid]::NewGuid().ToString('N'))
[void][IO.Directory]::CreateDirectory($scratch)
$resource = Join-Path $scratch 'palettes.o'
$utf8 = New-Object Text.UTF8Encoding($false)
# The version resource (palettes.rc) and DESKTOPSTUDIO_BUILD_VERSION (lifecycle.hpp) take the version from
# this generated header; a quoted -D value would lose its quotes when Windows PowerShell 5.1 passes it on.
[IO.File]::WriteAllText((Join-Path $scratch 'desktop-studio-version.h'),
    "#define DS_VERSION_COMMA $($parsed.Major),$($parsed.Minor),$($parsed.Build),$($parsed.Revision)`n#define DS_VERSION_STRING `"$parsed`"`n",
    $utf8)
function New-DllVersionObject([string]$Internal, [string]$FileName, [string]$Desc) {
    $rc = Join-Path $scratch ($Internal + '.rc')
    $obj = Join-Path $scratch ($Internal + '.o')
    [IO.File]::WriteAllText($rc, @"
#include "desktop-studio-version.h"
1 VERSIONINFO
FILEVERSION DS_VERSION_COMMA
PRODUCTVERSION DS_VERSION_COMMA
FILEOS 0x40004
FILETYPE 0x2
BEGIN
  BLOCK "StringFileInfo"
  BEGIN
    BLOCK "040904b0"
    BEGIN
      VALUE "CompanyName", "Desktop Studio"
      VALUE "FileDescription", "$Desc"
      VALUE "ProductName", "Desktop Studio"
      VALUE "InternalName", "$Internal"
      VALUE "OriginalFilename", "$FileName"
      VALUE "FileVersion", DS_VERSION_STRING
      VALUE "ProductVersion", DS_VERSION_STRING
    END
  END
  BLOCK "VarFileInfo"
  BEGIN
    VALUE "Translation", 0x409, 1200
  END
END
"@, $utf8)
    & $windres -I $scratch -i $rc -O coff -o $obj
    if ($LASTEXITCODE -ne 0) { throw "Failed to compile version resource for $FileName" }
    return $obj
}
# Deterministic output: no link timestamp, no absolute source paths.
$deterministic = @('-Wl,--no-insert-timestamp', ('-ffile-prefix-map=' + (Split-Path $PSScriptRoot -Parent) + '=.'))
try {
    $backdropVer = New-DllVersionObject 'StudioBackdrop' 'StudioBackdrop.dll' 'Desktop Studio backdrop compositor'
    & $Compiler (Join-Path $PSScriptRoot 'host_backdrop.cpp') $backdropVer -std=c++17 -O2 -shared -static @deterministic -ldwmapi -lruntimeobject -lcoremessaging -lgdi32 -luser32 -lole32 -luuid -o (Join-Path $OutDir 'StudioBackdrop.dll')
    if ($LASTEXITCODE -ne 0) { throw "Backdrop compilation failed with exit code $LASTEXITCODE" }
    # Loaded into Explorer to forward live notification icons (tray_hook.cpp).
    $trayVer = New-DllVersionObject 'DesktopStudioTray' 'DesktopStudioTray.dll' 'Desktop Studio notification tray bridge'
    & $Compiler (Join-Path $PSScriptRoot 'tray_hook.cpp') $trayVer -std=c++17 -O2 -shared -static @deterministic -luser32 -lcomctl32 -o (Join-Path $OutDir 'DesktopStudioTray.dll')
    if ($LASTEXITCODE -ne 0) { throw "Tray hook compilation failed with exit code $LASTEXITCODE" }
    & $windres -I $scratch -I (Join-Path $PSScriptRoot '..\studio') -I (Join-Path $PSScriptRoot '..\installer') -i (Join-Path $PSScriptRoot 'palettes.rc') -O coff -o $resource
    if ($LASTEXITCODE -ne 0) { throw 'Failed to embed the runtime palettes and icon.' }
    # --build-id: a content-derived CodeView signature that crash.log records, so a crash maps to its exact binary.
    & $Compiler $source $resource -std=c++17 -O2 -static -municode -mwindows @deterministic '-Wl,--build-id' '-include' (Join-Path $scratch 'desktop-studio-version.h') '-DDESKTOPSTUDIO_BUILD_VERSION=DS_VERSION_STRING' -Wno-missing-field-initializers -ld2d1 -ld3d11 -ldcomp -ldwrite -ldwmapi -ldxgi -lpdh -liphlpapi -lole32 -lshell32 -luuid -lgdi32 -lmsimg32 -lcomctl32 -luser32 -lwtsapi32 -lwindowscodecs -loleaut32 -lversion -lsetupapi -lbthprops -lwlanapi -lshlwapi -o $target
    if ($LASTEXITCODE -ne 0) { throw "Runtime compilation failed with exit code $LASTEXITCODE" }
} finally {
    if (Test-Path -LiteralPath $scratch) { Remove-Item -LiteralPath $scratch -Recurse -Force }
}
