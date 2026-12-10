# Quickshell / QML shells on Desktop Studio: feasibility and design

Status: **implemented** (2026-11-29). Phase 2 is done and phase 3 is largely done; what works, what does not and the measured compatibility are in [§12](#12-implemented--limitations). The user guide is [qmlhost/README.md](../qmlhost/README.md). Originally a draft for approval (2026-11-28). Research notes behind this document (full API inventory, per-config dependency reports) live in the session notes folder: `research-quickshell-api.md`, `research-caelestia.md`, `research-end4.md`, `research-integration.md`.

## 1. Goal

Let users write ("vibecode") their own shell UI in QML, Quickshell-style, and run it on Windows next to, or instead of, Desktop Studio's own bar and dock. Stretch goal: import real Quickshell dotfiles as a zip, such as caelestia-dots/shell and end_4's dots-hyprland ("illogical-impulse"), and run as much of them as Windows allows.

## 2. What Quickshell is

- It is a C++ program (LGPL-3, Qt ≥ 6.6) that loads a `shell.qml`, provides QML modules, and hot-reloads by building a fresh `QQmlEngine` on every save. State carries across a reload: Scope and ShellRoot children match by index, Variants delegates by `modelData`, singletons by file URL, and `reloadableId` matches within a scope. Visible windows hand their native window to the new generation.
- It has 149 QML types across these modules:
  - `Quickshell` (ShellRoot, Scope, Variants, LazyLoader, PanelWindow, FloatingWindow, PopupWindow, Region, PersistentProperties, SystemClock, ScriptModel, ColorQuantizer, …)
  - `Quickshell.Io` (Process, StdioCollector, SplitParser, FileView, JsonAdapter, IpcHandler, Socket, …)
  - `Quickshell.Widgets` (ClippingRectangle, IconImage, WrapperItem, …)
  - `Quickshell.Wayland` (WlrLayershell, ScreencopyView, Toplevel, idle and shortcut inhibitors)
  - `Quickshell.Hyprland` (Hyprland singleton, workspaces, toplevels, monitors, dispatch, rawEvent, GlobalShortcut)
  - `Quickshell.I3`
  - `Quickshell.Services.{Pipewire, Mpris, UPower, Notifications, SystemTray, Pam, Greetd, Polkit}`
  - `Quickshell.Bluetooth`, `Quickshell.Networking`, `Quickshell.DBusMenu`
- Config conventions a host must reproduce:
  - `//@ pragma` header lines.
  - `import qs.<dir>`: each directory under the config root is synthesised into a module, `pragma Singleton` files become singletons, and `Name.qml.json` files also become singletons.
  - The `//@ if` preprocessor and `hasVersion()` (0.3).
  - XDG config, state and cache directories.
  - `qs ipc call`.
- PanelWindow is already a plugin hook upstream: the core type is uncreatable, and each platform registers its own implementation. A Windows backend fits the same hook.

## 3. What the two target configs actually use

| | caelestia-dots/shell (commits `77a7e1e` and `872554e`) | end_4 dots-hyprland `ii` (commit `21733c3`) |
|---|---|---|
| Size | 282 QML files, about 40k lines, plus its own C++ plugin (about 21k lines, 12 `Caelestia.*` modules) | 586 QML files, about 57k lines, no C++ plugin |
| Qt | ≥ 6.9, Quickshell git pin `9b0f339` | **≥ 6.10** (`Qt.labs.synchronizer`), Qt5Compat.GraphicalEffects (68 imports), Kirigami.Icon, KSyntaxHighlighting |
| Heaviest Quickshell use | Singleton 51, ScriptModel 35, Process 33, UPower 33, Bluetooth 32 | about 90 Process (95 `bash -c` strings), 143 execDetached, 71 GlobalShortcut, 30 IpcHandler, 8 ScreencopyView |
| External tools | `caelestia` Python CLI (scheme, wallpaper, record), nmcli, hyprctl, brightnessctl, ddcutil, cava (in its plugin), fish/qalc, notify-send, wl-copy | hyprctl, nmcli, brightnessctl/ddcutil, cliphist, wl-copy, ydotool, grim/slurp/tesseract, matugen, translate-shell, curl to AI APIs, a Python venv (OpenCV, materialyoucolor) |
| Window model | One full-screen transparent window per screen, with a click mask; four small windows reserve the edges | Many layer-shell panels (25 namespaces); blur and slide animations come from Hyprland rules, not from QML |
| Theme | `~/.local/state/caelestia/scheme.json`, written by pure Python (portable) | matugen writes `~/.local/state/quickshell/user/generated/colors.json` |
| Fonts | Google Sans Flex (bundled), Material Symbols Rounded, Rubik, CaskaydiaCove NF | Google Sans Flex, Material Symbols Rounded, JetBrains Mono NF, Readex Pro, Space Grotesk |
| Note | | Includes a **"waffle" family that clones Windows 11** (taskbar, Start, Action Center), a natural fit |

Both configs, and Quickshell's own ClippingRectangle, ship shaders compiled **without HLSL**. Qt on Windows defaults to D3D11, so either the host forces the OpenGL RHI backend, or the importer re-runs `qsb` to add HLSL.

## 4. Options considered

**A. Translator from a QML subset to Desktop Studio's widget model.** Rejected. Real configs are full QtQuick programs: JS logic, states and animations, Repeaters over models, shaders, Controls. A subset translator would run hello-world bars and essentially 0% of caelestia or end_4. A translator would also make vibecoding worse, since users want the real QML and Qt documentation to apply.

**B. Embed the real Qt 6 QML engine in a new host process and reimplement Quickshell's modules from scratch.** Works, but means rewriting 149 types and, more importantly, reproducing the reload, generation and `qs.` import machinery exactly. Divergences would break configs subtly.

**C (recommended). Embed Qt 6 and port Quickshell's platform-neutral core to Windows, then add Windows backends for the platform modules.**
- Licensing allows this: Quickshell is LGPL-3 and Desktop Studio is GPL-3. LGPL code may be incorporated into a GPL-3 program.
- What we reuse:
  - `src/core` (engine generations, reload, Reloadable, `qs.` module synthesis, pragmas, preprocessor, Variants, Scope, LazyLoader, ScriptModel, SystemClock, ColorQuantizer, PersistentProperties)
  - `src/io` (Process, FileView, JsonAdapter, IpcHandler, Socket)
  - `src/widgets`
  - all of these are mostly portable Qt
- What we write ourselves: Windows backends behind the same QML type names. Linux-only pieces such as signals, the crash handler and Unix sockets get `#ifdef`s or Windows equivalents (QLocalSocket becomes a named pipe).
- Fallback: if a core file proves too Linux-bound, clean-room it from our API inventory, which is option B per file.

## 5. Architecture

```
bin\
  QmlHost.exe          small launcher in bin\ (passes the runtime's desktopStudioSurface check, which needs exe dir == bin)
  qt\                  Qt runtime and plugins (windeployqt output), QmlHostCore.exe, our module plugins
     qml\Quickshell\...  Quickshell-compatible modules (.dll plus qmldir plus .qmltypes for qmlls)
%LOCALAPPDATA%\DesktopStudio\qml-shells\
  <id>\shell.json      manifest: name, source (zip, url, local), entry, enabled, compat profile, last diagnostics
  <id>\config\         the user's QML (what the zip unpacked to); this is the hot-reload root
  <id>\home\           fake HOME for the shell: .config, .local\state, .cache (XDG_* point here)
  <id>\logs\           qml.log (engine warnings and errors), diagnostics.json
```

The bin\ layout (`QmlHost.exe` vs `qt\QmlHostCore.exe`) is decided in the first spike. The alternative is a one-line widening of the `desktopStudioSurface` check (coordinated with the other session) so that the exe can live directly in `bin\qt\`.

**Host process (`qmlhost\`, C++17, MSVC 2022, CMake, Qt 6.10.x LTS-track):**
- One process per enabled shell, so a crashing config cannot take others down.
- Supervised like `IslandProcess`: a `--parent <pid>` argument, a named stop event, and three retries. Started by the runtime through a new small `runtime/qml_host.hpp`; the hook into `main.cpp` is a handful of lines, done in coordination.
- Qt, plugins and QML modules are fetched by `aqtinstall` into `%TEMP%` (like llvm-mingw and wasmtime) with `build.ps1 -FetchTools`. Estimated size of the shipped Qt subset: about 70–90 MB on disk, about 30 MB compressed in the installer, under the updater's 256 MiB cap. This is to be measured. The subset is Core, Gui, Qml, Quick, QuickControls2 (Basic, Material, Fluent), QuickShapes, QuickEffects, Svg, Qt5Compat.GraphicalEffects, Network, ShaderTools runtime, and the Labs Synchronizer. Kirigami.Icon and KSyntaxHighlighting get small compat stubs, not KDE.
- The Qt LGPL texts go in `bin\licenses\`. Qt is linked dynamically and unmodified, so it satisfies the LGPL.

**Harness modes, matching the rest of Desktop Studio:**
- `--self-test`: unit checks of the shim modules.
- `--render <shellDir> <out.png> [--screen WxH] [--time T] [--fake-data]`: offscreen render through `QQuickRenderControl`/grab, using deterministic fake services. This is the screenshot path, and it never shows windows on the real desktop.
- `--check <shellDir> [--json]`: static diagnostics (§8).
- `--acceptance <dir>`: renders the bundled sample shells plus the fixture configs and writes PNG/BMP samples and a JSON report.

## 6. Windows mapping of the Quickshell API

| Quickshell | Windows backend | Verdict |
|---|---|---|
| PanelWindow / WlrLayershell (anchors, margins, exclusiveZone, layer, keyboardFocus, mask) | Frameless, transparent, topmost QQuickWindow (`WS_EX_TOOLWINDOW`, `WS_EX_NOACTIVATE` unless focusable). `exclusiveZone` becomes an AppBar (`ABM_NEW`/`SETPOS`). `layer: Background` becomes a bottom-most window (WorkerW for real desktop-layer). `mask`/Region becomes `SetWindowRgn` plus a click-through hit-test. `namespace` maps to optional Acrylic/Mica blur through DWM (stands in for Hyprland blur rules). | **Good.** Transparent D3D11 windows need DirectComposition (spike 1); the fallback is the OpenGL RHI. |
| FloatingWindow / PopupWindow | Normal or owned popup windows, anchored to an item rect | Good |
| Quickshell.screens / ShellScreen | QScreen. `name` is aliased to `DP-1`-style names (stable index-based alias, configurable), with `\\.\DISPLAYn` kept as `model` or `serial` | Good |
| Hyprland (workspaces, toplevels, monitors, focusedWorkspace, dispatch, rawEvent) | Virtual desktops (IVirtualDesktopManager plus the undocumented internal API, version-guarded) and EnumWindows/WinEvent for toplevels. Dispatch parser for `workspace N`, `movetoworkspace`, `focuswindow`, `killactive`, `exec`, `togglefloating`, and the new Lua `hl.dsp.*` form. Optional backends: **komorebi** or **GlazeWM** IPC when running, which gives real tiling workspaces. `rawEvent` is synthesised (`workspace>>`, `activewindow>>`, `openwindow>>`). | Partial. Special workspaces have no equivalent. |
| I3 / Sway | GlazeWM IPC is i3-like; otherwise empty | Stub |
| Pipewire (default sink/source, volume, mute, nodes, links) | WASAPI / IAudioEndpointVolume / IMMNotificationClient; per-app nodes from audio sessions | Good |
| Mpris | Reads the SMTC through Media.exe's `media-session\state.json` and `command.json` (register as consumer, generalise the one-pid slot), or WinRT GSMTC directly in-process | Good |
| UPower / PowerProfiles | IOCTL_BATTERY / GetSystemPowerStatus; power profiles map to Windows power modes (overlay schemes) | Good / partial |
| Networking / nmcli | WLAN API (scan, connect to known profiles), INetworkListManager | Good for status and switching; partial for creating connections |
| Bluetooth | WinRT Bluetooth (adapter state, paired devices, connect) | Partial |
| SystemTray (items, icon, menu, activate) | Desktop Studio's Explorer tray hook: QmlHost creates its own `DesktopStudio.TrayFeed.1` window (the hook already fans out to 8). Clicks go through `trayDeliverClick`. | **Good.** This is an advantage over generic Windows ports. |
| Notifications (server) | Read-only mirror: UserNotificationListener when package identity allows, else the `wpndatabase.db` reader as in `panels/NotificationHistory.cs`. Dismiss and actions only where WinRT allows. Our own `notify-send` shim shows toasts. | Partial. We cannot be *the* notification server. |
| Pam / Greetd / lock screen | Cosmetic overlay, then `LockWorkStation()`. Never a security boundary. | Stub (documented) |
| Polkit | UAC elevation prompt for `pkexec`-style commands | Stub |
| ScreencopyView / Toplevel preview | Windows.Graphics.Capture into a D3D texture shown as a QSGTexture; DWM thumbnails as a cheap fallback | Later phase |
| GlobalShortcut | RegisterHotKey, with low-level hook for Win-key chords; names map from Hyprland `bind` defaults where we can | Good |
| IdleMonitor / IdleInhibitor | GetLastInputInfo / SetThreadExecutionState | Good |
| Process / execDetached | CreateProcess with job objects (stop = close, then TerminateJobObject). See the next section for `bash -c`. | Good, with shims |
| FileView / Socket / IpcHandler / `qs ipc` | Qt; Unix sockets become named pipes; a `qs.exe` shim provides `qs ipc call` and `qs -c` | Good |
| Theme | `Quickshell.env` plus files. A Desktop Studio palette exporter writes `scheme.json` and `colors.json` in the caelestia and matugen formats, so imported shells can follow the Studio palette. | Good |

### Linux commands (`Process`, `bash -c`, `execDetached`)

This is the biggest practical gap, especially for end_4. Layers, in order:

1. **Multicall shim exe `ds-shim.exe`**, hard-linked under the shell's `home\bin` as `hyprctl`, `nmcli`, `brightnessctl`, `ddcutil`, `notify-send`, `wl-copy`/`wl-paste`, `cliphist`, `pactl`/`wpctl`, `playerctl`, `loginctl`/`systemctl` (poweroff, reboot, suspend), `xdg-open`, `app2unit`, `caelestia` (subset), `matugen` (subset), `qs`. It speaks the expected text and JSON formats, for example `hyprctl -j workspaces` synthesised from virtual desktops.
2. **Shell strings:** when the argv is `bash`/`sh`/`fish` `-c …`, run them under **Git for Windows bash** if installed (detected), with the shim dir first on PATH. We do not bundle a bash. If no bash is present, a tiny built-in interpreter handles the common one-liners (`cmd1 && cmd2`, simple pipes into our shims, `cat file`, `echo`). Anything else is reported in diagnostics.
3. **Compat overlays**, for what can't be shimmed: per-config patch files keyed by repo and commit fingerprint, applied at import time on a copy. User files are never edited in place. Examples: caelestia's `Caelestia.*` C++ plugin is replaced by our Windows implementation of the same QML types (GPL-3, compatible), and the visualiser takes the Media.exe spectrum shared memory instead of cava/PipeWire.

## 7. Studio integration and import

- A new **Layout → QML shells** page (an `Editor` partial file plus a page entry):
  - list of shells with enabled/disabled toggles
  - **Import zip…**, **Import folder…** and **New from template** (hello bar)
  - **Open folder** and **Open in editor**
  - per-shell status (running, error, reloaded at …)
  - a diagnostics list (§8)
  - the last 200 log lines
  - **Use Desktop Studio palette** toggle
  - edge takeover: turn off DS top bar or dock while a QML bar reserves that edge
- **Importer:**
  - Zip-slip-safe extraction.
  - Finds the shell root: the folder with `shell.qml`, including `dots/.config/quickshell/ii` inside a whole dotfiles repo zip.
  - Copies to `<id>\config`, runs `--check`, and shows the report before enabling.
  - A security acknowledgement in the same style as native addons: "a QML shell runs commands as you".
- **Hot reload for vibecoding:**
  - The file watcher is debounced, ignores zero-byte or unchanged writes (as upstream does), and builds a new generation.
  - **If the new generation fails, the old one keeps running** and Studio shows the error with file:line.
- **Updater and installer:**
  - Add QmlHost to the `Setup.cs` stop list and verify.ps1's exe list.
  - `build.ps1` gets one call to `qmlhost\build.ps1`, coordinated.
  - Qt fetched with `-FetchTools`.

## 8. Diagnostics and editor support

- `QmlHost --check`:
  - Scans imports and type usage against a capability table (supported, partial, stub, missing) generated from our module registrations.
  - Scans Process commands for unknown executables.
  - Produces JSON for Studio and text for the CLI.
  - At runtime, QML warnings and our "stub called" warnings, such as `Hyprland.dispatch("special:magic") is not supported on Windows`, go to `logs\qml.log` and Studio.
- **qmlls:** our module plugins are built with `qt_add_qml_module`, so `.qmltypes` and `qmldir` exist under `bin\qt\qml`. The importer writes a `.qmlls.ini` (importPaths = our qml dir plus the shell root for `qs.*`) into each shell folder. Docs cover VS Code (Qt Qml extension) and Zed, which the user has. Linux-only modules ship as stub modules with the correct type names, so configs still parse and qmlls still completes them.

## 9. Honest feasibility

| | Loads without import errors | Visible UI renders faithfully | Works with real Windows data |
|---|---|---|---|
| Hand-written / vibecoded shells | ~100% | ~100% | Bounded by §6 |
| caelestia bar (after Windows `Caelestia` module) | High | ~85–90% | ~75% (workspaces via VD or komorebi, tray, audio, battery, network, media, clock). Not working: special workspaces, lm_sensors detail. |
| caelestia whole UI | High | ~75% | ~60–65%. Lock screen cosmetic only. Notifications read-only. Screen recorder and area picker are later phases. |
| end_4 `ii` | High after stubs (Kirigami.Icon, KSyntaxHighlighting, Qt 6.10) | ~85–90% (blur and slide animations from Hyprland rules are the visible gap; partly made up by DWM Acrylic) | ~60–70%. Biggest dependencies: Git Bash present plus shims. Overview and window previews need Graphics.Capture. |
| end_4 `waffle` (Windows 11 look) | High | ~90% | ~70% |

Hard limits: no Wayland compositor semantics (true layer ordering over full-screen exclusive apps, compositor blur rules, per-window animations by the WM), no PAM, not the notification server, and Linux-only CLIs beyond our shim list.

## 10. Phases

**Phase 2: working host (this session).**
1. **Spike (go/no-go):** Qt 6.10 MSVC via aqtinstall. Check that a transparent, topmost, click-through, AppBar-reserving QQuickWindow renders correctly with D3D11 and with OpenGL, and that offscreen `--render` produces a PNG. Measure the deploy size.
2. Port the Quickshell core, io and widgets to MSVC: build, `qs.` imports, reload and generations, Process with job objects, FileView, IpcHandler over named pipes.
3. Windows backends: PanelWindow, screens, Hyprland on virtual desktops, Pipewire on WASAPI, Mpris on SMTC, UPower, SystemTray via the tray feed, plus stub modules for the rest.
4. `--render`/`--check`/`--self-test`/`--acceptance`. Sample shells: `hello-bar` and a **simplified caelestia-style bar**. Screenshots.
5. Importer, Studio **QML shells** page, hot reload UI, qmlls setup, runtime supervision hook, build and installer integration (coordinated with the other session before any full build or install).

**Phase 3: compatibility iteration.** Run the real caelestia and end_4 fixtures under `--render --fake-data`, then work down the error list: the `Caelestia.*` Windows module, `ds-shim` command coverage, the HLSL shader fix-up, Graphics.Capture for ScreencopyView, notifications, and the komorebi/GlazeWM backend.

## Spike result (2026-11-28): GO

See `qmlhost/spike/README.md`.
- **Qt is pinned to 6.10.3** (msvc2022_64, installed with aqtinstall into `%TEMP%\qt-desktopstudio`).
- **Offscreen `--render`** keeps alpha on both D3D11 and OpenGL.
- **Windows:** transparent, topmost, non-activating windows composite correctly on D3D11, so D3D11 stays the default and OpenGL is only a fallback switch.
- **AppBar** reservation and removal work.
- **Click-through** works through `SetWindowRgn` or `Qt::WindowTransparentForInput`. Fully transparent pixels still catch clicks, so `mask` needs a window region.
- **Deploy size** after trimming (no opengl32sw, dxcompiler or unused styles): 66 MiB on disk, 25 MiB zipped.

## 11. Risks

- **Transparent D3D11 windows on Windows:** spike 1; the fallback is OpenGL.
- **Quickshell core uses Qt private APIs**, which ties us to an exact Qt version. Pin Qt and Quickshell together.
- **Undocumented virtual-desktop COM** changes between Windows builds; version guards, with a fallback to the public `IVirtualDesktopManager` and window moves.
- **Upstream churn:** both configs track Quickshell git. We pin the commit we ported and record it in the compat table.
- **Security:** QML shells run arbitrary commands. Import is gated behind an explicit acknowledgement, and shells run unelevated.

## 12. Implemented / Limitations

Measured on 2026-11-29 (Windows 11 build 26300, Qt 6.10.3, Quickshell base `9b0f339`) with the integrated build in `qmlhost\out`.

### What is built

- **Host:** `QmlHost.exe` launcher plus `qt\QmlHostCore.exe` with `--run` (hot reload, generations, status.json, stop event, `--parent` watch), `--render`, `--check`, `--self-test`, `--acceptance`, `--apply-compat` and `--shim-exec`. The runtime supervises enabled shells (`runtime\qml_host.hpp`); Studio has the **Layout → QML shells** page. Deploy: about 97 MiB on disk, about 36 MiB zipped.
- **Windows backends** for the Quickshell modules (table in [qmlhost/README.md](../qmlhost/README.md#modules-and-their-windows-mapping)): PanelWindow with AppBars, virtual desktops as Hyprland workspaces, real toplevels, Core Audio, SMTC media, battery and power modes, WLAN/NLM, WinRT Bluetooth, the Desktop Studio tray feed, a notification mirror, RegisterHotKey shortcuts, idle monitor and inhibitor.
- **DesktopEntries:** Windows apps from the AppsFolder (Start menu shortcuts and packaged apps) with their shell icons. Toplevel classes (lower-case exe names), entry ids and `Quickshell.iconPath()` share one name space, so launchers, task buttons and workspace icons find the app.
- **Linux command layer:** about 50 commands answered in-process (hyprctl, nmcli, wpctl/pactl, playerctl, brightnessctl, ddcutil, notify-send, wl-copy/paste, cliphist, qs, matugen, caelestia, jq, coreutils…), Git Bash for `bash -c` with a built-in fallback interpreter, and a dry-run guard for every action that changes the machine.
- **Palette export:** with `usePalette`, the profile theme becomes caelestia's `scheme.json` and matugen's `colors.json`, refreshed when layout.json changes (read only). `~/.face` is the Windows account picture.
- **Compat:** the Windows build of caelestia's C++ plugin, m3shapes, Kirigami.Icon and syntax-highlighting stubs, per-config overlays (applied to copies) and HLSL shader baking at load time.
- **Editor support:** qmldir and .qmltypes (plus the QML-implemented types) under `qt\qml`, generated `qs.*` qmldir files under `home\.cache\qmlls`, and `.qmlls.ini` written by Studio. `qmllint` resolves every module of `samples\hello-bar` with no warnings.

### Measured compatibility

| Config | `--check` (supported / partial / stub / missing) | Renders (`--acceptance`) | Real data |
|---|---|---|---|
| samples: hello-bar, caelestia-lite, services-demo, workspaces-demo | 8/0/0/0, 10/7/0/0, 13/7/0/0, 4/6/0/0 | all pass | yes: battery, audio, media with art, Wi-Fi list, Bluetooth, virtual desktops, windows, tray |
| caelestia @872554e (282 QML files) | 78 / 31 / 0 / 2 (missing: asdbctl and xmllint; `i` is a shell alias) | bar, dashboard, launcher, sidebar | workspaces with address API, window icons, tray, network, audio, media, launcher apps with icons, avatar, palette scheme, bundled icon fonts |
| end_4 ii @21733c3 (589 QML files) | 118 / 19 / 7 / 13 (missing commands: grim, ydotool, hyprpicker, cava, easyeffects, flatpak, magick, trans, secret-tool, hyprlock, hyprsunset, identify, fprintd-list) | bar | workspaces with app icons, media, resources, clock, tray |
| end_4 waffle (Windows 11 look) | same tree as ii | taskbar | Start, search, task view, task buttons with app icons, tray, clock |

`--self-test` passes all 219 checks (three consecutive runs, integration round 2), and `--acceptance` passes all eight cases: four samples, caelestia bar and dashboard, end_4 ii and waffle. Final screenshots are in `qmlhost\out\renders\final\`; renders from the feature rounds are in `qmlhost\out\renders\<topic>\` (services, desktop, caelestia, end4, lock, cli).

### Known limitations

- **Lock screen:** shell.json `lockMode` `"shell"` (default) makes the shell's lock surfaces the lock (topmost, capture-excluded, Win/Alt+Tab-style keys swallowed, unlock through PamContext = LogonUser or Windows Hello); it is not a security boundary (Ctrl+Alt+Del, ending QmlHostCore.exe). `"windows"` adds `LockWorkStation()`. `loginctl lock-session` (caelestia's `>lock`, end_4's session menu) follows the same rule: in `"shell"` mode it shows the shell lock (caelestia's SessionManager handler, else `qs ipc call lock lock` / `lock activate`) and never calls LockWorkStation. No GlobalShortcut fires while the shell lock is engaged (both keyboard hooks are self-tested together in either order). The real password path, the hooks and the foreground guard were never exercised live.
- **Notifications are read-only:** a mirror of Windows notifications. Dismiss only changes the QML model, actions are not invoked, and `notify-send` shows toasts only once an AUMID is registered.
- **Workspaces:** virtual desktops have no special (scratchpad) workspaces, floating or pinning; there is no Hyprland socket. `HyprlandFocusGrab` clears on outside clicks and foreground changes (low-level mouse hook). The komorebi/GlazeWM backend is pending (the interface exists). The virtual-desktop COM interfaces are undocumented and guarded per Windows build.
- **Tray menus:** Win32 (#32768) menus are read invisibly and shown as real entries; activation selects the item inside the app's live menu (`qmlhost/src/modules/desktop/traymenu.*`). Custom-drawn menus (WinForms, WPF, Qt, Electron, Steam) keep the fallback: the tooltip lines, "Open <title>" and "App menu" (the app's own menu). Lazily filled submenus read as empty and are shown disabled. There is no scroll, and the tray needs the Desktop Studio runtime's tray hook.
- **ScreencopyView** uses Windows.Graphics.Capture (monitor and window, CPU and D3D11 paths, BitBlt/PrintWindow fallback). No screen recording.
- **Screenshot binds:** caelestia's area screenshot (Win+Shift+Alt+S) is bound; its picker saves through a `swappy` stand-in (Screenshots folder + clipboard + default image app). Win+Shift+S (Snipping Tool), PrtScn (Snipping Tool on Windows 11), Win+Alt+R (Game Bar) and Win+Shift+C (PowerToys) stay Windows'. The picker save path (`/tmp/...` resolves to `\tmp` on the current drive) was not exercised live.
- **Compositor effects:** blur and slide animations that Hyprland rules provide are not reproduced, layer ordering above exclusive full-screen apps is not guaranteed, and masks are input-only.
- **Linux commands:** complex `bash -c` strings need Git for Windows' bash (detected, never bundled). Tools without a Windows meaning (grim, ydotool, hyprpicker, cava, …) are missing. The `caelestia` CLI ports scheme (bundled + dynamic from the wallpaper), wallpaper, shell and screenshot; `record`, `toggle`, `resizer`, `clipboard`, `emoji` are unsupported, video wallpapers are refused, and `qs ipc show` is missing.
- **Services:** the Pipewire peak monitor is inert and channel positions come from the channel count; Bluetooth cannot connect, pair or discover; Mpris has no player volume, raise or quit; temperatures are unknown; caelestia's calculator handles arithmetic only. Wi-Fi connect and forget, radio toggles, default-device switching and power-mode writes exist but were never exercised in tests, because they change the machine.
- **Media feed in exclusive mode:** caelestia's visualiser/beat feed registers QmlHost as a Media.exe consumer (`media-session\consumer-<pid>.json`, read by the runtime; only `bin\qt\QmlHostCore.exe` counts), so Media.exe runs while Desktop Studio's own widgets are off. A crashed host's file stays until the runtime next re-reads the folder (it then drops dead pids).
- **Exclusive mode and preloaded panels:** Switching into QML exclusive mode sends `DesktopStudio.ClosePanel.1` to resident `Panels.exe` windows (`start`, `control`, `tray`) so they exit cleanly instead of hiding, and nothing new is preloaded while exclusive.
- **DesktopEntries** have no desktop actions, and categories are guessed from names.
- **Fonts:** Material Symbols Rounded, Rubik and CaskaydiaCove NF ship in `bin\fonts` and load for every shell, so imported caelestia/end-4 icon ligatures work on a fresh device. Google Sans Flex is bundled by caelestia itself. Extra fonts can still be put in the shell's `home\.local\share\fonts` or imported with a dotfiles archive.
- **Qt 6.10 workarounds:** caelestia and end-4 overlays (`--apply-compat`) and the `DoubleSpinBox` / `RectangularShadow` polyfills bridge Qt 6.11 QML syntax on Qt 6.10.3, and vendored `rounded-polygon-qmljs` populates empty `shapes` submodule directories automatically.
- **Renders:** windows never show under `--render` (including Qt `ApplicationWindow` standalone apps such as `settings.qml` and `welcome.qml`), and the host polishes items while the scene settles.
- **Hot reload:** re-saving a file with its old content after a failed reload does not reload (upstream behaviour).
- **Signing:** `Set-BuildSignature` signs only Desktop Studio's own PE binaries (`Runtime.exe`, `StudioBackdrop.dll`, `DesktopStudioTray.dll`, `LidFold.exe`, `Media.exe`, `ShellSettings.exe`, `Studio.exe`, `Panels.exe`, `Addons.exe`, `SafeStart.exe`, `QmlHost.exe`, `qt\QmlHostCore.exe`, `qt\ds-shim.exe`), leaving unmodified Qt and Microsoft CRT DLLs untouched.
