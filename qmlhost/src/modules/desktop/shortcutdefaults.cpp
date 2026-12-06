#include "shortcutdefaults.hpp"

#include <qdir.h>
#include <qfile.h>
#include <qfileinfo.h>
#include <qjsonarray.h>
#include <qjsondocument.h>
#include <qregularexpression.h>

#include "hotkeys.hpp"
#include "winkeys.hpp"

namespace qmlhost::desktop {

std::function<ShortcutMap(const QString& hyprDir)>& hyprDirShortcutExtractor() {
	static std::function<ShortcutMap(const QString&)> fn; // NOLINT
	return fn;
}

namespace {

QStringList chordList(const QJsonValue& v) {
	QStringList out;
	if (v.isString()) {
		if (!v.toString().trimmed().isEmpty()) out << v.toString().trimmed();
	} else if (v.isArray()) {
		for (const auto& e: v.toArray())
			if (e.isString() && !e.toString().trimmed().isEmpty()) out << e.toString().trimmed();
	}
	return out;
}

QJsonObject readJsonObject(const QString& path) {
	QFile f(path);
	if (!f.open(QFile::ReadOnly)) return {};
	return QJsonDocument::fromJson(f.readAll()).object();
}

} // namespace

bool shortcutDetectMatches(const QString& configDir, const QJsonObject& detect) {
	if (configDir.isEmpty()) return false;
	for (const auto& f: detect["allFiles"].toArray())
		if (!QFileInfo(configDir + "/" + f.toString()).isFile()) return false;
	auto contains = detect["fileContains"].toObject();
	for (auto it = contains.begin(); it != contains.end(); ++it) {
		QFile file(configDir + "/" + it.key());
		if (!file.open(QFile::ReadOnly) || !QString::fromUtf8(file.readAll()).contains(it.value().toString())) return false;
	}
	return true;
}

ShortcutDefaults parseShortcutDefaults(const QJsonObject& obj) {
	ShortcutDefaults d;
	d.id = obj["id"].toString();
	d.source = obj["source"].toString();
	auto sc = obj["shortcuts"].toObject();
	for (auto it = sc.begin(); it != sc.end(); ++it) {
		auto list = chordList(it.value());
		if (!list.isEmpty()) d.shortcuts.insert(it.key(), list);
	}
	auto sk = obj["skipped"].toObject();
	for (auto it = sk.begin(); it != sk.end(); ++it) d.skipped.insert(it.key(), it.value().toString());
	return d;
}

QList<ShortcutDefaults> compatShortcutDefaults(const QString& configDir) {
	QList<ShortcutDefaults> out;
	QDir dir(":/qmlhost/shortcuts");
	for (const auto& name: dir.entryList({"*.json"}, QDir::Files, QDir::Name)) {
		auto obj = readJsonObject(dir.filePath(name));
		if (obj.isEmpty() || !shortcutDetectMatches(configDir, obj["detect"].toObject())) continue;
		out << parseShortcutDefaults(obj);
	}
	return out;
}

ShortcutMap effectiveShortcutDefaults(const QString& configDir, const QString& hyprDir) {
	ShortcutMap defaults;
	QSet<QString> skippedOnly;
	QSet<QString> mediaSkipped;
	const auto compat = compatShortcutDefaults(configDir);
	for (const auto& d: compat) {
		for (auto it = d.shortcuts.begin(); it != d.shortcuts.end(); ++it) defaults.insert(it.key(), it.value());
		for (auto it = d.skipped.begin(); it != d.skipped.end(); ++it) {
			if (!d.shortcuts.contains(it.key())) skippedOnly.insert(it.key());
			else if (it.value().contains("XF86Audio", Qt::CaseInsensitive)) mediaSkipped.insert(it.key());
		}
	}
	if (auto& extractor = hyprDirShortcutExtractor(); extractor && !hyprDir.isEmpty()) {
		const auto fromHypr = extractor(hyprDir);
		for (auto it = fromHypr.begin(); it != fromHypr.end(); ++it) {
			if (skippedOnly.contains(it.key())) continue;
			QStringList filtered;
			for (const auto& chord: it.value()) {
				if (mediaSkipped.contains(it.key()) && chord.startsWith("XF86Audio", Qt::CaseInsensitive)) continue;
				if (!HotkeyManager::reservedReason(HotkeyManager::parseChord(chord)).isEmpty()) continue;
				filtered << chord;
			}
			if (!filtered.isEmpty()) defaults.insert(it.key(), filtered);
		}
	}
	return defaults;
}

ShortcutMap parseShortcutMap(const QJsonObject& objIn, QSet<QString>* disabled) {
	auto obj = objIn;
	if (obj.value("shortcuts").isObject()) obj = obj.value("shortcuts").toObject();
	ShortcutMap out;
	for (auto it = obj.begin(); it != obj.end(); ++it) {
		if (it.key().startsWith('_') || it.key() == "version") continue;
		auto v = it.value();
		if (!v.isString() && !v.isArray() && !v.isNull()) continue;
		auto list = chordList(v);
		if (list.isEmpty()) {
			if (disabled) disabled->insert(it.key());
		} else {
			out.insert(it.key(), list);
		}
	}
	return out;
}

ShortcutMap mergeShortcutMaps(const ShortcutMap& defaults, const ShortcutMap& user, const QSet<QString>& disabled) {
	auto out = defaults;
	for (const auto& key: disabled) out.remove(key);
	for (auto it = user.begin(); it != user.end(); ++it) out.insert(it.key(), it.value());
	return out;
}

QString runningConfigDir() { return QDir::fromNativeSeparators(qEnvironmentVariable("QMLHOST_CONFIG_DIR")); }

bool winKeyOpensShell() {
	auto env = qEnvironmentVariable("QMLHOST_WINKEY");
	if (env == "0") return false;
	if (env == "1") return true;
	auto config = runningConfigDir();
	if (config.isEmpty()) return true;
	auto manifest = readJsonObject(config + "/../shell.json");
	auto v = manifest.value("winKeyOpensShell");
	return v.isBool() ? v.toBool() : true;
}

// ---- Hyprland binds -------------------------------------------------------------------------

QString hyprKeysToChord(const QString& keysIn, QString* error) {
	auto fail = [&](const QString& why) {
		if (error) *error = why;
		return QString();
	};
	auto keys = keysIn.trimmed();
	QStringList modTokens;
	QString key;
	if (keys.contains(',')) { // classic "SUPER SHIFT, S"
		auto comma = keys.indexOf(',');
		modTokens = keys.left(comma).split(QRegularExpression("[\\s+_]+"), Qt::SkipEmptyParts);
		key = keys.mid(comma + 1).trimmed();
	} else { // Lua "SUPER + SHIFT + S"
		auto parts = keys.split('+', Qt::SkipEmptyParts);
		for (auto& p: parts) p = p.trimmed();
		if (parts.isEmpty()) return fail("empty bind");
		key = parts.takeLast();
		modTokens = parts;
	}
	unsigned mods = 0;
	for (const auto& t: modTokens) {
		auto u = t.toUpper();
		if (u == "SUPER" || u == "WIN" || u == "MOD4" || u == "META" || u == "LOGO") mods |= KmWin;
		else if (u == "CTRL" || u == "CONTROL") mods |= KmCtrl;
		else if (u == "ALT" || u == "MOD1") mods |= KmAlt;
		else if (u == "SHIFT") mods |= KmShift;
		else return fail("unknown modifier '" + t + "'");
	}
	auto lower = key.toLower();
	if (lower == "super_l" || lower == "super_r") {
		if (mods == 0) return "Win:hold";
		if (mods == KmWin) return "Win";
		return fail("Win tap with other modifiers has no Windows chord");
	}
	if (lower.startsWith("mouse")) return fail("mouse binds have no Windows chord");
	if (lower.startsWith("xf86monbrightness")) return fail("brightness keys have no Windows virtual key");
	static const QMap<QString, QString> canon = {
	    {"space", "Space"},         {"tab", "Tab"},           {"return", "Enter"},       {"enter", "Enter"},
	    {"kp_enter", "Enter"},      {"escape", "Escape"},     {"esc", "Escape"},         {"backspace", "Backspace"},
	    {"delete", "Delete"},       {"insert", "Insert"},     {"home", "Home"},          {"end", "End"},
	    {"page_up", "PageUp"},      {"page_down", "PageDown"},{"prior", "PageUp"},       {"next", "PageDown"},
	    {"up", "Up"},               {"down", "Down"},         {"left", "Left"},          {"right", "Right"},
	    {"print", "Print"},         {"period", "Period"},     {"comma", "Comma"},        {"slash", "Slash"},
	    {"backslash", "Backslash"}, {"minus", "Minus"},       {"equal", "Equal"},        {"plus", "Equal"},
	    {"semicolon", "Semicolon"}, {"apostrophe", "Apostrophe"}, {"grave", "Grave"},    {"asciitilde", "Grave"},
	    {"bracketleft", "BracketLeft"}, {"bracketright", "BracketRight"},
	    {"code:10", "1"}, {"code:11", "2"}, {"code:12", "3"}, {"code:13", "4"}, {"code:14", "5"},
	    {"code:15", "6"}, {"code:16", "7"}, {"code:17", "8"}, {"code:18", "9"}, {"code:19", "0"},
	    {"code:20", "Minus"}, {"code:21", "Equal"}, {"code:36", "Enter"}, {"code:65", "Space"},
	};
	QString name;
	if (key.size() == 1) name = key.toUpper();
	else if (canon.contains(lower)) name = canon.value(lower);
	else if (QRegularExpression("^[fF]([1-9]|1[0-9]|2[0-4])$").match(key).hasMatch()) name = key.toUpper();
	else name = key;
	QStringList parts;
	if (mods & KmCtrl) parts << "Ctrl";
	if (mods & KmAlt) parts << "Alt";
	if (mods & KmShift) parts << "Shift";
	if (mods & KmWin) parts << "Win";
	parts << name;
	auto chord = parts.join('+');
	QString why;
	if (!HotkeyManager::parseChord(chord, &why).valid()) return fail(why.isEmpty() ? "no Windows key for '" + key + "'" : why);
	return chord;
}

QMap<QString, QStringList> parseLuaVariables(const QString& text) {
	QMap<QString, QStringList> out;
	static const QRegularExpression scalar(R"re(^\s*(?:local\s+)?(\w+)\s*=\s*"([^"]*)")re", QRegularExpression::MultilineOption);
	static const QRegularExpression table(R"re(^\s*(?:local\s+)?(\w+)\s*=\s*\{([^}]*)\})re", QRegularExpression::MultilineOption);
	static const QRegularExpression quoted(R"re("([^"]*)")re");
	for (auto it = scalar.globalMatch(text); it.hasNext();) {
		auto m = it.next();
		out.insert(m.captured(1), {m.captured(2)});
	}
	for (auto it = table.globalMatch(text); it.hasNext();) {
		auto m = it.next();
		QStringList values;
		for (auto q = quoted.globalMatch(m.captured(2)); q.hasNext();) values << q.next().captured(1);
		if (!values.isEmpty()) out.insert(m.captured(1), values);
	}
	return out;
}

QList<HyprGlobalBind> parseHyprGlobalBinds(const QString& text, const QMap<QString, QStringList>& varsIn) {
	QList<HyprGlobalBind> out;
	auto vars = varsIn;
	auto expandDollar = [&](const QString& s) {
		static const QRegularExpression dollar(R"(\$(\w+))");
		QString res;
		qsizetype last = 0;
		for (auto it = dollar.globalMatch(s); it.hasNext();) {
			auto m = it.next();
			res.append(QStringView(s).mid(last, m.capturedStart() - last));
			if (vars.contains(m.captured(1))) res.append(vars.value(m.captured(1)).value(0));
			else res.append(m.captured(0));
			last = m.capturedEnd();
		}
		res.append(QStringView(s).mid(last));
		return res;
	};
	// Classic hyprland.conf (line-by-line for single-pass $vars, bindd, and unbind).
	const auto lines = text.split('\n');
	for (int lineIdx = 0; lineIdx < lines.size(); ++lineIdx) {
		auto rawLine = lines[lineIdx];
		// Strip trailing `#` comment outside `##`.
		qsizetype commentPos = -1;
		for (qsizetype ci = 0; ci < rawLine.size(); ++ci) {
			if (rawLine[ci] == '#') {
				if (ci + 1 < rawLine.size() && rawLine[ci + 1] == '#') {
					++ci;
					continue;
				}
				commentPos = ci;
				break;
			}
		}
		if (commentPos >= 0) rawLine = rawLine.left(commentPos);
		const auto trimmed = rawLine.trimmed();
		if (trimmed.isEmpty()) continue;
		if (trimmed.startsWith('$')) {
			const auto eq = trimmed.indexOf('=');
			if (eq > 1) {
				const auto vname = trimmed.mid(1, eq - 1).trimmed();
				if (!varsIn.contains(vname)) vars.insert(vname, {expandDollar(trimmed.mid(eq + 1).trimmed())});
			}
			continue;
		}
		const auto eq = trimmed.indexOf('=');
		if (eq <= 0) continue;
		const auto lhs = trimmed.left(eq).trimmed().toLower();
		const auto rhs = expandDollar(trimmed.mid(eq + 1));
		if (lhs == "unbind") {
			const auto parts = rhs.split(',');
			if (parts.size() >= 2) {
				const auto chord = hyprKeysToChord(parts[0].trimmed() + ", " + parts[1].trimmed());
				if (!chord.isEmpty()) {
					for (qsizetype bi = out.size() - 1; bi >= 0; --bi) {
						if (hyprKeysToChord(out[bi].keys) == chord) out.removeAt(bi);
					}
				}
			}
			continue;
		}
		if (lhs.startsWith("bind") && !lhs.contains('m')) {
			const bool hasDesc = lhs.mid(4).contains('d');
			const auto parts = rhs.split(',');
			const int dispIdx = hasDesc ? 3 : 2;
			if (parts.size() > dispIdx + 1 && parts[dispIdx].trimmed().compare("global", Qt::CaseInsensitive) == 0) {
				const auto target = parts[dispIdx + 1].trimmed().section(QRegularExpression("\\s+"), 0, 0);
				if (!target.isEmpty()) {
					out << HyprGlobalBind {parts[0].trimmed() + ", " + parts[1].trimmed(), target, lineIdx + 1};
				}
			}
		}
	}
	// Lua (Hyprland 0.5x Lua config).
	auto lineOf = [&](qsizetype pos) { return static_cast<int>(text.left(pos).count('\n')) + 1; };
	static const QRegularExpression lua(
	    R"re((?:hl\.bind|create_bind)\s*\(\s*(\{[^}]*\}|"[^"]*"|[\w.]+)\s*,\s*hl\.dsp\.global\(\s*"([^"]+)"\s*\))re"
	);
	static const QRegularExpression item(R"re("([^"]*)"|([A-Za-z_][\w.]*))re");
	auto resolve = [&](const QString& token) -> QStringList {
		auto name = token.startsWith("vars.") ? token.mid(5) : token;
		return vars.value(name);
	};
	for (auto it = lua.globalMatch(text); it.hasNext();) {
		auto m = it.next();
		auto expr = m.captured(1);
		QStringList keys;
		if (expr.startsWith('"')) keys << expr.mid(1, expr.size() - 2);
		else if (expr.startsWith('{')) {
			for (auto i = item.globalMatch(expr.mid(1, expr.size() - 2)); i.hasNext();) {
				auto im = i.next();
				if (im.capturedLength(1) || im.captured(0) == "\"\"") keys << im.captured(1);
				else keys << resolve(im.captured(2));
			}
		} else keys << resolve(expr);
		for (const auto& k: keys)
			if (!k.trimmed().isEmpty()) out << HyprGlobalBind {k.trimmed(), m.captured(2), lineOf(m.capturedStart())};
	}
	return out;
}

} // namespace qmlhost::desktop
