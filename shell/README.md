# Windows shell settings

Studio opens **ShellSettings.exe** to manage Explorer's auto-hide setting, style presets, and a Windows task-list lyric button. Auto-hide uses Microsoft's AppBar messages. The first change saves a recovery snapshot in the user's local DesktopStudio data directory. **Restore previous** and the recovery command restore the recorded settings. [Microsoft AppBar messages](https://learn.microsoft.com/en-us/windows/win32/shell/abm-setstate)

## Styling

**Midnight**, **Orbit**, **Inkline**, and **Smoke** match Studio's dark matte, tonal, outlined, and translucent surfaces. Each preset chooses its own border, radius, and edge gap. Use the controls to override the preset before applying it. The previous presets remain available in the picker.

For an island preset on a bottom Windows taskbar, select **Flush to bottom edge**. The app strip and notification area sit at the bottom with two square lower corners and an open lower border. **Top gap** controls the space above them, and **Radius** rounds the two upper corners. **Export preset** includes the same geometry as **Apply to Explorer**.

**Export preset** writes a flat JSON settings object for the Windows 11 Taskbar Styler **Advanced → Mod settings** field. Back up the settings currently in that field before replacing them. The Floating Islands preset references the module's bundled DockLike theme. Configure its surface and border color, corner radius, gaps, and click-through behavior before exporting or applying. [Upstream theme](https://github.com/ramensoftware/windows-11-taskbar-styling-guide/tree/main/Themes/DockLike)

**Set up portable backend** downloads official Windhawk 2.0.0-alpha.8 and verifies SHA-256 7327471e2d93a8c58481321cce546632adb146cf125d17d7144d0e7d2a064967. Setup extracts a private portable installation under the DesktopStudio data directory and installs the module for the selected surface in its disabled state. Studio supports Taskbar Styler 1.11.2 and Start Menu Styler and Notification Center Styler 1.8. Applying a style enables its module. Restoring the last style on a module reinstates its previous settings and enabled state. [Pinned upstream release](https://github.com/ramensoftware/windhawk/releases/tag/2.0.0-alpha.8) · [Official portable setup instructions](https://github.com/ramensoftware/windhawk/discussions/395)

**Apply to Explorer** can also use an existing compatible settings CLI. Studio checks its app-adjacent shell-backend directory and an existing standard Windhawk installation if an owned portable backend is absent. The controller reads the current settings, validates a new settings map with the CLI's dry-run command, journals the prior state, applies the preset, and verifies the resulting settings. A subsequent external edit is preserved on recovery. [Upstream settings interface](https://github.com/ramensoftware/windhawk/blob/2.0.0-alpha.8/src/windhawk-core/cli/src/args.rs) · [Windhawk GPLv3 license](https://github.com/ramensoftware/windhawk/blob/main/LICENSE)

## Windows surfaces

Choose **Start menu**, **Notifications**, **Hardware keys**, or **Quick Settings** to edit the native Windows 11 surface. Each editor has its own colors, opacity, radius, and spacing. Start edits can adjust pinned columns, app labels, search, and recommendations. The notification editor styles cards and toggles the calendar and focus session sections. Hardware keys styles the volume and brightness on-screen indicators. Quick Settings styles the Win+A panel, its slider tracks and tiles, and toggles tile labels and the media controls. The exact available elements depend on the Windows build. [Start styling guide](https://github.com/ramensoftware/windows-11-start-menu-styling-guide) · [Notification and Quick Settings styling guide](https://github.com/ramensoftware/windows-11-notification-center-styling-guide) · [Hardware indicator examples](https://github.com/ramensoftware/windows-11-taskbar-styling-guide/tree/main/Themes/LayerMicaUI)

**Advanced rules** accepts a JSON array such as `[{"target":"TextBlock#PinnedListHeaderText","styles":["FontSize=19","FontWeight=SemiBold"]}]`. Built-in Apply adds the surface rules to the existing module settings. Taskbar and hardware indicators share their module. Notifications and Quick Settings also share a module. Each of the four surfaces can be restored separately. **Export** produces a complete module settings object for manual import into Windhawk. Manual import replaces the entire configuration of that module.

## Lyrics

**Open lyric button** creates an ordinary application window in the native Windows task list. With **Combine taskbar buttons and hide labels → Never**, Explorer displays the current lyric as the button's label. Clicking the button reveals media controls. Its placement follows Explorer's own task-list layout. The button and desktop widgets share the runtime's media session. Closing the lyric window releases its consumer.

## Commands

- **ShellSettings.exe** opens the settings window.
- **ShellSettings.exe --lyric-button** opens the native task-list window.
- **ShellSettings.exe --auto-hide on** enables Explorer's built-in edge reveal and records the previous state. Use **--auto-hide off** to show the taskbar continuously. The command checks Explorer's reported setting before returning success. This is a Windows account setting and follows the shell's multi-monitor taskbar policy.
- **ShellSettings.exe --restore** performs snapshot-based recovery and returns nonzero if it fails.
- **ShellSettings.exe --export "Floating Islands" "C:\path\preset.json"** exports settings.
- **ShellSettings.exe --self-test** verifies preset merging, preservation, and serialization without touching Explorer settings.

