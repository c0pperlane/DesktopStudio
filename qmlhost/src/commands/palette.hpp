#pragma once
// Desktop Studio palette export (docs/quickshell-plan.md section 6 "Theme").
//
// The profile's layout.json `theme` object (background, panel, text, muted, border, accent,
// accent2) is read READ-ONLY and mapped onto Material 3 colour roles, then written into the
// shell's fake HOME in the two formats imported shells read:
//   caelestia: $XDG_STATE_HOME/caelestia/scheme.json
//              {"name","flavour","mode","variant","colours":{"primary":"rrggbb",...,"term0".."term15"}}
//   matugen (end_4 ii / waffle): $XDG_STATE_HOME/quickshell/user/generated/colors.json
//              {"primary":"#rrggbb","on_primary":...} (flat snake_case)
// Enabled per shell by shell.json "usePalette": true; exported at host start and again whenever
// layout.json changes (run mode). layout.json is never written.

#include <qjsonobject.h>
#include <qstring.h>

namespace qmlhost::palette {

// %DESKTOPSTUDIO_LAYOUT% or %LOCALAPPDATA%\DesktopStudio\layout.json.
QString layoutPath();
// The `theme` object of a layout.json ({} when missing or unreadable).
QJsonObject readTheme(const QString& layoutFile);
// True when the theme's background is dark.
bool themeIsDark(const QJsonObject& theme);
// caelestia colour map (camelCase keys, "rrggbb" values). mode: "dark", "light" or "" (theme's own).
QJsonObject caelestiaColours(const QJsonObject& theme, const QString& mode);
// Full caelestia scheme.json object for the palette ("desktopstudio" / "default").
QJsonObject caelestiaScheme(const QJsonObject& theme, const QString& mode);
// matugen colors.json object from caelestia colours (snake_case keys, "#rrggbb").
QJsonObject matugenColors(const QJsonObject& caelestiaColours);

// Writes scheme.json and colors.json under `home` (the shell's fake HOME). False + error on failure.
bool exportTo(const QString& home, const QJsonObject& theme, QString* error = nullptr);

// Host hook: exports once now when enabled and, when `watch` is true, again whenever
// layout.json changes (debounced). Safe to call with enabled=false (does nothing).
void install(bool enabled, const QString& home, bool watch);

// Writes a placeholder or the Windows account picture to <home>/.face when the shell has none
// (never overwrites a .face the user put there). `fake` forces the deterministic placeholder.
void ensureFace(const QString& home, bool fake);

} // namespace qmlhost::palette
