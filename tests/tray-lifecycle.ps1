[CmdletBinding()]
param(
    [string]$Bin = (Join-Path $PSScriptRoot '..\bin'),
    [string]$Compiler = (Join-Path $env:TEMP 'llvm-mingw-20250430-ucrt-x86_64\bin\clang++.exe')
)
$ErrorActionPreference = 'Stop'
$fixture = Join-Path ([IO.Path]::GetTempPath()) ('DesktopStudio-tray-test-' + [guid]::NewGuid().ToString('N'))
[void][IO.Directory]::CreateDirectory($fixture)
$qmlRoot = Join-Path $fixture 'qml-shells'
[void][IO.Directory]::CreateDirectory($qmlRoot)
$prevQmlRoot = $env:DESKTOPSTUDIO_QML_SHELLS_ROOT
$env:DESKTOPSTUDIO_QML_SHELLS_ROOT = $qmlRoot
try {
    foreach ($name in @('Studio.exe', 'Runtime.exe', 'Panels.exe')) {
        Copy-Item -LiteralPath (Join-Path $Bin $name) -Destination $fixture
    }
    $profile = Join-Path $fixture 'layout.json'
    [IO.File]::WriteAllText($profile, '{"version":1,"name":"Tray fixture","widgets":[]}')
    $driver = Join-Path $fixture 'TrayCheck.exe'
    & $Compiler -std=c++17 -static -municode (Join-Path $PSScriptRoot 'tray-lifecycle.cpp') -o $driver -luser32 -lshell32
    if ($LASTEXITCODE) { throw 'Could not build the tray lifecycle fixture.' }
    & $driver $fixture $profile
    if ($LASTEXITCODE) { throw 'Tray lifecycle fixture failed.' }
} finally {
    if ($null -eq $prevQmlRoot) { Remove-Item Env:\DESKTOPSTUDIO_QML_SHELLS_ROOT -ErrorAction SilentlyContinue } else { $env:DESKTOPSTUDIO_QML_SHELLS_ROOT = $prevQmlRoot }
    $resolved = [IO.Path]::GetFullPath($fixture)
    $prefix = [IO.Path]::Combine([IO.Path]::GetTempPath(), 'DesktopStudio-tray-test-')
    if ($resolved.StartsWith($prefix, [StringComparison]::OrdinalIgnoreCase)) {
        # Explorer's icon extraction and the image loader can briefly retain an executable mapping.
        for ($attempt = 0; $attempt -lt 20; $attempt++) {
            try {
                Remove-Item -LiteralPath $resolved -Recurse -Force -ErrorAction Stop
                break
            } catch {
                if ($attempt -eq 19) { throw }
                Start-Sleep -Milliseconds 250
            }
        }
    }
}
