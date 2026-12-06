# material-color-utilities (vendored)

- Upstream: https://github.com/material-foundation/material-color-utilities
- Commit: 0f07b68759989d4e065b806229daba6ad000695d (2026-11-23)
- License: Apache-2.0 (`LICENSE`), compatible with Desktop Studio's GPL-3.
- Contents: `cpp/` only, without the `*_test.cc` files. The include root is this folder (`#include "cpp/cam/hct.h"`).
- Target: `qmlhost-mcu` (static library, `CMakeLists.txt` is ours).

## Why

caelestia's CLI generates the `dynamic` scheme with materialyoucolor-python 3.0.x, a port of this library. QmlHost's `caelestia` command (`src/commands/material*.cpp`) uses the C++ HCT, quantizer (Wu + WSMeans), contrast, blend and temperature code from here.

The C++ port only implements the 2021 dynamic-colour spec. materialyoucolor 3.0.x defaults to the **2025** spec, so `src/commands/material_spec.cpp` has a DS port of the 2021 and 2025 colour specs and palettes, made from the TypeScript sources of the same commit and checked against materialyoucolor v3.0.4. The `cpp/dynamiccolor` and `cpp/scheme` code is compiled but not used.

## DS-PATCH list

| File | Change |
|---|---|
| `cpp/quantize/wsmeans.cc` | `absl::flat_hash_map` -> `std::unordered_map`, used for lookups only, so iteration order doesn't matter. Removes the abseil dependency. |
| `cpp/utils/utils.cc` | `HexFromArgb`: `absl::StrCat(absl::Hex(argb))` -> `snprintf("%x")`. Removes the abseil dependency. |
| `cpp/cam/hct_solver.cc`, `cpp/cam/viewing_conditions.h`, `cpp/utils/utils.cc` | C99 compound literals `(Vec3){...}` / `(ViewingConditions){...}` -> `Vec3{...}` / `ViewingConditions{...}`. MSVC rejects them with error C4576. |
| `cpp/score/score.h` | `fallback_color_argb = static_cast<int>(0xff4285f4u)`, because MSVC rejects the narrowing default member initializer (C2397). |
| `cpp/temperature/temperature_cache.h` | `#include <optional>`, which MSVC doesn't include transitively. |
