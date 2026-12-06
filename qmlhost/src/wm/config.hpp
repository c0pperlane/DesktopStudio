#pragma once
// Tiling configuration: Hyprland's general{} / decoration{} / dwindle{} / master{} / animations{}
// values, window rules, and keybinds, read from the dotfiles' Hyprland config (classic hyprland.conf
// or the Lua config both caelestia-dots and end_4 use), then overridden by <HOME>/.config/qmlhost/tiling.json.

#include <array>

#include <qcolor.h>
#include <qhash.h>
#include <qjsonobject.h>
#include <qlist.h>
#include <qmap.h>
#include <qregularexpression.h>
#include <qsize.h>
#include <qstring.h>
#include <qstringlist.h>
#include <qvariant.h>

#include "layout.hpp"

namespace qmlhost::wm {

struct ColourSpec {
	QColor literal;     // valid when not scheme-based
	QString schemeKey;  // "primary", "onSurfaceVariant", "outline_variant" ... (any case/style)
	int alpha = 255;
	[[nodiscard]] bool valid() const { return this->literal.isValid() || !this->schemeKey.isEmpty(); }
	[[nodiscard]] QString text() const;
	bool operator==(const ColourSpec&) const = default;
};
constexpr int kNoneAlpha = 0x18;

ColourSpec parseColour(const QString& text);

struct WindowRule {
	QString classRe;  // matched against the exe base name ("firefox") and the Win32 class
	QString titleRe;
	bool floatIt = true; // false: force tiling ("tile")
	bool hasFloatDecision = true;
	int workspace = 0;
	bool workspaceSilent = false;
	bool center = false;
	bool fullscreen = false;
	QString sizeSpec;
	QString moveSpec;
	QString source; // file:line, for diagnostics
	[[nodiscard]] bool matches(const QString& appClass, const QString& winClass, const QString& title) const;
};

struct HyprBind {
	QString keys;       // Hyprland key chord ("SUPER + Left" or "SUPER SHIFT, Q")
	QString dispatcher; // "movefocus", "workspace", "exec", "global", ...
	QString arg;        // "l", "2", "kitty", "quickshell:sidebarLeftToggle", ...
	QString description;
	QString source;
};

struct TilingConfig {
	LayoutParams layout;
	int borderSize = 2;
	int rounding = 10;
	ColourSpec activeBorder;   // default scheme:primary
	ColourSpec inactiveBorder; // default scheme:outline_variant
	bool animations = true;
	int animationMs = 200;
	bool workspaceAnimations = true;
	int workspaceAnimMs = 240;
	QString workspaceAnimStyle = QStringLiteral("slide");
	std::array<double, 4> workspaceBezier {0.05, 0.9, 0.1, 1.0};
	int workspaceGap = 20;
	QString corners; // "" = from rounding; "round" | "small" | "none" | "default"
	QList<WindowRule> rules;
	QHash<int, QString> workspaceLayout;
	QMap<QString, QStringList> binds; // dispatcher -> chords ("movefocus l" -> ["Win+Left"]), tiling.json / hypr binds
	QList<HyprBind> rawBinds;
	QStringList disabledBinds;
	bool keybinds = true;
	bool mouse = true;
	int followMouse = 1;
	QString hyprConfigPath; // tiling.json "hyprConfig"
	QStringList sources;
	QStringList notes;
};

TilingConfig defaultTilingConfig();

// A set of config files relative to the hypr folder ("hyprland.lua", "hyprland/general.lua").
using FileSet = QHash<QString, QString>;

bool applyHyprConfig(const FileSet& files, TilingConfig& cfg);
FileSet loadFileSet(const QString& dir);
void applyTilingJson(const QJsonObject& obj, TilingConfig& cfg);

// ---- Lua subset (exposed for tests) ---------------------------------------------------------
struct LuaResult {
	QVariantMap config;                // merged hl.config({...}) tables
	QList<QVariantMap> windowRules;    // hl.window_rule tables (after tag expansion)
	QList<QVariantMap> workspaceRules; // hl.workspace_rule tables
	QList<HyprBind> binds;             // hl.bind(...) entries
	QStringList errors;
};
LuaResult evalHyprLua(const FileSet& files, const QString& entry);

// Classic hyprland.conf: "section:key" -> value, plus windowrule/workspace/bind lines.
struct ConfResult {
	QMap<QString, QString> values;
	QStringList windowRules; // "float, class:^(x)$" (v1 / v2 / 0.53 block syntax), normalized
	QStringList workspaceRules;
	QList<HyprBind> binds;
	QStringList unbinds; // normalized Windows chords unbound by `unbind = MODS, KEY`
};
ConfResult parseHyprConf(const FileSet& files, const QString& entry);

// Extracts GlobalShortcut + `ipc:<target> <fn>` map from a `.config/hypr` FileSet.
QMap<QString, QStringList> extractHyprShortcutBinds(const FileSet& files);

QHash<QString, QColor> readSchemeColours(const QString& home, QStringList* files = nullptr);
QColor resolveColour(const ColourSpec& spec, const QHash<QString, QColor>& scheme, const QColor& under);

} // namespace qmlhost::wm
