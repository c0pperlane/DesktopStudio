# QmlHost: Quickshell-compatible QML shells on Windows

QmlHost runs shells written in QML, the way [Quickshell](https://quickshell.org) does on Linux, next to (or instead of) Desktop Studio's own bar and dock. It embeds Qt 6.10, a Windows port of Quickshell's core (`third_party/quickshell`, LGPL-3) and Windows backends for the Quickshell modules. Hand-written shells work fully; real Linux dotfiles such as caelestia and end_4's illogical-impulse run with the limitations listed in [docs/quickshell-plan.md](../docs/quickshell-plan.md#12-implemented--limitations).

- [Writing a shell](#writing-a-shell)
- [Modules and their Windows mapping](#modules-and-their-windows-mapping)
- [Keybinds](#keybinds)
- [Linux commands, Git Bash and shims](#linux-commands-git-bash-and-shims)
- [Fonts, palette, IPC](#fonts-palette-ipc)
- [GPU and power](#gpu-and-power)
- [Debugging](#debugging)
- [Editor setup](#editor-setup)
- [Developer notes](#developer-notes)

## Writing a shell

A shell is a folder with a `shell.qml`. Studio keeps each shell under `%LOCALAPPDATA%\DesktopStudio\qml-shells\<id>\`:

| Path | What it is |
|---|---|
| `shell.json` | Manifest: name, source, `enabled`, `acknowledged`, `usePalette` (see `CONTRACT.md`) |
| `config\` | Your QML. This is the hot-reload root. |
| `home\` | The shell's own HOME. `.config`, `.local\state`, `.local\share` and `.cache` live here, and `XDG_*` point here. |
| `logs\qml.log` | QML warnings and errors, stub notices, Process stderr |
| `status.json`, `diagnostics.json` | Written by the host and by `--check`; Studio shows them |

**Hello world.** In Studio, open **QML Dotfiles → New custom QML…**, then **Open in editor**. Or write it yourself:

```qml
// config\shell.qml
pragma ComponentBehavior: Bound
import QtQuick
import Quickshell

ShellRoot {
    Variants {
        model: Quickshell.screens
        PanelWindow {
            id: bar
            required property ShellScreen modelData
            screen: modelData
            anchors { top: true; left: true; right: true }
            implicitHeight: 36
            color: "#cc161616"

            Text {
                anchors.centerIn: parent
                color: "white"
                text: Qt.formatDateTime(clock.date, "ddd d MMM  hh:mm")
                SystemClock { id: clock; precision: SystemClock.Minutes }
            }
        }
    }
}
```

`PanelWindow` with `anchors` and an `exclusiveZone` reserves the edge (a Windows AppBar), so maximised windows stay clear of the bar. Folders become modules exactly as in Quickshell: `config\components\Pill.qml` is `import qs.components`, and a file starting with `pragma Singleton` is a singleton. `samples\` holds `hello-bar`, `caelestia-lite` (a small caelestia-style bar), `services-demo` (battery, audio, media, Wi-Fi, Bluetooth, idle) and `workspaces-demo` (virtual desktops, windows, tray, notifications).

**Hot reload.** Save a file and the shell reloads within a moment. If the new version has an error, the old one keeps running and Studio shows the error with file:line. State carries across reloads the Quickshell way (Scope and Variants children, singletons, `reloadableId`).

**Trust.** A shell runs programs as you. Studio asks once before the first run (`acknowledged` in `shell.json`); the host refuses to run an unacknowledged shell.

## Modules and their Windows mapping

`QmlHost --check <shell>` lists exactly what a config uses and how well each part is supported. Support levels: **supported** (works as on Linux), **partial** (works with the noted gaps), **stub** (loads, does nothing), **missing** (no type, the config does not load).

| Module | Windows backend | Support |
|---|---|---|
| `Quickshell` (ShellRoot, Scope, Variants, LazyLoader, PanelWindow, FloatingWindow, PopupWindow, SystemClock, ScriptModel, DesktopEntries, …) | Frameless topmost tool windows; `exclusiveZone` is an AppBar; `mask` is input-only; screens are named DP-1, DP-2, … | supported |
| `DesktopEntries` | Start menu shortcuts and packaged apps (AppsFolder) with their icons; `execute()` opens the app with ShellExecute | partial (no desktop actions) |
| `Quickshell.Io` (Process, FileView, JsonAdapter, IpcHandler, Socket) | Job objects; IPC and sockets over named pipes; Linux pseudo-files (`/proc/meminfo`, `/etc/os-release`, …) are synthesised | supported |
| `Quickshell.Widgets` | Qt Quick | supported |
| `Quickshell.Hyprland` | Workspaces are virtual desktops, toplevels are real windows, `rawEvent` is synthesised, `dispatch` handles workspace, movetoworkspace, focuswindow, killactive, exec, fullscreen | partial (no special workspaces, no Hyprland socket) |
| `Quickshell.Wayland` | WlrLayershell → z-order and focus; ToplevelManager → real windows; IdleMonitor/IdleInhibitor → GetLastInputInfo/SetThreadExecutionState; ScreencopyView → Windows.Graphics.Capture (monitors and windows, GDI fallback); WlSessionLock → the shell's own lock screen (see [Lock screen](#lock-screen)) | partial (the lock is not a security boundary; ShortcutInhibitor inert) |
| `Quickshell.Services.Pipewire` | Core Audio: devices, per-app sessions, volume, mute, default device | partial (peak monitor inert) |
| `Quickshell.Services.Mpris` | Windows media sessions (SMTC) | supported |
| `Quickshell.Services.UPower` | Battery IOCTLs; power profiles → Windows power modes | supported |
| `Quickshell.Networking` | WLAN API, NLM, Ethernet link | partial |
| `Quickshell.Bluetooth` | WinRT: radio, paired devices, battery | partial (no pairing or discovery) |
| `Quickshell.Services.SystemTray` | Desktop Studio's tray hook feed (needs the runtime); `menu` holds the app's real menu entries (text, check/radio, disabled, separators, submenus). They are read invisibly when the shell opens the menu: Win32 menus through the HMENU, custom-drawn menus (Electron/Chromium, WinForms, WPF, Qt) through UI Automation, with every window the app opens kept off-screen and closed again. An entry runs inside the app's (invisible) menu. Apps whose menu cannot be read (Steam) get the tooltip lines plus *Open*. The app's own menu is never shown visibly: right click, `secondaryActivate()` and `display()` only refresh the read, unless `QMLHOST_TRAY_NATIVE_FALLBACK=1` (then they, and an *App menu* entry, show it). Desktop Studio's own icon is the item `desktopstudio` (Open Studio, Exit Desktop Studio) | partial |
| `Quickshell.Services.Notifications` | Read-only mirror of Windows notifications | partial |
| `GlobalShortcut` | RegisterHotKey, or a keyboard hook for Win+chords Explorer owns and for the Win key alone; caelestia and end_4 get their Hyprland binds as defaults, `home\.config\qmlhost\shortcuts.json` overrides (see [Keybinds](#keybinds)) | partial |
| `HyprlandFocusGrab` | Cleared by a press outside the listed windows or the foreground moving elsewhere | partial |
| `Quickshell.Services.Pam` | Windows password (LogonUser) and Windows Hello (PIN, face, fingerprint); see [Lock screen](#lock-screen) | partial (no custom PAM modules) |
| `Greetd`, `Polkit`, `Quickshell.I3`, `Quickshell.DBusMenu` | — | stub |
| `Caelestia.*`, `M3Shapes` | Windows build of caelestia's plugin, vendored m3shapes | partial / supported |
| `org.kde.kirigami` (Icon), `org.kde.syntaxhighlighting` | Small compat modules | partial / stub |
| Qt: QtQuick, Controls (Basic, Fusion, Material, FluentWinUI3), Layouts, Shapes, Effects, Qt5Compat.GraphicalEffects, QtMultimedia, Qt.labs.* | Qt 6.10.3 | supported |

### Keybinds

Hyprland binds keys to `global, <appid>:<name>`; QmlHost does the same with Windows chords.

- **Defaults.** For a known config the binds from its dotfiles apply out of the box, with Super as Win: caelestia (`src\compat\caelestia\shortcuts.json`: Win alone opens the launcher, Win+N sidebar, Win+K show all, Ctrl+Win+Space/Equal/Minus/Backspace media, Ctrl+Alt+C clear notifications, Win+Shift+Alt+S area screenshot) and end_4 (`src\compat\end4\shortcuts.json`: Win alone toggles search, holding Win shows workspace numbers, Win+Tab overview, Win+A/B/O and Win+N sidebars, Win+V clipboard, Win+Period emoji, ...). The effective defaults are written to `home\.config\qmlhost\shortcuts.defaults.json` at start, with the binds that were left out and why.
- **Override.** `home\.config\qmlhost\shortcuts.json`: `{ "caelestia:sidebar": "Win+Alt+N", "caelestia:showall": "", "quickshell:barToggle": ["Win+J", "Ctrl+F12"] }`. `""` turns a default off. `"Win"` is the Win key on its own, `"Win:hold"` fires while Win is held, and `"ipc:<target> <function>"` keys call an IpcHandler.
- **The Win key alone** (and Ctrl+Esc) opens the shell instead of Start (`"winKeyOpensShell": false` in `shell.json` gives Start back). A tap with any other key, modifier or mouse button in between is not a tap (Win+drag stays a chord), so every Windows chord keeps working. If Start opens anyway, a foreground watcher closes it:
  - the hook could not see the key (an elevated window was in front), so it also opens the shell;
  - Windows removed the hook after a timeout, so the hook is reinstalled when input reaches Windows but not the hook.

  Right after a shortcut, the launcher takes the keyboard back if Start or Windows hands the foreground elsewhere. A click on Start or the search box is left alone.
- **Windows' own chords.** A Win+chord that Explorer already owns (Win+N, Win+K, Win+Tab, Win+V, ...) is taken with a keyboard hook while the shell binds it. Win+L always stays Windows' lock, and Ctrl+Alt+Delete cannot be bound. caelestia's area screenshot (Win+Shift+Alt+S) opens its own picker on real screen content; the picked area goes to the Screenshots folder and the clipboard and opens in your image app (`swappy` stand-in). Binds that collide with Windows stay Windows': Win+Shift+S is the Snipping Tool (caelestia's frozen picker is `caelestia screenshot -r -f`), PrtScn opens the Snipping Tool on Windows 11 (caelestia's full-screen `caelestia screenshot` runs from the launcher or a shortcuts.json bind), Win+Alt+R is Game Bar's recorder and Win+Shift+C is PowerToys' Color Picker (recording and the colour picker are not available anyway).
- **Game mode** (`"gameMode"` in `shell.json`, default on; Studio: **Game mode: hide bars and pause shortcuts while a fullscreen game is in front**): while a full-screen app is in front (a borderless game, an F11 browser, an exclusive full-screen game), the Win key, Win+chords and Ctrl+Esc behave as in plain Windows and no shell or tiler shortcut fires; the shell's bars on that monitor drop below the game without giving up their reserved space. Win+L and Ctrl+Alt+Shift+Q still work. Transitions are logged in `qml.log` (`qmlhost.gamemode`).
- **While the shell is locked** no shortcut fires (the GlobalShortcut hook steps aside for the lock's own keyboard filter, and RegisterHotKey presses are dropped); releases still go out so nothing stays held.
- **Focus.** A panel that asks for the keyboard (`WlrLayershell.keyboardFocus` Exclusive/OnDemand, or `focusable`) gets it when it opens from a shortcut or click, so typing goes straight into the launcher. When it closes, the keyboard goes back to the window you were in. While an elevated (administrator) window is in front, Windows does not pass keys to the hook.

### Lock screen

A config's `WlSessionLock` (caelestia's `qs ipc call lock lock`, end_4's lock) shows its lock surface on every screen. `shell.json` `"lockMode"` (Studio: **Use the shell's lock screen as the lock**) decides what happens next:

- **`"shell"` (default):** the shell's lock screen *is* the lock. The surfaces cover every screen and the taskbar, stay on top, and Win-key shortcuts, Alt+Tab, Alt+Esc, Alt+F4 and Ctrl+Shift+Esc are blocked while it is up. Windows itself is not locked. You unlock with your **Windows password**, or press **Enter on an empty field** for **Windows Hello** (PIN, face, fingerprint), which is the way in for PIN-only accounts. Configs whose PAM config is a fingerprint or face one (`fprint`, `howdy`, `visage`) open Windows Hello directly. After 5 wrong passwords further attempts wait 30 s, and each wrong password waits 1.5 s, like `pam_faillock`; each wrong password also counts against Windows' own account lockout policy.
- **`"windows"`:** the shell's lock screen appears, then Windows locks too; the shell unlocks when you unlock Windows.
- **Win+L, sleep and idle** (Studio: **Use the shell's lock screen for Win+L, sleep and idle**, `"lockTakeover"`, on by default with `"shell"`):
  - While the shell runs, Windows' own lock is turned off and the shell's lock is shown on Win+L, before sleep, on user switch or Remote Desktop, and at the shell's idle timeout.
  - Your Windows settings come back when the shell stops, also after a crash. CONTRACT.md lists exactly what is changed.
  - Lock in Ctrl+Alt+Del and in Start is unavailable meanwhile.
  - Policies set by an organisation still lock Windows.
- **Stuck?** Ctrl+Alt+Shift+Q releases every lock, hook and focus grab and makes QmlHost's full-screen windows click-through.

The shell lock is **not a security boundary**: Ctrl+Alt+Del cannot be blocked, so Task Manager can end `QmlHostCore.exe` (and with it the lock), and the session is not locked for Windows (Remote Desktop, fast user switching, BitLocker and "require sign-in" policies treat it as unlocked). Use `"windows"`, or Win+L, when that matters. The password is checked with `LogonUser` for your account (local, Microsoft account as `MicrosoftAccount\<email>`, domain or Entra ID) on a worker thread; it is never logged or written anywhere, and QmlHost's copy is wiped after the check.

**Blur.** `ScreencopyView` captures a monitor or a window with Windows.Graphics.Capture (no yellow capture border where Windows 11 allows it), so caelestia's blurred lock background, caelestia's window info popout (bar → active window, and the detached window info) and end_4's window previews show real content. A `HyprlandToplevel`'s `.wayland` resolves to its window even when the shell never uses `ToplevelManager` (caelestia doesn't). Window frames are shown opaque: GDI-drawn windows (most Win32 apps) carry alpha 0 in their capture, which used to make the preview transparent. Renders never capture your windows: with `--fake-data` previews show a test image, and `QMLHOST_RENDER_CAPTURE_HWND=0x<hwnd>` points every window preview of a render at one window you own (used for `out-cae2\renders\caelestia-winfo-live-preview.png`). Lock surfaces are excluded from capture, so the lock blurs the desktop underneath and screenshots never show the lock.

### Tiling

With `shell.json` `"tiling"` (Studio: **Tile windows like Hyprland**) QmlHost tiles windows with the layout, gaps, borders and binds of the shell's Hyprland config (`src\wm\`). Every top-level app window tiles, Task Manager, Settings and UWP apps included. Only real popups float: owned windows, modal and fixed-size dialogs, frameless popups (splash screens), small always-on-top windows (Picture-in-Picture), plus Hyprland `windowrule` floats and `home\.config\qmlhost\tiling.json` floats. The Windows shell and Desktop Studio are left alone. Dwindle splits the largest tile along its longer side, so 1-4 windows give full screen, halves, a half and two quarters, and a 2x2 grid. Dropping a tile (title-bar drag or Win+drag) onto another one puts it on the side of that tile nearest the cursor; dropping it in the middle of the tile swaps the two; empty space snaps it back. `movewindow l/r/u/d` swaps with the neighbour. Focus follows the mouse like Hyprland's `input:follow_mouse = 1` (the default; `0` in the Hyprland config or `"followMouse": 0` in `tiling.json` turns it off): when the pointer rests on another managed window, it is activated. Not while a button is held, a menu, Alt+Tab, Start or a dialog has focus, the shell's own bars, popups, launcher or lock screen are in use, or a full-screen app or game is in front. Window animations always play; only Battery Saver skips them. An app whose minimum size is larger than its tile stays tiled and overflows the tile; it floats only when the minimum is larger than the work area.

**Apps open where you are.** Launching an app from the shell's launcher (DesktopEntry.execute, `xdg-open shell:AppsFolder\...`, `app2unit`, `gtk-launch`), Hyprland `exec`, or left-clicking its tray icon while on virtual desktop N brings the app to desktop N, like Hyprland. A single-instance app whose window lives on another desktop (Spotify on desktop 1, or hidden in the tray) would otherwise make Windows switch to that desktop. Its hidden windows are moved to desktop N before it reacts; when it activates a window on another desktop within 5 seconds of the launch anyway, that window is moved to desktop N, Windows is switched back and the window focused (once per launch). Activations the user did not launch are left to Windows: Alt+Tab, Win+Tab, taskbar clicks, notifications. Browsers that answer a launch with a new window keep their other windows where they are. `QMLHOST_LAUNCH_FOLLOW=0` turns it off. Code: `src\modules\desktop\launchfollow*`.

**Admin windows.** Windows can't move windows of programs that run as administrator (Task Manager, admin terminals, installers) from a normal process. Without help the layout tiles around them, and `tiling-status.json` next to `shell.json` counts them so Studio can show "N admin windows can't be tiled". Studio's **Tile admin windows too** installs a helper and asks for permission once. The helper is a copy of `QmlHost.exe` in `%ProgramFiles%\DesktopStudio\QmlHostWmHelper\`, started by the scheduled task "DesktopStudio QmlHost WM helper" (highest run level, so later starts need no prompt). QmlHost starts it when an admin window appears, and it exits with QmlHost. The helper only accepts `QmlHostCore.exe` of the install that set it up, over a pipe only your account can open. It only moves, restores or maximizes, frames (border colour, corners) and focuses top-level windows of elevated programs. It starts nothing and reads or writes no files. Details: `src\win\wmhelper.hpp`.

## Linux commands, Git Bash and shims

Configs call Linux tools through `Process`, `execDetached` and `bash -c`. QmlHost answers the common ones itself, from the same Windows backends the QML modules use:

`hyprctl` (`-j` monitors, workspaces, clients, activewindow, dispatch, …), `nmcli`, `wpctl`, `pactl`, `playerctl`, `brightnessctl`, `ddcutil`, `notify-send`, `wl-copy`, `wl-paste`, `cliphist`, `loginctl`, `systemctl`, `xdg-open`, `pidof`, `pkill`, `killall`, `qs`/`quickshell` (`ipc call`), `matugen` (scheme as JSON), `caelestia` (see below), `qalc`, `jq` (subset), `lscpu`, plus coreutils such as `cat`, `ls`, `date`, `head`, `wc`.

- A direct call (`["hyprctl", "-j", "clients"]`) goes to the shim without any shell.
- `bash -c "…"` strings run in **Git for Windows' bash** when it is installed, with the shims first on PATH (`home\bin`). QmlHost never bundles a bash. Without Git Bash a small built-in interpreter runs simple strings (`&&`, `||`, `;`, pipes, `$(…)`, variables, `test`); `--check` lists the strings it cannot run.
- Anything that would change the machine (power, lock, clipboard writes, volume, Wi-Fi, window actions) is skipped and logged under `--render` and in the self-test.
- Tools with no Windows meaning (`grim`, `ydotool`, `hyprpicker`, `cava`, …) are reported as missing by `--check`.

## Fonts, palette, IPC

**Fonts.** QmlHost ships Material Symbols Rounded, Rubik and CaskaydiaCove NF in `fonts\` next to `QmlHost.exe`, so a freshly imported caelestia or end-4 shell renders icon ligatures immediately (the shutdown icon is `power_settings_new`, not the word "settings"). It also loads every `.ttf`/`.otf` under the config folder, `home\.local\share\fonts`, `home\.fonts` and `QMLHOST_FONT_DIRS`; user fonts win by family name. Google Sans Flex is bundled by caelestia itself and loaded by its `FontLoader`.

**Desktop Studio palette.** With **Use Desktop Studio palette** on (`"usePalette": true`), the host reads the profile's `theme` (layout.json is only read) and writes the palette as Material 3 colours in the two formats imported shells read: caelestia's `home\.local\state\caelestia\scheme.json` and matugen's `home\.local\state\quickshell\user\generated\colors.json`. It does this at start and again whenever the profile's theme changes, and the shells' own file watchers pick it up. `caelestia scheme set -n desktopstudio -m light` switches caelestia to the light variant; other schemes can be dropped into `home\.local\share\caelestia\schemes\<name>\<flavour>\<mode>.txt`. The avatar (`home\.face`) is your Windows account picture, or a placeholder.

**caelestia CLI and the launcher's `>` actions.** QmlHost ports caelestia-dots/cli (@ea4cc5e), so every launcher action works: `>scheme` lists the CLI's bundled schemes (catppuccin, gruvbox, rosepine, tokyonight, …) plus `desktopstudio` and `dynamic`; `>variant` and `>light`/`>dark` regenerate the dynamic scheme. The dynamic scheme is made from the wallpaper with Google's material-color-utilities (2025 colour spec, matching materialyoucolor 3.0 key for key). `>wallpaper` and `>random` set the wallpaper, and the Windows desktop wallpaper follows it. To stop that, set `"setWindowsWallpaper": false` in `home\.config\qmlhost\wallpapers.json`. The shell's own fallback image is never pushed to Windows. `>lock` (and `loginctl lock-session` from any shell, e.g. end_4's session menu) shows the shell's lock screen; only with `"lockMode": "windows"` is Windows locked too (LockWorkStation is never called in the default `"shell"` mode, even when the shell has no lock screen: then the command fails with a message). Shutdown, reboot, logout and sleep use the Windows power functions. `>settings` opens caelestia's settings window (nexus). `>calc` uses the built-in calculator, and "Open in calculator" opens Windows Calculator.

- **Wallpaper folders:** `home\Pictures\Wallpapers` holds junctions to the folders listed under `links` in `home\.config\qmlhost\wallpapers.json`. By default these are `Windows` (`%WINDIR%\Web\Wallpaper`) and `Pictures` (`%USERPROFILE%\Pictures\Wallpapers`, when it exists).
- **Screenshots:** `caelestia screenshot` saves to the Windows Screenshots folder (or `CAELESTIA_SCREENSHOTS_DIR`) and copies the image to the clipboard; `-r` opens the area picker.
- **Visualiser / beat:** the first time caelestia reads the audio feed, QmlHost registers as a Media.exe consumer (`%LOCALAPPDATA%\DesktopStudio\media-session\consumer-<pid>.json`, removed at exit), so Desktop Studio keeps Media.exe running for it even in exclusive mode, when no Desktop Studio widget needs it. `QMLHOST_NO_MEDIA_CONSUMER=1` turns this off.
- **Not available on Windows:** `record`, `toggle` (special workspaces), `resizer`, `clipboard` and `emoji` print a message instead.

**caelestia colours follow the wallpaper.** For a caelestia config the host makes the dynamic scheme the default (run mode):
- No wallpaper chosen yet (or only caelestia's bundled fallback): caelestia shows the current Windows desktop wallpaper.
- Once per shell (`home\.local\state\qmlhost\auto-scheme.json`), the scheme becomes `dynamic`, keeping your light/dark mode and variant. A scheme you pick later in caelestia stays.
- While the scheme is dynamic, the colours are regenerated whenever the wallpaper changes: caelestia's own picker, and the Windows wallpaper changing outside caelestia (Settings, slideshow, Spotlight; watched via WM_SETTINGCHANGE, a registry watch on `HKCU\Control Panel\Desktop`, the `TranscodedWallpaper` folder and a 60 s poll). Windows changes are followed only while caelestia's wallpaper is synced with Windows (`setWindowsWallpaper` / `syncWindowsWallpaper`, see above); they are never pushed back.
- **Precedence:** with **Use Desktop Studio palette** on, the palette wins: the scheme is never switched or regenerated (the picture still follows Windows). Then dynamic (the default), then a scheme you chose. Opt out with `"autoScheme": false` in `shell.json` or `QMLHOST_AUTO_SCHEME=0`.

**Brightness.** caelestia's brightness OSD follows changes Windows makes (Fn keys, quick settings, Settings): the compat overlay runs `brightnessctl watch` (a QmlHost extension that streams `<cur> <max>` from WMI `WmiMonitorBrightnessEvent`, no polling), so the slider opens as on Linux. The slider sets the internal panel through WMI (`brightnessctl s`) and external monitors through DDC/CI (`ddcutil setvcp 10`).

**Temperatures.** caelestia's dashboard (Performance) and lock screen read CPU and GPU temperatures without drivers or admin rights: CPU from LibreHardwareMonitor/OpenHardwareMonitor when one runs, else the ACPI thermal zones (PDH, then WMI `MSAcpi_ThermalZoneTemperature`), else the integrated GPU's die sensor (AMD/Intel iGPUs sit in the CPU package; it can read a little below the hottest core). GPU from the driver's WDDM 2.4 perf data (what Task Manager shows), NVML for older NVIDIA drivers. A reading that is unavailable (for example a sleeping discrete GPU) shows a dash, not 0. Sources: `src\compat\caelestia\win\services\sensorswin.hpp`.

**IPC.** `IpcHandler { target: "bar"; function toggle(): void { … } }` is reachable from the shell's own processes with `qs ipc call bar toggle`, and in renders with `QmlHost --render … --ipc "bar toggle"`.

## GPU and power

Shells like caelestia draw full-screen transparent windows (border frame, bar and drawers in one, plus the wallpaper). Every frame re-renders that window and Windows' compositor (DWM) re-blends the whole screen, so QmlHost keeps the number of frames down:

- **Compute GPU ("iGPU Only" vs "Use dGPU when available").** By default (`gpuMode: "igpu"` in `gpu-mode.json` / `layout.json`), QmlHost renders on the power-saving integrated adapter (`DXGI_GPU_PREFERENCE_MINIMUM_POWER`). When set to `"Use dGPU when available"` (`gpuMode: "dgpu"`), QmlHost selects the discrete GPU (`DXGI_GPU_PREFERENCE_HIGH_PERFORMANCE`) independently while Windows desktop remains on the iGPU, and automatically releases the dGPU and transfers back to the iGPU inside the existing `QmlHost.exe` launcher session (core exit `75`) on charger unplug, PnP display-adapter removal, or `DXGI_ERROR_DEVICE_REMOVED`. On battery the dGPU is kept asleep even in `"dgpu"` mode (no probe device is opened); plugging in re-checks it. Explicit `QMLHOST_GPU=low|high|default|<index>` overrides the setting, and `QMLHOST_NO_GPU_PREF=1` skips `HKCU\Software\Microsoft\DirectX\UserGpuPreferences` updates. The first lines of the log name the chosen adapter.
- **Frame cap.** Qt advances animations on every vsync, which is 144 or 240 frames per second on a high-refresh panel. QmlHost advances them at most 60 times a second (the panel's rate when that is lower), on AC and on battery alike. Animations always play in full: same duration, every step, endless loops (a wavy progress ring, a spinning cover) at the same rate. Each window's frame requests are paced to the same interval, so a change under a layer (`layer.enabled`, MultiEffect) costs one frame, not two. Only with Windows **Battery Saver / Energy Saver** on is the cap 30 (20 for endless loops), and the tiling layer then skips its window animations. `QMLHOST_MAX_FPS=<n>` sets the cap (`0` = every vsync, Qt's default), `QMLHOST_DECOR_FPS=<n>` the rate of endless loops (`0` = same as the cap), and `QMLHOST_NO_FRAME_PACER=1` turns the pacing off.
- **Idle governor.** It never shortens an animation: it only pauses endless loops nobody can see, and Qt stops rendering by itself when nothing changes. An endless animation (or a FrameAnimation or AnimatedImage) whose item cannot be seen still makes Qt re-render its window. QmlHost pauses such animations while their item is hidden, at opacity 0, in a hidden or minimised window, covered by the shell's own lock screen, while the screen is off, while Windows is locked, while an exclusive full-screen app runs, or (game mode) while a borderless full-screen app is in front on its monitor, and resumes them on the next frame in which they can be seen. It leaves alone animations that drive their own visibility (a blink) and animations of properties declared in QML, since something visible may read those. A live ScreencopyView that cannot be seen stops re-rendering its window too. Configs cannot tell: `running` and `paused` keep their values. `QMLHOST_NO_IDLE_GOVERNOR=1` turns it off.
- **Frame report.** Frames per window are logged under `qmlhost.perf` every 10 s at debug level (`QMLHOST_LOG_RULES=qmlhost.perf.debug=true`). `QmlHost --run <shell> --perf-report [seconds]` (or `QMLHOST_PERF_REPORT=<seconds>`) logs them at info level, with the items that made each window re-render (`WavyLine #wave @components/controls/CircularProgress.qml:69 [Content]`). An idle desktop shows 0 frames.
- **Offscreen idle check.** `QmlHost --render <shell> out.png --fake-data --idle-probe 3000 --idle-report idle.json` steps the scene for 3 s after the capture and counts, per window, the frames an idle desktop would render, with and without the governor, and which items caused them.

## Debugging

- **`logs\qml.log`** (Studio shows the last 200 lines): engine warnings with file:line, "stub" notices, missing commands, Process stderr. `QMLHOST_LOG_RULES` takes Qt logging rules (for example `qmlhost.*=true`).
- **`QmlHost --check <shellDir> [--json out.json]`**: imports, types and commands with their support level, and `bash -c` strings the built-in shell cannot run. Exit code 1 means "problems found, still usable".
- **`QmlHost --render <shellDir> out.png [--fake-data] [--time ms] [--background gradient:#0b0f1a,#1a1030] [--ipc "drawers toggle launcher"] [--type ">variant "]`**: an offscreen screenshot that never touches the desktop. `--type` types into the focused text field after the IPC calls (`{Enter}`, `{Down}`… are keys). `--fake-data` uses deterministic sample services; `--use-palette` exports the palette first.
- **`QmlHost --run <shellDir> --force`**: run a shell by hand; stop it with Ctrl+C.
- `QMLHOST_WATCHDOG=<seconds>` dumps the GUI thread's stack when the event loop stalls.

## Editor setup

Our modules ship with `qmldir` and `.qmltypes` files under `<QmlHost dir>\qt\qml`, so qmlls and qmllint know every Quickshell type. Studio writes `config\.qmlls.ini` with three import paths: that folder, `home\.cache\qmlls` (generated `qs.*` modules, refreshed by `--check` and on every run) and the config folder.

- **VS Code:** install the *Qt Qml* extension (`theqtcompany.qt-qml`) and point its qmlls setting at a Qt 6.10 `qmlls.exe` (any Qt 6.10 install, or `qmlhost\.tools\qt\6.10.3\msvc2022_64\bin` in a source checkout). Open the shell's `config` folder.
- **Zed:** the QML extension starts `qmlls` from PATH; add Qt's `bin` folder to PATH and open the `config` folder.
- **Command line:** `qmllint -I "<QmlHost dir>\qt\qml" -I "<shell>\home\.cache\qmlls" shell.qml`. The bundled `hello-bar` lints clean.

## Developer notes

- **Build:** `qmlhost\build.ps1 [-FetchTools] [-OutDir dir] [-BuildDir dir] [-Version a.b.c.d]` needs MSVC 2022 Build Tools, CMake and Ninja. `-FetchTools` installs Qt 6.10.3 (msvc2022_64, with qt5compat, qtshadertools, qtimageformats, qtpositioning and qtmultimedia) into `.tools\qt` with aqtinstall. The default build directory is `%TEMP%\qmlhost-build` and the default deploy is `qmlhost\out`. The top-level `build.ps1` calls it with `-OutDir bin`.
- **Deploy layout:** `QmlHost.exe` (launcher, no Qt), `qt\QmlHostCore.exe` plus the trimmed Qt runtime, `qt\ds-shim.exe`, `qt\qml\…` (qmldir and qmltypes for editors), `qt\samples\`, `licenses\`.
- **Source layout:** `src\host` (modes, render, check, acceptance, palette export, app catalog, qmlls tooling), `src\win` (PanelWindow, AppBar, Process), `src\modules` (Windows backends per Quickshell module), `src\commands` (Linux command handlers, built-in shell, palette), `src\compat` (caelestia plugin, m3shapes, KDE, Qt 6.11 polyfills, per-config overlays), `src\capabilities.json` (the single support table behind `--check`).
- **Patches:** vendored Quickshell changes are marked `DS-PATCH` and listed in `third_party\quickshell\PATCHES.md`; host hooks live in `src\core\dshooks.hpp`. caelestia's plugin and m3shapes have their own `PATCHES.md`.
- **Compat overlays:** `--apply-compat <shell>` patches a copy of a known config (by repo and commit) for Qt 6.10 gaps and Linux paths; the user's own files are never edited.
- **Fixtures and acceptance:** `.fixtures\` holds caelestia @872554e (plus the older @77a7e1e overlay) and dots-hyprland @21733c3 (local only, never deployed). `QmlHost --acceptance <dir>` renders the samples and, when fixtures are present, caelestia (bar and dashboard) and end_4 ii and waffle, and writes `qmlhost-acceptance.json`. `QmlHost --self-test --report <txt>` runs the unit checks; neither changes machine state.
