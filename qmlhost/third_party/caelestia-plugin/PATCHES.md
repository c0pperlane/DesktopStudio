# Vendored caelestia-shell plugin: local patches

Upstream: https://github.com/caelestia-dots/shell, directory `plugin/`, commit
`77a7e1e7acd35581dd278cd97de25f1e889c0a7c` (2026-11-28), copied from `qmlhost\.fixtures\caelestia\plugin`.
License: GPL-3.0 (`LICENSE`, the shell repository's licence). Desktop Studio is GPL-3.0 as well.
`3rdparty/rgbcx` keeps its own licence (`3rdparty/rgbcx/LICENSE`, MIT / public domain).

The upstream CMake files (`CMakeLists.txt`, `cmake/`, `src/**/CMakeLists.txt`) are kept for
reference only and are **not** used. The Windows build is `qmlhost\src\compat\caelestia\CMakeLists.txt`:
- each module (`Caelestia`, `.Settings`, `.Components`, `.Config`, `.State`, `.Models`, `.Services`,
  `.Blobs`, `.Images`, `.I18n`, `.Multimedia`, `.Shaders`) is a **static** QML module linked into
  `QmlHostCore.exe`;
- the `<core|config|settings|state|i18n>/x.hpp` include prefixes are generated forwarding headers,
  because upstream's symlinks need extra privileges on Windows;
- every `qt_add_shaders` drops upstream's `NOHLSL NOMSL` and builds `GLSL 300es,330` + `HLSL 50` +
  `MSL 12`, because the default Qt RHI on Windows is D3D11;
- the GCC/Clang `-W...` options are not used, and MSVC builds with `/utf-8 /permissive-`;
- libqalculate, libpipewire, aubio, libcava, lm_sensors and Qt DBus are not linked.

Changed lines in this tree are marked `DS-PATCH`.

## Patched upstream files
| File | Change |
|---|---|
| `src/Caelestia/Config/common.cpp` | `configDir()` uses `dscompat::xdgDir(Config)` (`$XDG_CONFIG_HOME`, else `$HOME/.config`) instead of `QStandardPaths::GenericConfigLocation`, which is `%LOCALAPPDATA%` on Windows. The C++ side and the QML side (`Quickshell.env("HOME")/.config`) now read the same `shell.json`: `<shell>\home\.config\caelestia\shell.json`. |
| `src/Caelestia/State/common.cpp` | `stateDir()` uses `$XDG_STATE_HOME`; `runtimeDir()` uses `$XDG_RUNTIME_DIR`, else `<state>/../runtime` inside the fake home. |
| `src/Caelestia/Multimedia/imagecache.cpp` | The image cache dir uses `$XDG_CACHE_HOME`. |
| `src/Caelestia/Config/userpaths.hpp` | `paths.wallpaperDir` defaults to `~/Pictures/Wallpapers`, as on Linux and in the `caelestia` CLI port, instead of the Windows Pictures folder. `utils/Paths.qml` expands `~` to `$HOME`. The default has to stay symbolic because the schema captures it at static init, before QmlHost sets HOME. QmlHost fills `home\Pictures\Wallpapers` with junctions to Windows' wallpaper folders (`home\.config\qmlhost\wallpapers.json`). |
| `src/Caelestia/I18n/Units.qml` | `formatSensorTemp(NaN)` returns an em dash. The Windows Cpu/Gpu services report NaN for an unavailable temperature (upstream reports 0, shown as "0°C"); HeroCard already shows an indeterminate bar for NaN. |
| `src/Caelestia/cutils.cpp` | `saveItem`, `copyFile`, `deleteFile`, and `toLocalFile` redirect `/tmp/...` (and `<drive>:/tmp/...` when no `<drive>:/tmp` directory exists) into `QDir::tempPath()` so Unix `/tmp` URLs work on Windows. |

The helper is `qmlhost\src\compat\caelestia\win\include\dscompat\xdg.hpp`.

## Translation units replaced on Windows
These are listed in the Windows CMake in place of the upstream files. The upstream files stay here, unbuilt.
The replacements live in `qmlhost\src\compat\caelestia\win\` and keep the class names and the QML API.

| Upstream | Windows replacement | Behaviour |
|---|---|---|
| `qalculator.cpp` (libqalculate) | `win/qalculator.cpp` | Built-in evaluator: arithmetic, `^`, `%`, `!`, constants, common functions. No units or currency. |
| `Services/audiocollector.*` and `audioprovider.*` (PipeWire `pw_stream`) | `win/services/dsaudiofeed.*` | Reads Desktop Studio's visualiser mapping `Local\DesktopStudio.Audio.<Media.exe pid>` (32 bands and 128 wave samples, seqlock). When no Media.exe is running it returns silence. Under `--fake-data` it returns a fixed spectrum. |
| `Services/cavaprovider.*` (libcava) | `win/services/cavaprovider.*` | Resamples the 32 bands to `bars`, then applies upstream's monstercat smoothing. |
| `Services/beattracker.*` (aubio) | `win/services/beattracker.*` | Bass-flux onset detector. BPM is the median of the last 16 intervals. The default is 120. |
| `Services/cpu.cpp` (`/proc/stat`, `/proc/cpuinfo`) | `win/services/cpu.cpp` | `GetSystemTimes` deltas. The name comes from the `ProcessorNameString` registry value. |
| `Services/memory.cpp` (`/proc/meminfo`) | `win/services/memory.cpp` | `GlobalMemoryStatusEx`, in KiB like upstream. |
| `Services/networkusage.cpp` (`/proc/net/dev`) | `win/services/networkusage.cpp` | `GetIfTable2`, counting connected hardware interfaces only. |
| `Services/storage.cpp` (`/sys/dev/block`, `sys/sysmacros.h`) | `win/services/storage.cpp` | One entry per fixed volume (`C:/`, ...). The system drive has `hasRoot`. |
| `Services/gpu.cpp` (`/sys/class/drm`, `nvidia-smi`, `glxinfo`, `lspci`) | `win/services/gpu.cpp` | The name comes from the first hardware DXGI adapter. Vendor `0x10DE` maps to Nvidia. Usage is PDH `\GPU Engine(*engtype_3D)\Utilization Percentage`. |
| `Services/sensorslib.cpp` (lm_sensors) | `win/services/sensorslib.cpp` | Stub: temperatures are unavailable (0). |
| `Services/sessionmanager.*` (logind over D-Bus) | `win/services/sessionmanager.*` | Logout uses `ExitWindowsEx`. Suspend and hibernate use `SetSuspendState`. Poweroff and reboot use `InitiateShutdownW`. These are refused while `QMLHOST_RENDER=1` (set by `--render`) or `QMLHOST_NO_POWER=1`. The `aboutToSleep`/`resumed` signals fire around a suspend that QmlHost itself starts. `lockRequested` is emitted for `loginctl lock-session` run by the shell (launcher Lock, idle actions), as logind does. `unlockRequested` is never emitted. |

`Services/hyprextras.*` and `hyprdevices.*` are built unchanged. Without `HYPRLAND_INSTANCE_SIGNATURE` they stay inert: no options, no keyboards, and messages are dropped.

## Updating upstream
1. Replace `src/`, `include/` and `3rdparty/` with the new upstream `plugin/` tree.
2. Re-apply the four `DS-PATCH` hunks (search the old tree for `DS-PATCH`).
3. Diff the upstream headers of the replaced units (`cpu.hpp`, `gpu.hpp`, `memory.hpp`, `networkusage.hpp`, `storage.hpp`, `sensorslib.hpp`) against the previous copies, and update `win/` when members change.
4. Diff `cavaprovider.hpp`, `beattracker.hpp` and `sessionmanager.hpp` for QML API changes. The `win/` copies are standalone.
5. Update the source lists in `qmlhost\src\compat\caelestia\CMakeLists.txt` from the upstream `CMakeLists.txt` files.
