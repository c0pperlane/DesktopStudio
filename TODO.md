# TODO

## Shipped in Production Build (`bin\` and `dist\DesktopStudioSetup.exe`)

- [x] **Top-level Studio mode switcher (`Windows Widgets` vs `QML Dotfiles`)**: dedicated 3-column QML Dotfiles workspace with single-active dotfile selector (Desktop mode / Imported dotfiles / Custom & templates), overview & live log cards, and 4 inspector subsections (`General`, `Appearance`, `Tiling`, `Lock & Logs`).
- [x] **Complete Quickshell / QML & Hyprland dotfiles parser**: full QML header scanner (comments/strings/semicolons), `//@ if`/`elif`/`else`/`endif` preprocessor, `Name.qml.json` singletons, JS/MJS & dynamic Loader directory discovery, GLSL 440 -> HLSL shader baking, enum `toString()`, and Hyprland `.conf` + `.lua` parser (`$var`, `source=` globs, 0.53 `windowrule{}`, `bindd`/`unbind`, Lua conditionals/loops/functions, live `.config/hypr` hot-reload).
- [x] **End-4 (`dots-hyprland`) & Caelestia parity**: standalone `QmlHost --app` window mode (`settings.qml`, `welcome.qml` via `qs -p`), vendored `rounded-polygon-qmljs` `shapes` submodule auto-population, `ii` & `waffle` panel family support, DPAPI `secret-tool`, `magick`/`convert`/`identify`, `xdg-user-dir`, `kcmshell6`, `pavucontrol`, `kdialog`, `jq` assignment, and live clipboard -> `cliphist` sync.
- [x] **Workspace-aware app launching**: synchronous virtual-desktop intent capture, `[workspace N]` dispatcher support, transient COM query resilience, and `WinPanelWindow` foreground-restore workspace guard so launched apps stay on the active/target desktop instead of jumping to Desktop 1.
- [x] **Runtime, Panels & Installer hardening**: fixed `dragTopToDock` when `Runtime.exe` owns the native taskbar band, added clean resident `Panels.exe` shutdown (`DesktopStudio.ClosePanel.1`) on QML exclusive mode and setup upgrades, added `VERSIONINFO` resources to all Desktop Studio PE binaries, and scoped code-signing to Desktop Studio's own binaries.

## Future Ideas

- [ ] Free-grid composable Start menu block editor with custom widget blocks inside Start.
- [ ] Optional entrance motion presets for desktop cards on initial profile start.
