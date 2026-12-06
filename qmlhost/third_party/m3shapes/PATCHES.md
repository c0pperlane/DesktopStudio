# Vendored M3Shapes

Upstream: https://github.com/soramanew/m3shapes, commit `32ad9ce328bb77ed349b40a3be10ee9ea610b8ab`
(2026-08-28; the commit caelestia-shell's flake.lock pins).

**Licence: Apache-2.0** (`LICENSE`). Apache-2.0 code may be combined into a GPL-3.0 work
(Desktop Studio / QmlHost), and the combined binary is distributed under GPL-3.0. Keep `LICENSE`
next to the sources and ship it in the deploy's `licenses\M3Shapes-LICENSE.txt` (build.ps1 does this).
The library is a C++ port of the Material 3 graphics-shapes library from Android Jetpack (also Apache-2.0).

## What is vendored
- `src/` unchanged (core, morph, shapes, qml, shaders), plus `LICENSE` and `README.md`.
- `CMakeLists.upstream.txt` is upstream's CMake, kept for reference and not used.

## Windows build (`qmlhost\src\compat\m3shapes\CMakeLists.txt`)
- `m3shapes-lib` is a static library holding core + morph + shapes. `qmlhost-m3shapes` is a static QML module `M3Shapes` 1.0 (MaterialShapeItem → `MaterialShape`) linked into `QmlHostCore.exe`.
- `qt_add_shaders` uses Qt's default targets, which include HLSL. Upstream did not pass `NOHLSL`, so it already works on D3D11.
- MSVC adds `_USE_MATH_DEFINES`. The GCC/Clang `-W...` options are dropped.

No source changes.
