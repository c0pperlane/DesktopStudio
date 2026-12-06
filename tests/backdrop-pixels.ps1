param([string]$Bin=(Join-Path $PSScriptRoot '..\bin'),[string]$Compiler)
# Opt-in: briefly shows a small nonactivating checkerboard on the interactive desktop.
$ErrorActionPreference='Stop'
$root=Split-Path $PSScriptRoot -Parent
if(!$Compiler){
    $found=Get-Command clang++.exe -ErrorAction SilentlyContinue
    if($found){$Compiler=$found.Source}
    else{$Compiler=Join-Path $env:TEMP 'llvm-mingw-20250430-ucrt-x86_64\bin\clang++.exe'}
}
$fixture=Join-Path ([IO.Path]::GetTempPath()) ('DesktopStudio-backdrop-'+[guid]::NewGuid().ToString('N'))
[void][IO.Directory]::CreateDirectory($fixture)
$exe=Join-Path $fixture 'BackdropPixels.exe'
$res=Join-Path $fixture 'palettes.o'
$dll=Join-Path $fixture 'StudioBackdrop.dll'
try{
    Copy-Item -LiteralPath (Join-Path $Bin 'StudioBackdrop.dll') -Destination $dll
    & (Join-Path (Split-Path $Compiler) 'windres.exe') -I (Join-Path $root studio) -I (Join-Path $root installer) -i (Join-Path $root runtime\palettes.rc) -O coff -o $res
    if($LASTEXITCODE){throw 'Compiling the fixture resources failed.'}
    & $Compiler (Join-Path $PSScriptRoot backdrop-pixels.cpp) $res -std=c++17 -O1 -static -Wno-missing-field-initializers -ld2d1 -ld3d11 -ldcomp -ldwrite -ldwmapi -ldxgi -lpdh -liphlpapi -lole32 -lshell32 -luuid -lgdi32 -lmsimg32 -lcomctl32 -luser32 -lwtsapi32 -lwindowscodecs -o $exe
    if($LASTEXITCODE){throw 'Compiling the fixture failed.'}
    & $exe
    if($LASTEXITCODE){throw 'The composited pixel check failed.'}
}finally{
    foreach($file in $exe,$res,$dll){if([IO.File]::Exists($file)){[IO.File]::Delete($file)}}
    [IO.Directory]::Delete($fixture)
}
