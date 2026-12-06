param(
    [string]$Bin=(Join-Path $PSScriptRoot '..\bin'),
    [string]$Compiler=(Join-Path $env:TEMP 'llvm-mingw-20250430-ucrt-x86_64\bin\clang++.exe')
)
$ErrorActionPreference='Stop'
$fixture=Join-Path ([IO.Path]::GetTempPath()) ('DesktopStudio-native-taskbar-'+[guid]::NewGuid().ToString('N'))
[void][IO.Directory]::CreateDirectory($fixture)
try {
    foreach($name in 'Runtime.exe','Studio.exe'){Copy-Item -LiteralPath (Join-Path $Bin $name) -Destination $fixture}
    $driver=Join-Path $fixture 'NativeTaskbarTest.exe'
    & $Compiler -std=c++17 -static -municode (Join-Path $PSScriptRoot 'native-taskbar-lifecycle.cpp') -o $driver -luser32 -lole32 -loleaut32
    if($LASTEXITCODE){throw 'Native taskbar fixture compilation failed.'}
    & $driver $fixture
    if($LASTEXITCODE){throw 'Private native taskbar lifecycle failed.'}
} finally {
    $p=[IO.Path]::GetFullPath($fixture)
    if([IO.Path]::GetDirectoryName($p) -ne [IO.Path]::GetTempPath().TrimEnd('\') -or [IO.Path]::GetFileName($p) -notmatch '^DesktopStudio-native-taskbar-[a-f0-9]{32}$'){throw 'Unexpected fixture path.'}
    for($i=0;$i -lt 16;$i++){
        try {Remove-Item -LiteralPath $p -Recurse -Force -ErrorAction Stop;break}
        catch {if($i -eq 15){throw};Start-Sleep -Milliseconds 200}
    }
}

