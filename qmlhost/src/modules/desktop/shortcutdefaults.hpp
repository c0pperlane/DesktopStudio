#pragma once
// GlobalShortcut bindings: compat defaults per known config, the user's shortcuts.json, and the
// Hyprland bind parser used to derive the defaults from the dotfiles.
//
// Compat defaults are embedded at :/qmlhost/shortcuts/<id>.json (sources:
// src/compat/caelestia/shortcuts.json, src/compat/end4/shortcuts.json):
//   { "version": 1, "id": "caelestia", "source": "...", "detect": { "allFiles": [...],
//     "fileContains": { "shell.qml": "..." } },
//     "shortcuts": { "caelestia:launcher": "Win", "quickshell:x": ["Win+A", "Win+B"],
//                    "ipc:search toggle": "Win" },
//     "skipped": { "caelestia:lock": "why" } }
// A default applies when its `detect` rules match the running config folder (QMLHOST_CONFIG_DIR).
// The shell's <HOME>/.config/qmlhost/shortcuts.json overrides per key; "" / null / [] disables a
// default. Keys "ipc:<target> <function> [args]" call an IpcHandler instead of a GlobalShortcut.
// Effective defaults are written to <HOME>/.config/qmlhost/shortcuts.defaults.json for reference
// (shortcuts.json itself is never written by the host).
//
// Chord values: desktop/hotkeys.hpp syntax, plus "Win" (tap the Win key alone) and "Win:hold"
// (pressed while Win is held, transparent).

#include <functional>

#include <qjsonobject.h>
#include <qlist.h>
#include <qmap.h>
#include <qset.h>
#include <qstring.h>
#include <qstringlist.h>

namespace qmlhost::desktop {

using ShortcutMap = QMap<QString, QStringList>;

// Registered by qmlhost-wm so GlobalShortcut and tiling keybinds share `.config/hypr` shortcut extraction.
std::function<ShortcutMap(const QString& hyprDir)>& hyprDirShortcutExtractor();

struct ShortcutDefaults {
	QString id;
	QString source;
	ShortcutMap shortcuts;
	QMap<QString, QString> skipped;
};

// Folder detection shared with the compat overlays' `detect` block.
bool shortcutDetectMatches(const QString& configDir, const QJsonObject& detect);
ShortcutDefaults parseShortcutDefaults(const QJsonObject& obj);
// Every embedded default set whose detect rules match `configDir`.
QList<ShortcutDefaults> compatShortcutDefaults(const QString& configDir);
// Compat defaults overlaid by `<HOME>/.config/hypr` binds (respecting compat skipped keys).
ShortcutMap effectiveShortcutDefaults(const QString& configDir, const QString& hyprDir);

// A shortcuts.json object (flat or under "shortcuts"); keys with "" / null / [] go to `disabled`.
ShortcutMap parseShortcutMap(const QJsonObject& obj, QSet<QString>* disabled = nullptr);
// Defaults overlaid by the user map; disabled keys are dropped.
ShortcutMap mergeShortcutMaps(const ShortcutMap& defaults, const ShortcutMap& user, const QSet<QString>& disabled);

// The running shell: QMLHOST_CONFIG_DIR, and shell.json next to it (CONTRACT layout).
QString runningConfigDir();
// shell.json "winKeyOpensShell" (default true); QMLHOST_WINKEY=0/1 overrides.
bool winKeyOpensShell();

// ---- Hyprland binds -------------------------------------------------------------------------
// "SUPER + SHIFT + S" / "SUPER SHIFT, S" -> "Ctrl+Alt+Shift+Win+Key" order; "SUPER + SUPER_L" ->
// "Win"; bare "SUPER_L" -> "Win:hold". Empty with `error` set when the key has no Windows chord
// (mouse buttons, XF86MonBrightness*, ...).
QString hyprKeysToChord(const QString& keys, QString* error = nullptr);

struct HyprGlobalBind {
	QString keys;   // Hyprland key string as written (after variable expansion)
	QString target; // "appid:name"
	int line = 0;
};

// `name = "value"` and `name = { "a", "b" }` assignments of a Lua file (caelestia variables.lua).
QMap<QString, QStringList> parseLuaVariables(const QString& text);
// Global binds of a Hyprland config: classic `bind[flags] = MODS, key, global, appid:name` and Lua
// `hl.bind(keys, hl.dsp.global("appid:name"), ...)` / `create_bind(vars.x | "keys" | {..}, ...)`.
QList<HyprGlobalBind> parseHyprGlobalBinds(const QString& text, const QMap<QString, QStringList>& vars = {});

} // namespace qmlhost::desktop
