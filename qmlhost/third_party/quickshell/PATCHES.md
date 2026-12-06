# Vendored Quickshell: local patches

Upstream: https://git.outfoxxed.me/quickshell/quickshell (GitHub mirror quickshell-mirror/quickshell)
Version 0.3.2, commit `9b0f339b19057f4731bf3b48293307d7ef241671`. License: LGPL-3.0 (`LICENSE`;
`LICENSE-GPL` is the GPL text the LGPL refers to).

Vendored directories: `cmake/`, `src/{build,core,io,ipc,window,widgets,ui,debug,windowmanager,launch}`.
Upstream test directories were removed. `src/launch` is kept for reference only and is not built:
`qmlhost/src/host/launch.cpp` is its Windows fork. Not vendored: wayland, x11, services, dbus,
bluetooth, network, crash, i3, hyprland (Linux-only; Windows stubs live in `qmlhost/src/modules`).

Every changed line is marked `// DS-PATCH` (or `# DS-PATCH` in CMake). Patches are kept small.
Behaviour hooks that the host fills in are collected in one new file, `src/core/dshooks.{hpp,cpp}`.
With no hooks set, patched code behaves like upstream.

## New files
| File | Purpose |
|---|---|
| `src/core/dshooks.hpp/.cpp` | `qs::ds::hooks()`: screen filter/name/model/geometry, window show interception (render mode), generation-loaded and load-failed callbacks with structured `LoadError{file,line,column,message}`, `exitOnInitialFailure`, `showReloadPopup`, clock source. |

## Build / portability (MSVC, no POSIX)
| File | Change |
|---|---|
| `src/core/plugin.hpp` | `QS_REGISTER_PLUGIN` on MSVC uses a namespace-scope registrar (MSVC ignores `[[gnu::constructor]]`). |
| `src/core/plugin.cpp` | Plugin list is a function-local static (`qsPluginList()`), so registration order across TUs is safe. |
| `src/core/util.hpp` | `DROP_EMIT` uses `std::remove_cvref_t<decltype(object)>` (MSVC). |
| `src/core/instanceinfo.hpp` | `using pid_t = int;` on `_WIN32`. |
| `src/core/qmlglobal.cpp` | `unistd.h` guarded; `processId` uses `QCoreApplication::applicationPid()`; `updateScreens` applies the screen filter hook; `execDetached` calls `platformPrepare(..., detached=true)`. |
| `src/core/toolsupport.cpp` | `fcntl` guarded; qmlls tooling symlinks disabled on Windows (`updateTooling` returns false, `lockTooling` body guarded). |
| `src/core/desktopentry.cpp` | Path lists split on `QDir::listSeparator()`. |
| `src/core/logging.cpp` | `fcntl`/`sys/mman` guarded; no memfd log buffers / `copyFileData` / flock marker / `FcntlWaitThread` on Windows. |
| `src/core/debuginfo.cpp` | POSIX/DRM includes guarded; GPU info stub; system info from `QSysInfo`; environment from `QProcessEnvironment`. |
| `src/core/paths.cpp` | IPC path is the pipe name `quickshell-ipc-<id>`; runtime dir falls back to `RuntimeLocation/run`; no by-pid/by-path symlinks; instance locks use `LockFileEx`. |
| `src/ipc/ipc.cpp` | Uses `QsPaths::ipcPath(instanceId)` (named pipe) on Windows. |
| `src/core/CMakeLists.txt` | `libdrm` only when not `WIN32`; adds `dshooks.cpp`. |
| `src/widgets/CMakeLists.txt` | `NOHLSL` removed from both `qt6_add_shaders` calls (D3D11 needs HLSL). |

## Behaviour hooks
| File | Change |
|---|---|
| `src/core/qmlscreen.cpp` | `name`/`model` go through the screen-name hooks (DP-1 style aliases; real name in `model`); `x/y/width/height` through `qs::ds::screenGeometry` (fake screen in render mode). |
| `src/core/clock.cpp` | `QDateTime::currentDateTime()` -> `qs::ds::currentDateTime()` (fixed clock in render mode). |
| `src/core/rootwrapper.cpp` | Initial load failure exits only when `exitOnInitialFailure`; `loadFailed` hook on scanner and component errors (`qs:@/qs/...` URLs mapped back to file paths); `generationLoaded` hook after "Configuration Loaded"; reload popups gated by `showReloadPopup`. |
| `src/core/qsintercept.cpp` | Drive-letter paths (`C:/...`) get a leading `/` in `qs:` URLs and lose it again in the network access manager (case-insensitive on Windows drive letters and `.qml`/`.js`/`.mjs` extensions), so `import qs.*` works on Windows paths. |
| `src/core/scan.hpp/.cpp` | Comment/string/template-aware header & preprocessor scanner (`//@ if`/`elif`/`else`/`endif`, `pragma Singleton` anywhere in header, `;`/tab/single-quoted imports, `.js`/`.mjs` hashing & recursive scan, dynamic relative `.qml` subdir discovery, boundary-safe `scanDir`, safe `jsonToQml` escaping/int64/non-identifier keys, and Qt 6.10 compat for `id: char` & `RectangularShadow` corner radii). |
| `src/window/proxywindow.hpp/.cpp` | `showBackingWindow(bool)` routes `setVisible` through the `setWindowVisible` hook; new `virtual applyMask(region, hasMask)` (upstream behaviour by default) so the Windows PanelWindow can make masks input-only. |
| `src/windowmanager/windowmanager.cpp` | `WindowManager::instance()` falls back to an empty `WindowManager` when no provider is registered instead of throwing `std::bad_function_call`. |
| `src/io/processcore.hpp/.cpp` | `PlatformHooks {prepare, terminate, kill, signal, unparsedStderr}` and wrappers with upstream defaults. Implemented by `qmlhost/src/win/process_win.cpp` (job objects, `CREATE_NO_WINDOW`, shim/bash command resolution). |
| `src/io/process.cpp` | `csignal` guarded; `platformPrepare` before `start()`/`startDetached()` (on a copy of the command, so re-running a Process does not resolve the already-resolved `ds-shim` argv); `setRunning(false)` -> `platformTerminate`; destructor -> `platformKill`; `signal()` -> `platformSignal`; unparsed stderr -> `platformUnparsedStderr` (logged to `logs\qml.log`). |
| `src/io/fileview.cpp` | `setPath`: percent-decodes `file://` URLs via `QUrl::toLocalFile()`, resolves `qs:` and `root:` config URLs, and maps `file:///C:/x` to `C:/x`; the reader asks `qs::ds::hooks().pseudoFile` first for `/proc`, `/etc` paths (served by qmlhost/src/commands). |
| `src/io/socket.cpp` | Maps Unix socket paths (`/tmp/...`) to valid Windows Named Pipe names (`qs-sock-...`) and skips filesystem `QFile::remove` on `_WIN32`. |
| `src/core/dshooks.hpp` | `iconImage` / `iconExists` hooks (Windows apps by id or exe name, file paths). |
| `src/core/iconimageprovider.cpp` | `image://icon/<name>` parses combined `?path=`/`?fallback=` queries, handles Windows drive letters/extensions, and asks the `iconImage` hook when the icon theme has no such icon. |
| `src/core/qmlglobal.cpp` | `iconPath(name, true)` and `hasThemeIcon` also accept names the `iconExists` hook knows. |
| `src/core/desktopentry.hpp/.cpp` | `DesktopEntryManager::extraEntries`: entries appended to every scan (QmlHost: Windows AppsFolder apps, `qmlhost/src/host/appcatalog.cpp`). |

## Updating upstream
1. Copy the new upstream `cmake/` and the vendored `src/*` directories over this tree (keep `dshooks.*`).
2. `grep -rn DS-PATCH` in the old tree and re-apply each hunk listed above.
3. Rebuild with `qmlhost\build.ps1` and run `QmlHost --self-test` and `QmlHost --acceptance <dir>`.
