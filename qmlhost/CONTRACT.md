# QmlHost contract (shared by qmlhost\, Studio and the runtime)

## Layout on disk
- Shells root: `%LOCALAPPDATA%\DesktopStudio\qml-shells\` (next to layout.json). Tests use an alternate root passed with `--shells-root <dir>`.
- One folder per shell, `<root>\<id>\`. The `<id>` is lowercase `[a-z0-9-]`, unique, and taken from the name.
  - `shell.json`: the manifest (below).
  - `config\`: the user's QML. The root contains `shell.qml`. This folder is the hot-reload root.
  - `home\`: a fake HOME holding `.config\`, `.local\state\`, `.local\share\` and `.cache\`. HOME and the XDG_* variables point here.
  - `logs\qml.log`: engine warnings and errors, stub warnings, and Process stderr. Rolled at 1 MiB.
  - `status.json`: written by the host (below).
  - `diagnostics.json`: written by `--check`.
  - `config\.qmlls.ini` (written by Studio): importPaths = `<QmlHost dir>\qt\qml`; `home\.cache\qmlls` (generated `qs.*` qmldir files, refreshed by `--check` and `--run`); `config`.
  - `home\.config\qmlhost\shortcuts.json` (the user's GlobalShortcut binds, never written by the host) overrides the per-config defaults; the host writes `shortcuts.defaults.json` (effective defaults) and `shortcuts.available.json` (every declared shortcut) next to it.
  - With `usePalette`, the host writes `home\.local\state\caelestia\scheme.json` and `home\.local\state\quickshell\user\generated\colors.json` from the profile theme (layout.json is read only). `home\.face` is written when missing (Windows account picture, else a placeholder; `home\.face.qmlhost` marks a host-written one).

## Manifest `shell.json`
```json
{ "version": 1, "id": "caelestia", "name": "Caelestia", "entry": "shell.qml",
  "source": { "kind": "zip|folder|template", "path": "C:\\...\\shell-main.zip", "subdir": "dots/.config/quickshell/ii" },
  "enabled": false, "acknowledged": false, "usePalette": false,
  "reserveEdges": true, "hideWindowsTaskbar": true, "lockMode": "shell", "importedAt": "2026-11-28T12:00:00Z" }
```
`winKeyOpensShell` (optional, default true): the Win key tapped alone, and Ctrl+Esc, fire the shell's "Win" bind (caelestia's launcher, end_4's search) instead of opening Start; false leaves the Win key to Windows.
`gameMode` (optional, default true; re-read every 3 s): while the foreground window is a full-screen app (borderless and covering its monitor without a title bar, F11 browsers included, or an exclusive D3D full-screen app), the shell's topmost PanelWindows on that monitor drop to the bottom of the z-order (AppBar reservations kept, so the work area does not change), GlobalShortcuts and tiler binds pause (the keyboard hook passes every key, RegisterHotKey chords are unregistered, the Start guard is off; Win+L and Ctrl+Alt+Shift+Q keep working) and that monitor's windows count as unseen for the idle governor. `QMLHOST_NO_GAME_MODE=1` turns it off.
`acknowledged` records the user's acceptance of "a QML shell runs commands as you". The host refuses to `--run` a shell unless it is true (`--force` exists for tests only).

**`lockMode`** (`"shell"` default, or `"windows"`; read by the host at every `WlSessionLock.locked = true`, so a change applies at the next lock without a restart; unknown values mean `"shell"`):
- `"shell"`: the shell's lock surfaces are the lock. One full-screen surface per screen (screens connected while locked get one too), topmost over the taskbar and excluded from screen capture (`WDA_EXCLUDEFROMCAPTURE`). While locked a low-level keyboard hook swallows the Win keys, Alt+Tab, Alt+Esc, Alt+F4, Alt+Space, Ctrl+Esc and Ctrl+Shift+Esc, and the foreground is taken back every 250 ms (except from Task Manager and the Windows Hello / credential / UAC prompts). `LockWorkStation` is not called; the lock ends when the config sets `locked = false`, normally after `PamContext` succeeds (Windows password via LogonUser, or Windows Hello). **Not a security boundary:** Ctrl+Alt+Del still opens Task Manager or signs out, and ending `QmlHostCore.exe` ends the lock.
- `"windows"`: the surfaces are shown, then `LockWorkStation()`; `locked` returns to false once Windows reports the session unlocked.
Under `--render`, `--self-test`, `QMLHOST_NO_POWER=1` or `QMLHOST_NO_LOCK_GUARD=1` nothing is hooked, no foreground is taken and Windows is never locked.

**`lockTakeover`** (optional, default true; only with `lockMode` `"shell"`; re-read every 3 s): while the shell runs, Windows' own lock is off and the shell's lock is the only lock. QmlHost changes these per-user settings (no admin) and records the original of each in `%LOCALAPPDATA%\DesktopStudio\qmlhost\native-lock-state.txt` *before* changing it:
- `HKCU\Software\Microsoft\Windows\CurrentVersion\Policies\System\DisableLockWorkstation` = 1. Windows ignores Win+L; the keyboard hook catches it and shows the shell's lock. This also hides Lock in Ctrl+Alt+Del and in Start (those cannot be redirected), and Settings may say "some settings are managed by your organisation".
- `HKCU\Control Panel\Desktop\ScreenSaverIsSecure` = "0" (only if it was "1"; applied with SPI_SETSCREENSAVESECURE).
- `HKCU\Software\Microsoft\Windows NT\CurrentVersion\Winlogon\EnableGoodbye` = 0 (Dynamic Lock; only if it was on).
- `HKCU\Control Panel\Desktop\DelayLockInterval` = 0xFFFFFFFF ("never"; Modern Standby machines only).
- Power setting CONSOLELOCK (SUB_NONE) of the active scheme, AC and DC = 0, then the scheme is re-applied (`powercfg /SETACVALUEINDEX|/SETDCVALUEINDEX SCHEME_CURRENT SUB_NONE CONSOLELOCK 0`, `/SETACTIVE SCHEME_CURRENT`).

The shell's lock is requested like `loginctl lock-session` on Win+L, before sleep (PBT_APMSUSPEND, up to 2 s), on display off on Modern Standby machines, and on console or remote connect and disconnect. The shell's own idle config (IdleMonitor) also applies. Win+L over an elevated window does nothing, because the hook does not see it.

Restore: each setting goes back to its original only while it still has the value QmlHost set (a change you made meanwhile is kept). This happens on a clean stop or when `lockTakeover` is turned off. After a crash it is done by the launcher (when the core exits), by a detached `QmlHost.exe --lock-guardian <core pid>` (when the launcher was killed too), or by the next QmlHost start (stale owner). `QmlHost.exe --restore-native-lock` does the same by hand.

Windows' real sign-in is never bypassed: no credentials are stored and no auto-logon is set. Machine policies (inactivity limit, enforced screen saver or wake password) still lock Windows, and the log lists them. Not under `--render`, `--self-test`, `QMLHOST_NO_POWER=1` or `QMLHOST_NO_LOCK_TAKEOVER=1`. Tests use `QMLHOST_NATIVE_LOCK_FAKE=<file>` (a file instead of the registry) and `QMLHOST_NATIVE_LOCK_STATE=<file>`.

**Failsafe:** in run mode, Ctrl+Alt+Shift+Q releases every lock, hook and focus grab and makes every full-screen QmlHost window click-through. If the GUI thread hangs, those windows are hidden instead.

**Exclusive mode** (runtime `qml_exclusive.hpp`): while any shell is enabled and acknowledged (and not parked after crashing or quitting), the runtime applies an empty layout instead of layout.json: no top bar, dock, desktop widgets, Dynamic Island (indicators, island notifications), video wallpaper, edge reservations, Studio Start menu or Win+A control center. The tray hook and feed keep running, and Windows' own volume/brightness pop-ups stay suppressed (unless `dynamicIsland.replaceNativeOsd` is false or a screen reader runs). Turning the last shell off reloads layout.json as it was; the file is never written. `hideWindowsTaskbar` (default true; read by the runtime only) hides Windows' taskbar on every display while the shell runs, except while a screen reader runs; the hidden taskbar's own strip is handed back to the work area, and the shell's AppBars reserve their own space.

## `status.json`
```json
{ "version": 1, "pid": 1234, "state": "starting|running|error|stopped",
  "generation": 3, "lastReload": "2026-11-28T12:01:02Z",
  "errors": [ { "file": "modules/bar/Bar.qml", "line": 12, "column": 5, "message": "..." } ],
  "warnings": 4 }
```
`state` is "error" only when no generation is running. When a reload fails while an older generation keeps running, `state` stays "running" and `errors` holds the failed reload's errors.

## Command line (`bin\QmlHost.exe`, a small launcher that forwards to `bin\qt\QmlHostCore.exe`)
| Mode | Meaning | Exit codes |
|---|---|---|
| `--run <shellDir> [--parent <pid>] [--stop-event <name>] [--force]` | Run the shell with hot reload (launcher handles internal core exit 75 for live GPU adapter handoffs) | 0 stopped; 2 bad args; 3 not acknowledged |
| `--app <qmlFile> [--shell <shellDir>] [--parent <pid>]` | Open a standalone QML window (e.g. `settings.qml` or `welcome.qml`) with single-instance focus, parent IPC inheritance, and live GPU handoff | 0 closed; 2 bad args; 4 load error |
| `--apply-compat <shellDir> [--json <out.json>]` | Apply per-config compatibility overlays and populate vendored submodules (idempotent) | 0 ok |
| `--check <configDir> [--json <out.json>]` | Static diagnostics; text to stdout | 0 clean; 1 problems found (still usable); 2 bad args |
| `--render <configDir> <out.png> [--size WxH] [--fake-data] [--time <ms>] [--screen-name DP-1]` | Offscreen render of every PanelWindow/FloatingWindow composited onto a transparent canvas of one fake screen | 0 ok; 4 load error (errors on stderr) |
| `--self-test [--report <txt>]` | Unit checks | 0 pass |
| `--acceptance <dir>` | Render the bundled samples and fixtures, then write `qmlhost-acceptance.json` plus PNGs | 0 pass |
| `--version` | Prints the version, the Qt version and the Quickshell base commit | 0 |

## `diagnostics.json`
```json
{ "version": 1, "configDir": "...", "qmlFiles": 282,
  "imports": [ { "module": "Quickshell.Hyprland", "support": "partial", "count": 14, "note": "workspaces map to virtual desktops" } ],
  "types":   [ { "name": "ScreencopyView", "support": "missing", "count": 8, "files": ["..."] } ],
  "commands":[ { "command": "nmcli", "support": "shim|bash|missing", "count": 12, "files": ["..."] } ],
  "summary": { "supported": 0, "partial": 0, "stub": 0, "missing": 0 } }
```
`support` is one of `supported | partial | stub | missing`.
