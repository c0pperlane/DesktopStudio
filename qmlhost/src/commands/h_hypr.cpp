// hyprctl(1) on Windows, answered from the Quickshell.Hyprland backend (modules/hyprland:
// virtual desktops as workspaces, top-level windows as clients). JSON shapes follow
// `hyprctl -j` (the backend's lastIpcObject already uses the upstream field names).
//
// Supported: [-j] workspaces | activeworkspace | monitors [all] | clients | activewindow |
// devices | layers | binds | getoption <opt> | version | cursorpos | splash | instances |
// dispatch <dispatcher...> | keyword <opt> <value> | reload | --batch "a; b" | hyprsunset ...
#include <qguiapplication.h>
#include <qhash.h>
#include <qjsonarray.h>
#include <qjsondocument.h>
#include <qjsonobject.h>
#include <qmutex.h>
#include <qscreen.h>

#include <windows.h>

#include "commands.hpp"
#include "modules/desktop/common.hpp"
#include "modules/desktop/shortcutdefaults.hpp"
#include "modules/hyprland/hyprland.hpp"

namespace qmlhost::commands {

namespace {

using hyprland::HyprState;

QHash<QString, QString>& keywords() {
	static QHash<QString, QString> k;
	return k;
}
int& sunsetTemperature() {
	static int t = 6500;
	return t;
}
int& sunsetGamma() {
	static int g = 100;
	return g;
}

QString json(const QJsonValue& v) {
	if (v.isArray()) return QString::fromUtf8(QJsonDocument(v.toArray()).toJson(QJsonDocument::Indented)).trimmed();
	return QString::fromUtf8(QJsonDocument(v.toObject()).toJson(QJsonDocument::Indented)).trimmed();
}

QJsonObject obj(const QVariantMap& m) { return QJsonObject::fromVariantMap(m); }

bool haveState(Ctx& c) {
	if (c.hosted) return true;
	c.eprintln("HYPRLAND_INSTANCE_SIGNATURE not set! (is QmlHost running?)");
	return false;
}

QJsonArray monitorsJson() {
	QJsonArray a;
	for (auto* m: HyprState::instance()->monitors.valueList()) a.append(obj(m->lastIpcObject()));
	return a;
}
QJsonArray workspacesJson() {
	QJsonArray a;
	for (auto* w: HyprState::instance()->workspaces.valueList()) a.append(obj(w->lastIpcObject()));
	return a;
}
QJsonArray clientsJson() {
	QJsonArray a;
	for (auto* t: HyprState::instance()->toplevels.valueList()) a.append(obj(t->lastIpcObject()));
	return a;
}

QString keyboardLayout(QString* keymap) {
	auto hkl = GetKeyboardLayout(GetWindowThreadProcessId(GetForegroundWindow(), nullptr));
	auto lang = LOWORD(reinterpret_cast<quintptr>(hkl));
	wchar_t iso[16] {};
	wchar_t name[128] {};
	LCID lcid = MAKELCID(lang, SORT_DEFAULT);
	GetLocaleInfoW(lcid, LOCALE_SISO3166CTRYNAME, iso, 16);
	GetLocaleInfoW(lcid, LOCALE_SENGLISHDISPLAYNAME, name, 128);
	if (keymap) *keymap = QString::fromWCharArray(name);
	auto code = QString::fromWCharArray(iso).toLower();
	if (code.isEmpty() || code == "us" || code == "gb") return code == "gb" ? "gb" : "us";
	return code;
}

QJsonObject devicesJson() {
	QString keymap;
	auto layout = keyboardLayout(&keymap);
	if (dryRun()) {
		layout = "us";
		keymap = "English (US)";
	}
	return QJsonObject {
	    {"mice", QJsonArray {QJsonObject {{"address", "0x1"}, {"name", "windows-pointer"}, {"defaultSpeed", 0.0}, {"scrollFactor", 1.0}}}},
	    {"keyboards", QJsonArray {QJsonObject {
	        {"address", "0x2"}, {"name", "windows-keyboard"}, {"rules", ""}, {"model", ""}, {"layout", layout},
	        {"variant", ""}, {"options", ""}, {"active_layout_index", 0}, {"active_keymap", keymap},
	        {"capsLock", (GetKeyState(VK_CAPITAL) & 1) != 0}, {"numLock", (GetKeyState(VK_NUMLOCK) & 1) != 0},
	        {"main", true},
	    }}},
	    {"tablets", QJsonArray {}},
	    {"touch", QJsonArray {}},
	    {"switches", QJsonArray {}},
	};
}

QJsonObject optionJson(const QString& option) {
	static const QHash<QString, QVariant> defaults {
	    {"animations:enabled", 1}, {"decoration:blur:enabled", 1}, {"decoration:shadow:enabled", 1},
	    {"general:gaps_in", 4}, {"general:gaps_out", 7}, {"general:border_size", 1}, {"decoration:rounding", 18},
	    {"input:kb_layout", "us"}, {"cursor:no_warps", 0}, {"general:layout", "dwindle"}, {"misc:vfr", 1},
	};
	QJsonObject o {{"option", option}};
	auto value = keywords().contains(option) ? QVariant(keywords().value(option)) : defaults.value(option);
	auto set = keywords().contains(option);
	bool isInt = false;
	auto asInt = value.toString().toLongLong(&isInt);
	bool isFloat = false;
	auto asFloat = value.toString().toDouble(&isFloat);
	if (!value.isValid()) o["int"] = 0;
	else if (value.typeId() == QMetaType::Int || isInt) o["int"] = asInt;
	else if (isFloat) o["float"] = asFloat;
	else o["str"] = value.toString();
	o["set"] = set;
	return o;
}

QString monitorsText() {
	QString s;
	for (auto* m: HyprState::instance()->monitors.valueList()) {
		auto o = m->lastIpcObject();
		auto ws = o.value("activeWorkspace").toMap();
		s += QString("Monitor %1 (ID %2):\n\t%3x%4@60.00000 at %5x%6\n\tdescription: %7\n\tmake: \n\tmodel: %7\n\tserial: \n"
		             "\tactive workspace: %8 (%9)\n\tspecial workspace: 0 ()\n\treserved: 0 0 0 0\n\tscale: %10\n\ttransform: 0\n"
		             "\tfocused: %11\n\tdpmsStatus: 1\n\tvrr: false\n\tdisabled: false\n\n")
		         .arg(m->name()).arg(m->id()).arg(m->width()).arg(m->height()).arg(m->x()).arg(m->y())
		         .arg(m->description()).arg(ws.value("id").toInt()).arg(ws.value("name").toString())
		         .arg(m->scale(), 0, 'f', 2).arg(m->focused() ? "yes" : "no");
	}
	return s;
}

QString workspaceText(const QVariantMap& o) {
	return QString("workspace ID %1 (%2) on monitor %3:\n\tmonitorID: %4\n\twindows: %5\n\thasfullscreen: %6\n\tlastwindow: %7\n\tlastwindowtitle: %8\n\tispersistent: 1\n\n")
	    .arg(o.value("id").toInt()).arg(o.value("name").toString()).arg(o.value("monitor").toString())
	    .arg(o.value("monitorID").toInt()).arg(o.value("windows").toInt()).arg(o.value("hasfullscreen").toBool() ? 1 : 0)
	    .arg(o.value("lastwindow").toString()).arg(o.value("lastwindowtitle").toString());
}

QString clientText(const QVariantMap& o) {
	auto at = o.value("at").toList();
	auto size = o.value("size").toList();
	auto ws = o.value("workspace").toMap();
	return QString("Window %1 -> %2:\n\tmapped: 1\n\thidden: %3\n\tat: %4,%5\n\tsize: %6,%7\n\tworkspace: %8 (%9)\n\tfloating: %10\n"
	               "\tmonitor: %11\n\tclass: %12\n\ttitle: %2\n\tinitialClass: %12\n\tinitialTitle: %2\n\tpid: %13\n\txwayland: 0\n"
	               "\tpinned: %14\n\tfullscreen: %15\n\n")
	    .arg(o.value("address").toString().mid(2), o.value("title").toString())
	    .arg(o.value("hidden").toBool() ? 1 : 0)
	    .arg(at.value(0).toInt()).arg(at.value(1).toInt()).arg(size.value(0).toInt()).arg(size.value(1).toInt())
	    .arg(ws.value("id").toInt()).arg(ws.value("name").toString()).arg(o.value("floating").toBool() ? 1 : 0)
	    .arg(o.value("monitor").toInt()).arg(o.value("class").toString()).arg(o.value("pid").toInt())
	    .arg(o.value("pinned").toBool() ? 1 : 0).arg(o.value("fullscreen").toInt());
}

QPoint cursorPos() {
	if (dryRun()) {
		auto* s = QGuiApplication::primaryScreen();
		return s ? s->geometry().center() : QPoint(960, 540);
	}
	POINT p {};
	GetCursorPos(&p);
	return {p.x, p.y};
}

// One hyprctl request (tokens after global flags). Returns the exit code.
int request(Ctx& c, QStringList t, bool j) {
	if (t.isEmpty()) {
		c.eprintln("usage: hyprctl [-j] <command> [args]");
		return 1;
	}
	if (t.first().startsWith("j/")) {
		j = true;
		t.first() = t.first().mid(2);
	}
	auto cmd = t.takeFirst();
	auto* st = c.hosted ? HyprState::instance() : nullptr;

	if (cmd == "dispatch") {
		auto req = t.join(' ').trimmed();
		if (req.isEmpty()) {
			c.eprintln("dispatch: no dispatcher");
			return 1;
		}
		if (dryRun()) {
			note("hyprctl-dispatch-dry:" + req.section(' ', 0, 0), "hyprctl dispatch (dry run, not executed): " + req);
			c.println("ok");
			return 0;
		}
		if (!haveState(c)) return 1;
		auto ok = hyprland::dispatchRequest(req);
		c.println(ok ? "ok" : "Invalid dispatcher");
		return ok ? 0 : 1;
	}
	if (cmd == "keyword") {
		if (t.size() < 2) {
			c.eprintln("keyword: expected <option> <value>");
			return 1;
		}
		auto key = t.takeFirst();
		keywords().insert(key, t.join(' '));
		note("hyprctl-keyword:" + key, "hyprctl keyword " + key + " recorded (no compositor setting on Windows)");
		c.println("ok");
		return 0;
	}
	if (cmd == "reload") {
		keywords().clear();
		c.println("ok");
		return 0;
	}
	if (cmd == "version") {
		if (j) c.println(json(QJsonObject {{"branch", "qmlhost"}, {"commit", ""}, {"version", "0.52.0"}, {"dirty", false},
		                                   {"commit_message", "Desktop Studio QmlHost (Windows)"}, {"commit_date", ""},
		                                   {"tag", "v0.52.0"}, {"commits", "0"}, {"buildAquamarine", ""}, {"flags", QJsonArray {}}}));
		else c.println("Hyprland 0.52.0 (Desktop Studio QmlHost emulation on Windows)\nTag: v0.52.0");
		return 0;
	}
	if (cmd == "splash") {
		c.println("Running on Windows, courtesy of Desktop Studio.");
		return 0;
	}
	if (cmd == "cursorpos") {
		auto p = cursorPos();
		if (j) c.println(json(QJsonObject {{"x", p.x()}, {"y", p.y()}}));
		else c.println(QString("%1, %2").arg(p.x()).arg(p.y()));
		return 0;
	}
	if (cmd == "getoption") {
		if (t.isEmpty()) {
			c.eprintln("getoption: no option");
			return 1;
		}
		auto o = optionJson(t.first());
		if (j) c.println(json(o));
		else {
			if (o.contains("int")) c.println(QString("int: %1").arg(o["int"].toInteger()));
			else if (o.contains("float")) c.println(QString("float: %1").arg(o["float"].toDouble()));
			else c.println("str: " + o["str"].toString());
			c.println(QString("set: %1").arg(o["set"].toBool() ? "true" : "false"));
		}
		return 0;
	}
	if (cmd == "hyprsunset") {
		auto what = t.value(0);
		auto value = t.value(1);
		auto& slot = what == "gamma" ? sunsetGamma() : sunsetTemperature();
		if (what != "temperature" && what != "gamma" && what != "identity") {
			c.eprintln("hyprsunset: unknown request " + what);
			return 1;
		}
		if (what == "identity") {
			sunsetTemperature() = 6500;
			sunsetGamma() = 100;
			c.println("ok");
			return 0;
		}
		if (value.isEmpty()) {
			c.println(QString::number(slot));
			return 0;
		}
		slot = value.toInt();
		note("hyprsunset", "hyprctl hyprsunset: night light is not applied on Windows (value recorded)");
		c.println("ok");
		return 0;
	}
	if (cmd == "devices") {
		auto d = devicesJson();
		if (j) c.println(json(d));
		else {
			auto k = d["keyboards"].toArray().first().toObject();
			c.println("mice:\n\tMouse at 0x1:\n\t\twindows-pointer\n\nKeyboards:\n\tKeyboard at 0x2:\n\t\twindows-keyboard\n\t\t\trules: r \"\", m \"\", l \""
			          + k["layout"].toString() + "\", v \"\", o \"\"\n\t\t\tactive keymap: " + k["active_keymap"].toString() + "\n\t\t\tmain: yes\n");
		}
		return 0;
	}
	if (cmd == "binds") {
		QJsonArray arr;
		auto appendBind = [&](int modmask, const QString& key, const QString& dispatcher, const QString& arg, const QString& desc) {
			arr.append(QJsonObject {
			    {"locked", false},
			    {"mouse", false},
			    {"release", false},
			    {"repeat", false},
			    {"longPress", false},
			    {"non_consuming", false},
			    {"has_description", !desc.isEmpty()},
			    {"modmask", modmask},
			    {"submap", ""},
			    {"key", key},
			    {"keycode", 0},
			    {"catch_all", false},
			    {"description", desc},
			    {"dispatcher", dispatcher},
			    {"arg", arg},
			});
		};
		auto chordToHyprMaskKey = [](const QString& chordText, int* maskOut, QString* keyOut) {
			int mask = 0;
			auto parts = chordText.split('+', Qt::SkipEmptyParts);
			if (parts.isEmpty()) return false;
			if (chordText == "Win") {
				*maskOut = 64;
				*keyOut = "Super_L";
				return true;
			}
			if (chordText == "Win:hold") {
				*maskOut = 0;
				*keyOut = "Super_L";
				return true;
			}
			auto k = parts.takeLast();
			for (const auto& m: parts) {
				if (m.compare("Shift", Qt::CaseInsensitive) == 0) mask |= 1;
				else if (m.compare("Ctrl", Qt::CaseInsensitive) == 0) mask |= 4;
				else if (m.compare("Alt", Qt::CaseInsensitive) == 0) mask |= 8;
				else if (m.compare("Win", Qt::CaseInsensitive) == 0) mask |= 64;
			}
			*maskOut = mask;
			*keyOut = k;
			return true;
		};
		const auto eff = desktop::effectiveShortcutDefaults(desktop::runningConfigDir(), desktop::homeDir() + "/.config/hypr");
		for (auto it = eff.begin(); it != eff.end(); ++it) {
			for (const auto& ch: it.value()) {
				int mask = 0;
				QString key;
				if (!chordToHyprMaskKey(ch, &mask, &key)) continue;
				if (it.key().startsWith("ipc:")) {
					appendBind(mask, key, "exec", "qs ipc call " + it.key().mid(4), it.key().mid(4));
				} else {
					appendBind(mask, key, "global", it.key(), it.key().section(':', -1));
				}
			}
		}
		appendBind(64, "Q", "killactive", "", "Window: Close");
		appendBind(64 | 8, "Space", "togglefloating", "", "Window: Float/Tile");
		appendBind(64, "F", "fullscreen", "0", "Window: Fullscreen");
		appendBind(64, "Left", "movefocus", "l", "Window: Focus Left");
		appendBind(64, "Right", "movefocus", "r", "Window: Focus Right");
		appendBind(64, "Up", "movefocus", "u", "Window: Focus Up");
		appendBind(64, "Down", "movefocus", "d", "Window: Focus Down");
		if (j) c.println(json(arr));
		else {
			for (const auto& v: arr) {
				auto o = v.toObject();
				c.println(QString("bind\n\tmodmask: %1\n\tkey: %2\n\tdispatcher: %3\n\targ: %4\n\tdescription: %5\n")
				              .arg(o["modmask"].toInt())
				              .arg(o["key"].toString(), o["dispatcher"].toString(), o["arg"].toString(), o["description"].toString()));
			}
		}
		return 0;
	}
	if (cmd == "instances") {
		if (j) c.println(json(QJsonArray {QJsonObject {{"instance", "qmlhost"}, {"time", 0}, {"pid", static_cast<int>(GetCurrentProcessId())}, {"wl_socket", ""}}}));
		else c.println(QString("instance qmlhost:\n\ttime: 0\n\tpid: %1\n\twl socket: \n").arg(GetCurrentProcessId()));
		return 0;
	}

	// The rest reads compositor state.
	if (!haveState(c)) return 1;
	if (cmd == "monitors") {
		if (j) c.println(json(monitorsJson()));
		else c.print(monitorsText());
		return 0;
	}
	if (cmd == "workspaces") {
		if (j) c.println(json(workspacesJson()));
		else
			for (auto* w: st->workspaces.valueList()) c.print(workspaceText(w->lastIpcObject()));
		return 0;
	}
	if (cmd == "activeworkspace") {
		auto* w = st->focusedWorkspace();
		auto o = w ? w->lastIpcObject() : QVariantMap {{"id", 1}, {"name", "1"}, {"monitor", ""}, {"monitorID", 0}, {"windows", 0},
		                                                {"hasfullscreen", false}, {"lastwindow", "0x0"}, {"lastwindowtitle", ""}};
		if (j) c.println(json(obj(o)));
		else c.print(workspaceText(o));
		return 0;
	}
	if (cmd == "clients") {
		if (j) c.println(json(clientsJson()));
		else
			for (auto* t2: st->toplevels.valueList()) c.print(clientText(t2->lastIpcObject()));
		return 0;
	}
	if (cmd == "activewindow") {
		auto* t2 = st->activeToplevel();
		if (j) c.println(t2 ? json(obj(t2->lastIpcObject())) : "{}");
		else c.print(t2 ? clientText(t2->lastIpcObject()) : "Invalid\n");
		return 0;
	}
	if (cmd == "layers") {
		QJsonObject o;
		for (auto* m: st->monitors.valueList())
			o[m->name()] = QJsonObject {{"levels", QJsonObject {{"0", QJsonArray {}}, {"1", QJsonArray {}}, {"2", QJsonArray {}}, {"3", QJsonArray {}}}}};
		c.println(j ? json(o) : QString());
		return 0;
	}
	c.eprintln("unknown request: " + cmd);
	note("hyprctl-unknown:" + cmd, "hyprctl " + cmd + " is not emulated on Windows");
	return 1;
}

int hyprctl(Ctx& c) {
	bool j = false;
	QString batch;
	QStringList tokens;
	for (int i = 0; i < c.args.size(); i++) {
		const auto& a = c.args[i];
		if (a == "-j" || a == "--json") j = true;
		else if (a == "--batch") batch = c.args.mid(i + 1).join(' '), i = static_cast<int>(c.args.size());
		else if (a == "-i" || a == "--instance") i++;
		else if (a == "-r" || a == "--refresh" || a == "-q" || a == "--quiet") continue;
		else tokens.append(a);
	}
	if (!batch.isEmpty()) {
		int code = 0;
		for (auto part: batch.split(';', Qt::SkipEmptyParts)) {
			part = part.trimmed();
			if (part.isEmpty()) continue;
			auto t = part.split(' ', Qt::SkipEmptyParts);
			code = request(c, t, j) || code;
		}
		return code;
	}
	return request(c, tokens, j);
}

} // namespace

void registerHyprctl() {
	add("hyprctl", &hyprctl, Kind::Linux, "Hyprland IPC emulation: virtual desktops, windows, dispatch");
}

} // namespace qmlhost::commands
