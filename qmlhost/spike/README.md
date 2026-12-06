# QML host spike (Phase 2, step 1: go/no-go)

Spike for `docs/quickshell-plan.md` §10 Phase 2.1. Throwaway code; nothing here is wired
into `build.ps1`, `bin\` or the runtime.

**Verdict: GO.** Qt 6.10.3 MSVC builds cleanly with the existing Build Tools. Offscreen `--render`
writes correct straight-alpha PNGs on D3D11 and on OpenGL. A frameless, topmost, no-activate tool
window composes per-pixel alpha correctly on **both** D3D11 and OpenGL. AppBar reservation and
removal work. Click-through works by region and for the whole window. The trimmed deploy is about
66 MiB on disk and 25 MiB zipped.

## Versions

| Item | Value |
|---|---|
| Qt | **6.10.3** (latest 6.10 patch on the mirror; 6.11.3 and 6.12.1 also exist) |
| Arch | `win64_msvc2022_64` |
| Install path | `%TEMP%\qt-desktopstudio\6.10.3\msvc2022_64` |
| Extra modules | `qt5compat qtshadertools qtimageformats` |
| Base archive already includes | qtbase, qtdeclarative (Quick, Controls 2 with Basic/Material/FluentWinUI3/Universal/Fusion/Imagine, Effects/MultiEffect, Shapes, Dialogs, Layouts, labs.synchronizer), **qtsvg** (`plugins\imageformats\qsvg.dll`), qttools (windeployqt), qttranslations |
| Compiler | MSVC 19.44.35230 (Build Tools 2022 14.44), Windows SDK 10.0.26100 |
| CMake / generator | CMake 4.4.4, Ninja (from `pip install --user ninja`, `%APPDATA%\Python\Python312\Scripts\ninja.exe`) |
| aqtinstall | from `pip install --user aqtinstall`; the install took about 47 s |

## Commands

```
python -m pip install --user aqtinstall ninja
python -m aqt list-qt windows desktop                                   # 6.10.0 .. 6.10.3
python -m aqt list-qt windows desktop --modules 6.10.3 win64_msvc2022_64
python -m aqt install-qt windows desktop 6.10.3 win64_msvc2022_64 -O %TEMP%\qt-desktopstudio -m qt5compat qtshadertools qtimageformats

qmlhost\spike\build.cmd          # vcvars64 + cmake -G Ninja -> %TEMP%\qmlhost-spike-build\QmlHostSpike.exe

windeployqt --release --no-translations [--no-compiler-runtime] --qmldir qmlhost\spike\qml <stage>\QmlHostSpike.exe

set QSG_RHI_BACKEND=d3d11|opengl
QmlHostSpike --render qml\bar.qml out\bar-d3d11.png --size 800x120
QmlHostSpike --window-test --out out\window
```

CMake note: the RHI headers (`<rhi/qrhi.h>`) need `find_package(Qt6 COMPONENTS GuiPrivate)` and
`Qt6::GuiPrivate`. The QRhi API is semi-public with limited compatibility guarantees, so building it
prints a private-module warning. That is fine because we pin Qt anyway (§11).

## Results

### `--render` (QQuickRenderControl to an RHI texture, then readback)
- It never creates a native window. The render goes to an `RGBA8` QRhiTexture. The readback is
  premultiplied and is converted to ARGB32 for the PNG. A vertical flip is applied when
  `rhi->isYUpInFramebuffer()` (OpenGL).
- The sample `qml/bar.qml` has a translucent rounded pill, a MultiEffect drop shadow, a MultiEffect
  blur chip, a `Shape` (CurveRenderer, gradient fill, arcs), an SVG `Image`, Controls.Basic
  `Button`, `Qt5Compat.GraphicalEffects.Glow` and text.
- Output: `out\bar-d3d11.png` and `out\bar-opengl.png`. Both are 800x120 and identical in alpha
  statistics (11060 transparent, 79522 partial, 5418 opaque pixels). They also look identical, the
  orientation is correct, and the shadow fades into true alpha.

### `--window-test` (QQuickView with Frameless|StaysOnTop|Tool|WindowDoesNotAcceptFocus, alpha 8, transparent color)
The probe QML has four quarters: Q1 is alpha 0, Q2 is opaque red, Q3 is 50% blue, and Q4 is a
translucent pill with text. To make the check deterministic, an opaque green (0,200,0) topmost
Win32 window is placed directly under it. The screen is captured with `BitBlt` from the screen DC.

| Check | D3D11 | OpenGL |
|---|---|---|
| Q1 shows the backdrop (0,200,0) | yes, exact | yes, exact |
| Q2 is (255,0,0) | yes | yes |
| Q3 is a correct premultiplied blend (0,100,128) | yes, exact | yes, exact |
| Focus not stolen (`GetForegroundWindow` unchanged) | yes | yes |
| AppBar: `ABM_NEW`/`QUERYPOS`/`SETPOS` shrinks the work area by 40 px | yes (top 48 -> 88) | yes |
| `ABM_REMOVE` restores the work area | yes (top 48) | yes |
| `SetWindowRgn` region click-through (Q1 excluded) | `WindowFromPoint` passes through in Q1 and hits in Q2; drawing correct | same |
| `Qt::WindowTransparentForInput` whole-window click-through | passes through, drawing still correct | same |
| Total runtime | about 1.5 s | about 1.7 s |

**Transparency verdict: D3D11 (the default) is correct, and so is OpenGL.** The risk in §6 and §11
does not materialise on Qt 6.10.3 and Windows 11 26300. Qt itself puts `WS_EX_LAYERED` on the
translucent frameless window (exstyle `0x08080088` = NOACTIVATE|LAYERED|TOOLWINDOW|TOPMOST), and
composition is per-pixel correct. Keep D3D11 as the default. Keep `QSG_RHI_BACKEND=opengl` as a
per-shell escape hatch only.

Notes:
- Fully transparent pixels still **hit-test to the window** (`WindowFromPoint` on Q1 returned the
  window). Quickshell `mask` / empty regions therefore need `SetWindowRgn`, which clips drawing too
  and is fine for "invisible" regions. For an input-only mask with visible content, toggle
  `WS_EX_TRANSPARENT` on `WM_NCHITTEST` / mouse-move. The spike verified that toggling
  `Qt::WindowTransparentForInput` at runtime keeps rendering intact.
- On this machine the Desktop Studio top bar already owns an AppBar at the top (0..48). Our AppBar
  stacked below it at y=48..88, as expected. The work area changed briefly twice during the tests,
  so maximized windows may have reflowed.
- The AppBar is always removed: an RAII guard, the explicit `appbarRemove()`, a console Ctrl
  handler, and a 10 s watchdog thread that removes it and exits.
- Captures are in `out\window\window-<backend>-{baseline,shown,region,transparentForInput}.png`.

### Deploy size (windeployqt, Qt 6.10.3)

| Staging | Disk | Zip (deflate 9) |
|---|---|---|
| `bar.qml` only, as windeployqt gives it (includes vc_redist.x64.exe 24 MB, opengl32sw, dxcompiler, dxil, qmltooling) | 115.3 MiB | 60.6 MiB |
| Same, trimmed | 55.2 MiB | 21.8 MiB |
| **Full plan subset** (`qml/subset/subset.qml`: Controls Basic, Material and FluentWinUI3, Dialogs, Effects, Shapes, Layouts, Qt5Compat.GraphicalEffects, labs.synchronizer and folderlistmodel, QtCore, Svg, Network, ShaderTools), `--no-compiler-runtime` | 115.9 MiB | 44.9 MiB |
| **Same, trimmed** | **66.3 MiB** | **25.3 MiB** |

"Trimmed" drops opengl32sw.dll, dxcompiler.dll, dxil.dll, vc_redist, qmltooling\, and the unused
Imagine/Universal/Fusion/Windows/NativeStyle controls styles. A trimmed copy that also had
`D3Dcompiler_47.dll` removed (Windows 10+ ships it in System32) was re-run. It still passed
`--render` on D3D11 and OpenGL and passed `--window-test` on D3D11.

The biggest files are: dxcompiler.dll 13.6 to 20.8 MB (optional, D3D12 only); opengl32sw.dll
19.7 MB (optional, the Mesa software GL fallback); Qt6Core 9.8; Qt6Gui 9.1; Qt6Quick 6.2; Qt6Qml
5.1; d3dcompiler_47 4.0 to 4.5 (optional, in System32); Qt6ShaderTools 3.9 (keep it for the planned
runtime shader fix-up); Qt6QuickControls2Imagine 2.9 (optional); Qt6QuickDialogs2QuickImpl 2.7;
QuickTemplates2 1.9; Qt6OpenGL 1.9 (needed for the GL backend); Controls2 Material 1.7 and Basic 1.7;
Network 1.7; Universal 1.4 and Fusion 1.4 (optional).

windeployqt copies whichever `dxcompiler.dll` it finds in the environment. Under vcvars it took
the SDK's 1.9.2602 (14 MB) plus dxil. Without vcvars it took a 1.9.0 build (21 MB) and no dxil.
`qmlhost\build.ps1` should exclude both explicitly and pass `--no-compiler-runtime`.
The runtime already depends on the VC++ redistributable.

So the plan's estimate in §5 ("70–90 MB on disk, about 30 MB compressed") holds: **about 66 MiB /
25 MiB** before our own module DLLs. That is far under the updater's 256 MiB cap.

## Recommendation: GO

Design changes and confirmations for the plan:
1. **Pin Qt 6.10.3** (`win64_msvc2022_64`, modules `qt5compat qtshadertools qtimageformats`) in
   `build.ps1 -FetchTools`. The base archive already has Svg, Effects, Shapes and every Controls
   style, so no qtsvg module is needed.
2. **D3D11 is the default and is verified transparent.** Drop "DirectComposition required" from
   §6/§11. Treat OpenGL as a fallback switch and not as a requirement. opengl32sw.dll does not
   ship.
3. Use **`--render` with QQuickRenderControl and an RHI texture readback**, as in `main.cpp`
   `runRender`. It is fully offscreen and backend-agnostic. It needs `Qt6::GuiPrivate` for `rhi/qrhi.h`.
4. **PanelWindow mask:** use `SetWindowRgn` for masks where hidden means not drawn, plus a
   dynamic `WS_EX_TRANSPARENT` toggle for input-only masks. Alpha 0 alone is **not** click-through.
5. Use `--no-compiler-runtime` and an explicit exclude list in the deploy step. Ship only the Basic,
   Material and FluentWinUI3 controls styles.
6. The bin\ layout question in §5 is still open. Qt DLLs must be loadable from the exe directory, so
   the simplest choice is `bin\qt\QmlHostCore.exe` with the windeployqt tree beside it, plus a tiny
   `bin\QmlHost.exe` launcher. The untested alternative is a single `bin\QmlHost.exe` with
   `/DELAYLOAD` on the Qt DLLs, `AddDllDirectory(bin\qt)` before first use, and a `qt.conf`
   (`Prefix=qt`).

## Files
- `CMakeLists.txt`, `main.cpp`: the spike harness (`--render`, `--window-test`).
- `build.cmd`: vcvars64, then the CMake/Ninja build into `%TEMP%\qmlhost-spike-build`.
- `qml\bar.qml`, `qml\icon.svg`: render sample. `qml\probe.qml`: window-test probe. `qml\subset\subset.qml`: deploy-size probe, never rendered.
- `out\bar-d3d11.png`, `out\bar-opengl.png`, `out\window\*.png`: outputs.
- Staging dirs (temporary, not kept): `%TEMP%\qmlhost-spike-deploy`, `%TEMP%\qmlhost-spike-deploy-subset`, `%TEMP%\qmlhost-spike-deploy-trim`.
