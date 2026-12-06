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
$windres = Join-Path (Split-Path -Parent (Get-Command $Compiler).Source) 'windres.exe'
$scratch = Join-Path $env:TEMP ('desktop-studio-lidfold-' + [guid]::NewGuid().ToString('N'))
[void][IO.Directory]::CreateDirectory($scratch)
try {
    $rc = Join-Path $scratch 'lidfold.rc'
    $obj = Join-Path $scratch 'lidfold.o'
    [IO.File]::WriteAllText($rc, @"
102 ICON "studio.ico"
1 VERSIONINFO
FILEVERSION $($parsed.Major),$($parsed.Minor),$($parsed.Build),$($parsed.Revision)
PRODUCTVERSION $($parsed.Major),$($parsed.Minor),$($parsed.Build),$($parsed.Revision)
FILEOS 0x40004
FILETYPE 0x1
BEGIN
  BLOCK "StringFileInfo"
  BEGIN
    BLOCK "040904b0"
    BEGIN
      VALUE "CompanyName", "Desktop Studio"
      VALUE "FileDescription", "Desktop Studio lid fold effect"
      VALUE "ProductName", "Desktop Studio"
      VALUE "InternalName", "LidFold"
      VALUE "OriginalFilename", "LidFold.exe"
      VALUE "FileVersion", "$parsed"
      VALUE "ProductVersion", "$parsed"
    END
  END
  BLOCK "VarFileInfo"
  BEGIN
    VALUE "Translation", 0x409, 1200
  END
END
"@, (New-Object Text.UTF8Encoding($false)))
    & $windres -I (Join-Path $PSScriptRoot '..\installer') -i $rc -O coff -o $obj
    if ($LASTEXITCODE -ne 0) { throw 'Failed to compile LidFold version resource.' }
    $deterministic = @('-Wl,--no-insert-timestamp', ('-ffile-prefix-map=' + (Split-Path $PSScriptRoot -Parent) + '=.'))
    & $Compiler (Join-Path $PSScriptRoot 'main.cpp') $obj -std=c++17 -O2 -static -municode -mwindows @deterministic -Wall -Wno-missing-field-initializers -Wno-unknown-pragmas `
        -ld3d11 -ldxgi -ldcomp -lole32 -loleaut32 -luuid -luser32 -lgdi32 -lwindowscodecs -lpowrprof -o (Join-Path $OutDir 'LidFold.exe')
    if ($LASTEXITCODE -ne 0) { throw "LidFold compilation failed with exit code $LASTEXITCODE" }
} finally {
    if (Test-Path -LiteralPath $scratch) { Remove-Item -LiteralPath $scratch -Recurse -Force }
}
