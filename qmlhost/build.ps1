# Builds QmlHost (QmlHost.exe launcher + qt\QmlHostCore.exe) and stages a full deploy.
#
#   .\build.ps1 [-OutDir <dir>] [-QtDir <qt msvc2022_64 dir>] [-BuildDir <dir>] [-Version a.b.c.d] [-FetchTools] [-Clean]
#
# Defaults: Qt from qmlhost\.tools\qt\6.10.3\msvc2022_64 (install it with -FetchTools),
# out-of-tree build in %TEMP%\qmlhost-build, deploy to qmlhost\out. Requires MSVC 2022
# (Build Tools are enough), CMake >= 3.21 and Ninja (pip install ninja).
# .tools\ and .fixtures\ are local data and are never copied into the deploy.
#
# Deploy layout (also what the top-level build.ps1 puts in bin\):
#   <OutDir>\QmlHost.exe            launcher (no Qt, static CRT)
#   <OutDir>\QmlHostWmHelper.exe    elevated WM helper (/SUBSYSTEM:WINDOWS, no Qt, static CRT)
#   <OutDir>\qt\QmlHostCore.exe     + Qt (windeployqt, trimmed) + app-local MSVC runtime DLLs
#   <OutDir>\qt\samples\            bundled sample shells (--acceptance renders them)
#   <OutDir>\licenses\              Quickshell, Qt (LGPL/GPL + SBOMs), third_party licenses
# Only those paths are replaced, so -OutDir can be a shared bin\ that other components fill.
# The version resource of both exes comes from -Version (default: DESKTOPSTUDIO_VERSION).
[CmdletBinding()]
param(
    [string]$OutDir = '',
    [string]$QtDir = '',
    [string]$BuildDir = '',
    [string]$Version = $env:DESKTOPSTUDIO_VERSION,
    [switch]$FetchTools,
    [switch]$Clean
)

$ErrorActionPreference = 'Stop'
# Windows PowerShell 5.1 does not populate the script root inside param() defaults.
$Root = Split-Path -Parent $MyInvocation.MyCommand.Path
if (-not $OutDir) { $OutDir = Join-Path $Root 'out' }
if (-not $QtDir) { $QtDir = Join-Path $Root '.tools\qt\6.10.3\msvc2022_64' }
if (-not $BuildDir) { $BuildDir = Join-Path $env:TEMP 'qmlhost-build' }
$QtVersion = '6.10.3'
if (-not $Version) { $Version = '0.2.0.0' }
$parsedVersion = $null
if (-not [Version]::TryParse($Version, [ref]$parsedVersion) -or $parsedVersion.Revision -lt 0) { throw "Version must have four numbers: $Version" }
$Version = $parsedVersion.ToString()

function Step([string]$msg) { Write-Host "==> $msg" -ForegroundColor Cyan }
# Runs a native tool whose stderr chatter (CMake warnings, windeployqt notes) must not become a
# terminating error when the caller redirects this script's output under Windows PowerShell 5.1.
# Failures are still caught through $LASTEXITCODE.
function Native([scriptblock]$Run) {
    $old = $ErrorActionPreference; $ErrorActionPreference = 'Continue'
    try { & $Run 2>&1 | ForEach-Object { "$_" } } finally { $ErrorActionPreference = $old }
}

# ---- tools ------------------------------------------------------------------------------
# -FetchTools is idempotent: a Qt that already has every module we deploy is kept (the top-level
# build.ps1 -FetchTools passes it on every run).
$qtMarkers = @('bin\qmake.exe', 'bin\windeployqt.exe', 'qml\Qt5Compat\GraphicalEffects', 'bin\Qt6ShaderTools.dll',
               'plugins\imageformats\qwebp.dll', 'bin\Qt6Positioning.dll', 'bin\Qt6Multimedia.dll')
$qtComplete = -not ($qtMarkers | Where-Object { -not (Test-Path (Join-Path $QtDir $_)) })
if ($FetchTools -and $qtComplete) { Step "Qt $QtVersion already installed at $QtDir" }
if ($FetchTools -and -not $qtComplete) {
    Step "Installing Qt $QtVersion (aqtinstall) into .tools\qt"
    Native { python -m pip install --user --quiet aqtinstall ninja }
    if ($LASTEXITCODE -ne 0) { throw 'pip install failed' }
    $qtRoot = Join-Path $Root '.tools\qt'
    Native { python -m aqt install-qt windows desktop $QtVersion win64_msvc2022_64 -O $qtRoot -m qt5compat qtshadertools qtimageformats qtpositioning qtmultimedia }
    if ($LASTEXITCODE -ne 0) { throw 'aqt install failed' }
}

if (-not (Test-Path (Join-Path $QtDir 'bin\qmake.exe'))) {
    throw "Qt not found at $QtDir (run .\build.ps1 -FetchTools or pass -QtDir)"
}

# MSVC environment (vcvars64) imported into this process.
if (-not (Get-Command cl.exe -ErrorAction SilentlyContinue)) {
    $vcvars = $null
    $vswhere = Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio\Installer\vswhere.exe'
    if (Test-Path $vswhere) {
        $vs = & $vswhere -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
        if ($vs) { $vcvars = Join-Path $vs 'VC\Auxiliary\Build\vcvars64.bat' }
    }
    if (-not $vcvars -or -not (Test-Path $vcvars)) {
        $vcvars = 'C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\VC\Auxiliary\Build\vcvars64.bat'
    }
    if (-not (Test-Path $vcvars)) { throw 'MSVC 2022 (vcvars64.bat) not found' }
    Step "Loading MSVC environment"
    # 2>&1 inside cmd: vcvars prints harmless stderr (vswhere not on PATH) that a redirected
    # Windows PowerShell 5.1 caller would turn into a terminating error.
    $envDump = cmd /c "`"$vcvars`" >nul 2>&1 && set"
    foreach ($line in $envDump) {
        $i = $line.IndexOf('=')
        if ($i -gt 0) { [Environment]::SetEnvironmentVariable($line.Substring(0, $i), $line.Substring($i + 1), 'Process') }
    }
}

$extraPath = @('C:\Program Files\CMake\bin', (Join-Path $env:APPDATA 'Python\Python312\Scripts'))
foreach ($p in $extraPath) { if (Test-Path $p) { $env:PATH = "$p;$env:PATH" } }
foreach ($tool in 'cmake', 'ninja') {
    if (-not (Get-Command $tool -ErrorAction SilentlyContinue)) { throw "$tool not found on PATH" }
}

# ---- configure + build ------------------------------------------------------------------
$cacheFile = Join-Path $BuildDir 'CMakeCache.txt'
if (-not $Clean -and (Test-Path $cacheFile)) {
    $makeMatch = Select-String -LiteralPath $cacheFile -Pattern '^CMAKE_MAKE_PROGRAM:FILEPATH=(.+)$' | Select-Object -First 1
    if ($makeMatch -and -not (Test-Path $makeMatch.Matches[0].Groups[1].Value)) {
        Step "Removing stale CMakeCache.txt (cached Ninja path no longer exists)"
        Remove-Item -Force $cacheFile
    }
}
if ($Clean -and (Test-Path $BuildDir)) { Remove-Item -Recurse -Force $BuildDir }
Step "Configuring ($BuildDir)"
Native { cmake -S $Root -B $BuildDir -G Ninja -DCMAKE_BUILD_TYPE=Release "-DCMAKE_PREFIX_PATH=$QtDir" "-DQMLHOST_DS_VERSION=$Version" }
if ($LASTEXITCODE -ne 0) { throw 'cmake configure failed' }
Step "Building"
Native { cmake --build $BuildDir }
if ($LASTEXITCODE -ne 0) { throw 'build failed' }

# ---- stage ------------------------------------------------------------------------------
Step "Staging deploy to $OutDir"
$qtOut = Join-Path $OutDir 'qt'
$lic = Join-Path $OutDir 'licenses'
# Replace only what this script owns: -OutDir may be the shared bin\ (renders\ in out\ is kept too).
$owned = @('QmlHost.exe', 'QmlHostWmHelper.exe', 'qt', 'fonts', 'samples', 'licenses\Qt', 'licenses\Quickshell-*', 'licenses\Caelestia-*',
           'licenses\M3Shapes-*', 'licenses\rgbcx-*', 'licenses\MaterialColorUtilities-*', 'licenses\RoundedPolygonQmlJs-*', 'licenses\MSVC-*',
           'licenses\fonts')
foreach ($o in $owned) {
    Get-Item (Join-Path $OutDir $o) -Force -ErrorAction SilentlyContinue | Remove-Item -Recurse -Force
}
New-Item -ItemType Directory -Force $qtOut | Out-Null
Copy-Item (Join-Path $BuildDir 'QmlHost.exe') $OutDir
Copy-Item (Join-Path $BuildDir 'QmlHostWmHelper.exe') $OutDir
Copy-Item (Join-Path $BuildDir 'QmlHostCore.exe') $qtOut
# Multicall Linux-command shim (src/shim/ds-shim.cpp), next to QmlHostCore.exe.
if (Test-Path (Join-Path $BuildDir 'ds-shim.exe')) { Copy-Item (Join-Path $BuildDir 'ds-shim.exe') $qtOut }

# windeployqt scans a generated file importing every Qt module the capability table supports.
$caps = Get-Content -Raw (Join-Path $Root 'src\capabilities.json') | ConvertFrom-Json
$scan = Join-Path $BuildDir 'deploy-scan'
New-Item -ItemType Directory -Force $scan | Out-Null
$imports = @()
foreach ($m in $caps.modules.PSObject.Properties) {
    if ($m.Value.support -ne 'missing' -and -not $m.Name.StartsWith('Quickshell')) { $imports += "import $($m.Name)" }
}
$scanText = ($imports -join "`n") + "`nQtObject {}`n"
[IO.File]::WriteAllText((Join-Path $scan 'imports.qml'), $scanText, (New-Object Text.UTF8Encoding $false))

$windeployqt = Join-Path $QtDir 'bin\windeployqt.exe'
Native { & $windeployqt --release --no-translations --no-compiler-runtime `
    --qmldir $scan --qmldir (Join-Path $Root 'samples') --dir $qtOut (Join-Path $qtOut 'QmlHostCore.exe') }
if ($LASTEXITCODE -ne 0) { throw 'windeployqt failed' }

# Trim (see spike\README.md): software GL, D3D12 shader compilers, qmltooling, unused styles.
$trim = @('opengl32sw.dll', 'dxcompiler.dll', 'dxil.dll', 'vc_redist.x64.exe', 'qmltooling',
          # A copy of Windows' own System32\icuuc.dll (present on every supported Windows).
          'icuuc.dll', 'icuin.dll',
          'qml\QtQuick\Controls\Imagine', 'qml\QtQuick\Controls\Universal',
          'qml\QtQuick\Controls\Windows', 'qml\QtQuick\NativeStyle',
          'Qt6QuickControls2Imagine.dll', 'Qt6QuickControls2ImagineStyleImpl.dll',
          'Qt6QuickControls2Universal.dll', 'Qt6QuickControls2UniversalStyleImpl.dll',
          'Qt6QuickControls2WindowsStyleImpl.dll',
          # QtMultimedia (caelestia video wallpapers): keep the Media Foundation backend only.
          # FFmpeg would add ~19 MiB (avcodec/avformat/avutil/swscale/swresample + plugin).
          'multimedia\ffmpegmediaplugin.dll', 'avcodec-61.dll', 'avformat-61.dll',
          'avutil-59.dll', 'swresample-5.dll', 'swscale-8.dll',
          # Qt Sql (caelestia AppDb, image cache): SQLite only.
          'sqldrivers\qsqlodbc.dll', 'sqldrivers\qsqlpsql.dll', 'sqldrivers\qsqlmimer.dll',
          'sqldrivers\qsqlibase.dll', 'sqldrivers\qsqloci.dll', 'sqldrivers\qsqlmysql.dll')
foreach ($t in $trim) {
    $p = Join-Path $qtOut $t
    if (Test-Path $p) { Remove-Item -Recurse -Force $p }
}

# qmldir + .qmltypes of the built-in (static) modules, for qmlls / editors.
$modSrc = Join-Path $BuildDir 'qml_modules'
if (Test-Path $modSrc) {
    # The .qml files of QML-implemented types too: qmldir lists them, and qmllint/qmlls read them
    # (at run time `prefer :/qt/qml/...` keeps the engine on the copies compiled into the exe).
    Get-ChildItem $modSrc -Recurse -File -Include 'qmldir', '*.qmltypes', '*.qml' | ForEach-Object {
        $rel = $_.FullName.Substring($modSrc.Length + 1)
        $dest = Join-Path (Join-Path $qtOut 'qml') $rel
        New-Item -ItemType Directory -Force (Split-Path $dest) | Out-Null
        Copy-Item $_.FullName $dest -Force
    }
    # PanelWindow is registered uncreatable upstream (each platform registers its own); on Windows
    # QmlHost provides it, so tell qmlls/qmllint it can be instantiated.
    $winTypes = Join-Path $qtOut 'qml\Quickshell\_Window\quickshell-window.qmltypes'
    if (Test-Path $winTypes) {
        $t = [IO.File]::ReadAllText($winTypes)
        $t = [Text.RegularExpressions.Regex]::Replace($t, '(exports: \["Quickshell\._Window/PanelWindow 0\.0"\]\r?\n)\s*isCreatable: false\r?\n', '$1')
        [IO.File]::WriteAllText($winTypes, $t, (New-Object Text.UTF8Encoding $false))
    }
}

# Bundled shell fonts (Material Symbols Rounded, Rubik, CaskaydiaCove NF). QmlHost loads them
# for every shell before QML starts, so caelestia/end-4 render icon ligatures on a fresh device.
$fontsSrc = Join-Path $Root 'assets\fonts'
if (Test-Path -LiteralPath $fontsSrc) {
    $fontsOut = Join-Path $OutDir 'fonts'
    New-Item -ItemType Directory -Force $fontsOut | Out-Null
    Copy-Item -Path (Join-Path $fontsSrc '*') -Destination $fontsOut -Force
    $fontLic = Join-Path $lic 'fonts'
    New-Item -ItemType Directory -Force $fontLic | Out-Null
    Copy-Item -Path (Join-Path $fontsSrc '*LICENSE*'), (Join-Path $fontsSrc '*OFL*'), (Join-Path $fontsSrc 'README.md') -Destination $fontLic -Force -ErrorAction SilentlyContinue
} else {
    Write-Warning "No bundled fonts at $fontsSrc; imported shells may show icon names as text."
}

# Samples (bundled shells; --acceptance finds them in qt\samples) and licenses. Only the
# shipped sample sources: never .tools, .fixtures, renders or any fixture copy.
$samplesOut = Join-Path $qtOut 'samples'
Copy-Item -Recurse (Join-Path $Root 'samples') $samplesOut
Get-ChildItem $samplesOut -Recurse -Force -Directory |
    Where-Object { $_.Name -in '.git', '.fixtures', '.tools', 'renders', 'node_modules' } |
    Remove-Item -Recurse -Force
New-Item -ItemType Directory -Force $lic | Out-Null
Copy-Item (Join-Path $Root 'third_party\quickshell\LICENSE') (Join-Path $lic 'Quickshell-LICENSE-LGPL3.txt') -Force
Copy-Item (Join-Path $Root 'third_party\quickshell\LICENSE') (Join-Path $lic 'Quickshell.txt') -Force
Copy-Item (Join-Path $Root 'third_party\quickshell\LICENSE-GPL') (Join-Path $lic 'Quickshell-LICENSE-GPL3.txt') -Force
Copy-Item (Join-Path $Root 'third_party\quickshell\PATCHES.md') (Join-Path $lic 'Quickshell-PATCHES.md') -Force
foreach ($tp in @(@('caelestia-plugin', 'Caelestia'), @('m3shapes', 'M3Shapes'))) {
    $tpDir = Join-Path (Join-Path $Root 'third_party') $tp[0]
    if (Test-Path $tpDir) {
        Copy-Item (Join-Path $tpDir 'LICENSE') (Join-Path $lic ($tp[1] + '-LICENSE.txt')) -Force
        Copy-Item (Join-Path $tpDir 'LICENSE') (Join-Path $lic ($tp[1] + '.txt')) -Force
        Copy-Item (Join-Path $tpDir 'PATCHES.md') (Join-Path $lic ($tp[1] + '-PATCHES.md')) -Force
    }
}
$rgbcx = Join-Path $Root 'third_party\caelestia-plugin\3rdparty\rgbcx\LICENSE'
if (Test-Path $rgbcx) { Copy-Item $rgbcx (Join-Path $lic 'rgbcx-LICENSE.txt') -Force }
$mcuLic = Join-Path $Root 'third_party\material-color-utilities\LICENSE'
if (Test-Path $mcuLic) {
    Copy-Item $mcuLic (Join-Path $lic 'MaterialColorUtilities-LICENSE.txt') -Force
    Copy-Item $mcuLic (Join-Path $lic 'MaterialColorUtilities.txt') -Force
}
$rpLic = Join-Path $Root 'third_party\rounded-polygon-qmljs\LICENSE'
if (Test-Path $rpLic) {
    Copy-Item $rpLic (Join-Path $lic 'RoundedPolygonQmlJs-LICENSE.txt') -Force
    Copy-Item $rpLic (Join-Path $lic 'RoundedPolygonQmlJs.txt') -Force
}
# Qt is linked dynamically and unmodified (LGPL-3). aqt installs no license folder, so the GNU texts
# come from the vendored Quickshell copy, and Qt's own SBOMs (with every third-party licence text)
# for the modules we deploy go next to them.
$qtLicOut = Join-Path $lic 'Qt'
New-Item -ItemType Directory -Force $qtLicOut | Out-Null
Copy-Item (Join-Path $Root 'third_party\quickshell\LICENSE') (Join-Path $qtLicOut 'LICENSE.LGPL3.txt')
Copy-Item (Join-Path $Root 'third_party\quickshell\LICENSE-GPL') (Join-Path $qtLicOut 'LICENSE.GPL3.txt')
$qtLic = Join-Path $QtDir '..\..\Licenses'
if (Test-Path $qtLic) { Copy-Item -Recurse (Join-Path $qtLic '*') $qtLicOut -Force }
$sbomOut = Join-Path $qtLicOut 'sbom'
New-Item -ItemType Directory -Force $sbomOut | Out-Null
foreach ($m in 'qtbase', 'qtdeclarative', 'qt5compat', 'qtimageformats', 'qtmultimedia', 'qtpositioning', 'qtshadertools', 'qtsvg') {
    $spdx = Join-Path $QtDir "sbom\$m-$QtVersion.spdx"
    if (Test-Path $spdx) { Copy-Item $spdx $sbomOut }
}
$readme = @"
Qt $QtVersion (https://www.qt.io), used by QmlHostCore.exe under the GNU LGPL version 3
(LICENSE.LGPL3.txt; some tools and modules are also offered under GPL 3, LICENSE.GPL3.txt).
The Qt libraries in qt\ are the unmodified MSVC 2022 x64 binaries from download.qt.io, linked
dynamically, so they can be replaced with a compatible build. Source: https://download.qt.io/official_releases/qt/
sbom\ holds Qt's SPDX bills of materials for the deployed modules, including the licence texts of
the third-party code inside Qt.
"@
[IO.File]::WriteAllText((Join-Path $qtLicOut 'README.txt'), $readme, (New-Object Text.UTF8Encoding $false))

# MSVC 2022 runtime, app-local next to QmlHostCore.exe (the launcher links the CRT statically), so
# no Visual C++ Redistributable has to be installed. Every CRT DLL a deployed binary imports ships.
$crt = $null
if ($env:VCToolsRedistDir) {
    $c = Join-Path $env:VCToolsRedistDir 'x64\Microsoft.VC143.CRT'
    if (Test-Path $c) { $crt = $c }
}
if (-not $crt) {
    $redistRoots = @()
    $vswhere2 = Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio\Installer\vswhere.exe'
    if (Test-Path $vswhere2) {
        $vs2 = & $vswhere2 -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
        if ($vs2) { $redistRoots += (Join-Path $vs2 'VC\Redist\MSVC') }
    }
    $redistRoots += 'C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\VC\Redist\MSVC'
    foreach ($r in $redistRoots) {
        if ($crt -or -not (Test-Path $r)) { continue }
        $crt = Get-ChildItem $r -Directory | Where-Object { $_.Name -match '^\d+\.' } |
            Sort-Object { [Version]$_.Name } -Descending |
            ForEach-Object { Join-Path $_.FullName 'x64\Microsoft.VC143.CRT' } |
            Where-Object { Test-Path $_ } | Select-Object -First 1
    }
}
if (-not $crt) { throw 'MSVC runtime redist (VC\Redist\MSVC\<ver>\x64\Microsoft.VC143.CRT) not found' }
$crtNames = @(Get-ChildItem $crt -Filter '*.dll' | ForEach-Object { $_.Name.ToLowerInvariant() })
$dumpbin = Get-Command dumpbin.exe -ErrorAction SilentlyContinue
$needed = New-Object 'System.Collections.Generic.HashSet[string]'
if ($dumpbin) {
    $bins = Get-ChildItem $qtOut -Recurse -File -Include '*.exe', '*.dll' | Where-Object { $crtNames -notcontains $_.Name.ToLowerInvariant() }
    foreach ($b in $bins) {
        foreach ($line in (& $dumpbin.Source /nologo /dependents $b.FullName)) {
            $n = $line.Trim().ToLowerInvariant()
            if ($crtNames -contains $n) { [void]$needed.Add($n) }
        }
    }
} else {
    foreach ($n in 'vcruntime140.dll', 'vcruntime140_1.dll', 'msvcp140.dll', 'msvcp140_1.dll', 'msvcp140_2.dll') { [void]$needed.Add($n) }
}
# The base pair is always needed (and covers a dumpbin that printed nothing).
foreach ($n in 'vcruntime140.dll', 'vcruntime140_1.dll', 'msvcp140.dll') { [void]$needed.Add($n) }
foreach ($n in $needed) { Copy-Item (Join-Path $crt $n) $qtOut -Force }
Step ("MSVC runtime (app-local from {0}): {1}" -f $crt, (($needed | Sort-Object) -join ', '))

$size = (Get-ChildItem (Join-Path $OutDir 'QmlHost.exe'), (Join-Path $OutDir 'QmlHostWmHelper.exe'), $qtOut, (Join-Path $lic 'Qt') -Recurse -File | Measure-Object Length -Sum).Sum
Step ("Done: {0} ({1:N1} MiB)" -f (Join-Path $OutDir 'QmlHost.exe'), ($size / 1MB))
