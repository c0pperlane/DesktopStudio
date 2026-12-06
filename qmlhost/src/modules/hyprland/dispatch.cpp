// Hyprland dispatcher emulation (Hyprland.dispatch).
//
// Classic form                               Lua form (hl.dsp.*)
//   workspace N | +1 | -1 | r+1 | e-1 | m+1      hl.dsp.focus({ workspace = N | "r+1" })
//   workspace name:foo | previous | empty
//   movetoworkspace W[,address:0x..]             hl.dsp.window.move({ workspace = W, window = "address:..", follow = true })
//   movetoworkspacesilent W[,address:0x..]       hl.dsp.window.move({ ..., follow = false })
//   focuswindow address:0x.. | class:re | title:re   hl.dsp.focus({ window = "address:.." })
//   killactive / closewindow / killwindow address:..  hl.dsp.window.close / .kill({ window = .. })
//   exec <cmd> / execr <cmd>                     hl.dsp.exec_cmd("cmd") / hl.dsp.exec("cmd")
//   fullscreen [0|1] (toggles maximize)          hl.dsp.window.fullscreen({ window = .. })
//   togglefloating [address:..] (no tiling: no-op, logged)  hl.dsp.window.float(...)
//   global appid:name (fires matching GlobalShortcuts)       hl.dsp.global("appid:name")
//   dpms off|on                                  hl.dsp.dpms({ action = "disable" | "enable" })
// While the tiling manager runs (src/wm, shell.json "tiling") it handles movefocus, movewindow,
// swapwindow, togglefloating/setfloating/settiled, fullscreen, pseudo, togglesplit, swapsplit,
// splitratio, layoutmsg, resizeactive, moveactive, centerwindow (and their hl.dsp.* forms) first.
// Everything else (special workspaces, pin, exit, ...) is logged once as unsupported.
// `exec` runs the command through the host's command resolution (Git bash `sh -c` when present,
// else cmd.exe /c) with the shim dir first on PATH.
#include <qprocess.h>
#include <qregularexpression.h>

#include <windows.h>

#include "globalshortcut.hpp"
#include "hyprland.hpp"
#include "modules/desktop/common.hpp"
#include "modules/desktop/desktopmodel.hpp"
#include "modules/desktop/launchfollow.hpp"
#include "win/process_win.hpp"

namespace qmlhost::hyprland {

using desktop::DesktopModel;

namespace {

void unsupported(const QString& what) {
	desktop::logOnce("dispatch:" + what, "Hyprland.dispatch: '" + what + "' is not supported on Windows (ignored)");
}

// Workspace target -> id (0 when unresolvable).
int resolveWorkspace(QString target) {
	auto* model = DesktopModel::instance();
	const auto& list = model->workspaces();
	target = target.trimmed();
	if (target.startsWith('"') && target.endsWith('"') && target.size() >= 2) target = target.mid(1, target.size() - 2);
	if (list.isEmpty()) return 0;
	int cur = model->currentWorkspace();
	int count = static_cast<int>(list.size());
	bool ok = false;
	auto n = target.toInt(&ok);
	if (ok && !target.startsWith('+') && !target.startsWith('-')) {
		if (n < 1 || n > 64) return 0; // ignore out-of-range workspace numbers (e.g. Lock.qml 2147483646)
		return n;
	}
	// Relative forms: +1, -1, r+1, m-1, e+1 (wrap like Hyprland's `r`/`e` within existing ones).
	QString rel = target;
	if (rel.startsWith('r') || rel.startsWith('m') || rel.startsWith('e')) rel = rel.mid(1);
	auto delta = rel.toInt(&ok);
	if (ok && (rel.startsWith('+') || rel.startsWith('-'))) {
		auto idx = (cur - 1 + delta) % count;
		if (idx < 0) idx += count;
		return idx + 1;
	}
	if (target.startsWith("name:")) {
		auto name = target.mid(5);
		for (const auto& w: list)
			if (w.name == name) return w.id;
		return 0;
	}
	if (target == "previous" || target == "previous_per_monitor") {
		static int previous = 0;
		int p = previous ? previous : cur;
		previous = cur;
		return p;
	}
	if (target == "empty" || target.startsWith("emptym") || target.startsWith("emptyn")) {
		for (const auto& w: list) {
			bool empty = true;
			for (auto h: model->windowOrder())
				if (model->window(h)->workspace == w.id) empty = false;
			if (empty) return w.id;
		}
		return 0;
	}
	return 0;
}

// "address:0x..", "class:re", "title:re", "pid:n" -> HWND (0 when none).
quintptr resolveWindow(QString spec) {
	auto* model = DesktopModel::instance();
	spec = spec.trimmed();
	if (spec.startsWith('"') && spec.endsWith('"') && spec.size() >= 2) spec = spec.mid(1, spec.size() - 2);
	if (spec.isEmpty() || spec == "activewindow") return model->activeWindow();
	if (spec.startsWith("address:")) return desktop::parseAddress(spec);
	auto matchField = [&](const QString& prefix, auto getter) -> quintptr {
		QRegularExpression re(spec.mid(prefix.size()), QRegularExpression::CaseInsensitiveOption);
		for (auto h: model->windowOrder())
			if (re.match(getter(*model->window(h))).hasMatch()) return h;
		return 0;
	};
	if (spec.startsWith("class:")) return matchField("class:", [](const desktop::WindowInfo& w) { return w.appClass; });
	if (spec.startsWith("initialclass:")) return matchField("initialclass:", [](const desktop::WindowInfo& w) { return w.appClass; });
	if (spec.startsWith("title:")) return matchField("title:", [](const desktop::WindowInfo& w) { return w.title; });
	if (spec.startsWith("initialtitle:")) return matchField("initialtitle:", [](const desktop::WindowInfo& w) { return w.title; });
	if (spec.startsWith("pid:")) {
		auto pid = spec.mid(4).toUInt();
		for (auto h: model->windowOrder())
			if (model->window(h)->pid == pid) return h;
		return 0;
	}
	if (auto h = desktop::parseAddress(spec)) return h;
	return 0;
}

bool execCommand(const QString& cmd, int targetWorkspace = 0, bool silent = false) {
	if (desktop::fakeData() || desktop::renderMode()) {
		desktop::logOnce("dispatch-exec-render", "Hyprland.dispatch exec ignored in --render mode");
		return false;
	}
	desktop::LaunchFollow::noteCommand("sh", {"-c", cmd}, "exec", true, targetWorkspace, silent);
	auto env = QProcessEnvironment::systemEnvironment();
	auto res = process::resolve("sh", {"-c", cmd}, env);
	QProcess p;
	p.setProcessEnvironment(env);
	if (res.kind == "bash") {
		p.setProgram(res.program);
		p.setArguments(res.args);
	} else {
		// No bash: cmd.exe understands the common one-liners (program + arguments).
		auto parts = QProcess::splitCommand(cmd);
		auto first = parts.value(0);
		auto direct = process::resolve(first, parts.mid(1), env);
		p.setProcessEnvironment(env);
		if (direct.kind == "exe") {
			p.setProgram(direct.program);
			p.setArguments(direct.args);
		} else {
			p.setProgram(qEnvironmentVariable("ComSpec", "cmd.exe"));
			p.setNativeArguments("/d /s /c \"" + cmd + "\"");
		}
	}
	p.setCreateProcessArgumentsModifier([](QProcess::CreateProcessArguments* a) { a->flags |= CREATE_NO_WINDOW; });
	auto ok = p.startDetached();
	if (!ok) desktop::warnOnce("exec-fail:" + cmd, "Hyprland.dispatch exec failed: " + cmd);
	return ok;
}

bool dpms(bool on) {
	if (desktop::fakeData() || desktop::renderMode()) return false;
	// SC_MONITORPOWER through DefWindowProc of a window of ours: 2 = off, -1 = on.
	auto* hwnd = GetDesktopWindow();
	if (on) {
		INPUT in {};
		in.type = INPUT_MOUSE;
		in.mi.dwFlags = MOUSEEVENTF_MOVE;
		SendInput(1, &in, sizeof(INPUT));
		return true;
	}
	return DefWindowProcW(hwnd, WM_SYSCOMMAND, SC_MONITORPOWER, 2) == 0;
}

bool focusMonitorFallback(const QString& targetIn) {
	auto* model = DesktopModel::instance();
	const auto& mons = model->monitors();
	if (mons.isEmpty()) return false;
	auto t = targetIn.trimmed();
	if (t.isEmpty()) return false;
	int curId = model->focusedMonitor();
	qsizetype curIdx = 0;
	for (qsizetype i = 0; i < mons.size(); i++) {
		if (mons[i].id == curId) {
			curIdx = i;
			break;
		}
	}
	int targetId = -1;
	if (t.compare("current", Qt::CaseInsensitive) == 0) {
		targetId = mons[curIdx].id;
	} else if (t.startsWith('+') || t.startsWith('-')) {
		bool ok = false;
		int delta = t.toInt(&ok);
		if (ok) {
			qsizetype n = mons.size();
			targetId = mons[((curIdx + delta) % n + n) % n].id;
		}
	} else {
		const auto low = t.toLower();
		int dir = -1; // 0:L, 1:R, 2:U, 3:D
		if (low == "l" || low == "left") dir = 0;
		else if (low == "r" || low == "right") dir = 1;
		else if (low == "u" || low == "up" || low == "t" || low == "top") dir = 2;
		else if (low == "d" || low == "down" || low == "b" || low == "bottom") dir = 3;
		if (dir >= 0) {
			const auto& src = mons[curIdx].physicalGeometry.isValid() ? mons[curIdx].physicalGeometry : mons[curIdx].geometry;
			long long bestDist = -1;
			for (const auto& m: mons) {
				if (m.id == mons[curIdx].id) continue;
				const auto& r = m.physicalGeometry.isValid() ? m.physicalGeometry : m.geometry;
				long long dist = -1;
				if (dir == 0 && r.center().x() < src.center().x()) dist = src.center().x() - r.center().x();
				else if (dir == 1 && r.center().x() > src.center().x()) dist = r.center().x() - src.center().x();
				else if (dir == 2 && r.center().y() < src.center().y()) dist = src.center().y() - r.center().y();
				else if (dir == 3 && r.center().y() > src.center().y()) dist = r.center().y() - src.center().y();
				if (dist >= 0 && (bestDist < 0 || dist < bestDist)) {
					bestDist = dist;
					targetId = m.id;
				}
			}
		}
		if (targetId < 0) {
			for (const auto& m: mons) {
				if (m.name.compare(t, Qt::CaseInsensitive) == 0 || m.description.compare(t, Qt::CaseInsensitive) == 0) {
					targetId = m.id;
					break;
				}
			}
		}
		if (targetId < 0) {
			bool ok = false;
			int n = t.toInt(&ok);
			if (ok) {
				for (const auto& m: mons)
					if (m.id == n) targetId = m.id;
				if (targetId < 0 && n >= 0 && n < mons.size()) targetId = mons[n].id;
			}
		}
	}
	if (targetId < 0) return false;
	model->setFocusedMonitor(targetId);
	int curWs = model->currentWorkspace();
	for (auto h: model->windowOrder()) {
		const auto* w = model->window(h);
		if (w && w->monitorId == targetId && w->workspace == curWs && !w->minimized) {
			return model->focusWindow(h);
		}
	}
	return true;
}

bool moveTo(const QString& wsSpec, const QString& windowSpec, bool follow) {
	auto* model = DesktopModel::instance();
	auto id = resolveWorkspace(wsSpec);
	auto hwnd = resolveWindow(windowSpec);
	if (!id || !hwnd) return false;
	auto ok = model->moveWindow(hwnd, id);
	if (follow) model->switchWorkspace(id);
	return ok;
}

// Minimal Lua literal table parser: { key = "v", key2 = 3, key3 = true } or a single literal.
QVariantMap luaArgs(const QString& text, QString* single) {
	QVariantMap map;
	auto t = text.trimmed();
	if (!t.startsWith('{')) {
		auto v = t;
		if (v.size() >= 2 && (v.startsWith('"') || v.startsWith('\''))) v = v.mid(1, v.size() - 2);
		if (single) *single = v;
		return map;
	}
	static const QRegularExpression pair(R"re((\w+)\s*=\s*("([^"\\]*(\\.[^"\\]*)*)"|'([^']*)'|[^,}\s]+))re");
	auto it = pair.globalMatch(t);
	while (it.hasNext()) {
		auto m = it.next();
		QString value;
		if (m.capturedStart(3) >= 0) value = m.captured(3);
		else if (m.capturedStart(5) >= 0) value = m.captured(5);
		else value = m.captured(2);
		map.insert(m.captured(1), value);
	}
	return map;
}

// Tiling dispatchers (src/wm) for the Lua form: -1 = not a tiling request / tiling off.
int tilingLua(const QString& fn, const QVariantMap& args, const QString& single) {
	auto& td = desktop::tilingDispatch();
	if (!td) return -1;
	auto dir = args.value("direction").toString();
	auto window = args.value("window").toString();
	auto withWindow = [&](const QString& a) { return window.isEmpty() ? a : (a.isEmpty() ? window : a + "," + window); };
	if (fn == "focus" && !dir.isEmpty()) return td("movefocus", dir);
	if (fn == "focus" && args.contains("monitor")) return td("focusmonitor", args.value("monitor").toString());
	if (fn == "focusmonitor") return td("focusmonitor", single.isEmpty() ? args.value("monitor").toString() : single);
	if (fn == "window.move" && !dir.isEmpty()) return td("movewindow", dir);
	if (fn == "window.move" && args.contains("monitor")) {
		auto mon = args.value("monitor").toString().trimmed();
		return td("movewindow", withWindow(mon.startsWith("mon:", Qt::CaseInsensitive) ? mon : "mon:" + mon));
	}
	if (fn == "movecurrentworkspacetomonitor" || fn == "workspace.move")
		return td("movecurrentworkspacetomonitor", single.isEmpty() ? args.value("monitor").toString() : single);
	if (fn == "swapactiveworkspaces") {
		auto a = single.isEmpty() ? (args.value("m1").toString() + " " + args.value("m2").toString()).trimmed() : single;
		return td("swapactiveworkspaces", a);
	}
	if (fn == "window.swap" && !dir.isEmpty()) return td("swapwindow", dir);
	if (fn == "window.float") {
		auto action = args.value("action", single).toString().toLower();
		if (action == "on" || action == "enable" || action == "true") return td("setfloating", window);
		if (action == "off" || action == "disable" || action == "false") return td("settiled", window);
		return td("togglefloating", window);
	}
	if (fn == "window.fullscreen") {
		auto mode = args.value("mode", single).toString().toLower();
		return td("fullscreen", mode == "maximized" || mode == "maximize" || mode == "1" ? "1" : "0");
	}
	if (fn == "window.pseudo") return td("pseudo", window);
	if (fn == "window.center") return td("centerwindow", {});
	if (fn == "window.resize" && (args.contains("x") || args.contains("y")))
		return td("resizeactive", withWindow(args.value("x", "0").toString() + " " + args.value("y", "0").toString()));
	if (fn == "window.drag" || fn == "window.resize") {
		desktop::logOnce("dispatch-mouse:" + fn, "Hyprland.dispatch: hl.dsp." + fn + " is the Win+mouse drag (handled by the tiling manager's mouse binds)");
		return 0;
	}
	if (fn.startsWith("layout")) {
		auto msg = args.value("message", args.value("msg", single)).toString();
		if (fn.contains('.')) msg = fn.mid(fn.indexOf('.') + 1) + (msg.isEmpty() ? QString() : " " + msg);
		return td("layoutmsg", msg);
	}
	if (fn == "window.toggle_split" || fn == "window.togglesplit") return td("togglesplit", {});
	return -1;
}

bool dispatchLua(const QString& fn, const QString& argText) {
	auto* model = DesktopModel::instance();
	QString single;
	auto args = luaArgs(argText, &single);
	auto window = args.value("window").toString();
	if (auto r = tilingLua(fn, args, single); r >= 0) return r == 1;
	if (fn == "focus") {
		if (args.contains("workspace")) {
			auto id = resolveWorkspace(args.value("workspace").toString());
			return id && model->switchWorkspace(id);
		}
		if (args.contains("monitor")) return focusMonitorFallback(args.value("monitor").toString());
		if (args.contains("window")) return model->focusWindow(resolveWindow(window));
		unsupported("hl.dsp.focus(" + argText + ")");
		return false;
	}
	if (fn == "focusmonitor") return focusMonitorFallback(single.isEmpty() ? args.value("monitor").toString() : single);
	if (fn == "window.move") {
		if (args.contains("workspace")) {
			auto follow = args.value("follow", "true").toString() != "false";
			return moveTo(args.value("workspace").toString(), window, follow);
		}
		unsupported("hl.dsp.window.move (position)");
		return false;
	}
	if (fn == "window.close" || fn == "window.kill") return model->closeWindow(resolveWindow(window));
	if (fn == "window.fullscreen" || fn == "window.maximize") {
		auto h = resolveWindow(window);
		const auto* info = model->window(h);
		return info && model->setMaximized(h, !info->maximized);
	}
	if (fn == "window.float") {
		desktop::logOnce("togglefloating", "Hyprland.dispatch: togglefloating has no effect on Windows (every window floats)");
		return false;
	}
	if (fn == "exec_cmd" || fn == "exec" || fn == "exec_raw") return execCommand(single.isEmpty() ? args.value("cmd").toString() : single);
	if (fn == "global") return GlobalShortcut::trigger(single);
	if (fn == "dpms") return dpms(args.value("action").toString() != "disable");
	unsupported("hl.dsp." + fn);
	return false;
}

} // namespace

bool dispatchRequest(const QString& requestIn) {
	auto request = requestIn.trimmed();
	if (request.isEmpty()) return false;
	auto* model = DesktopModel::instance();

	static const QRegularExpression lua(R"(^hl\.dsp\.([A-Za-z_.]+)\s*\((.*)\)\s*;?\s*$)", QRegularExpression::DotMatchesEverythingOption);
	if (auto m = lua.match(request); m.hasMatch()) return dispatchLua(m.captured(1), m.captured(2));

	auto space = request.indexOf(' ');
	auto name = (space < 0 ? request : request.left(space)).toLower();
	auto arg = space < 0 ? QString() : request.mid(space + 1).trimmed();

	// The tiling manager (src/wm) takes the layout dispatchers while it runs.
	if (auto& td = desktop::tilingDispatch(); td) {
		if (auto r = td(name, arg); r >= 0) return r == 1;
	}

	if (name == "workspace") {
		auto id = resolveWorkspace(arg);
		if (!id) {
			desktop::logOnce("dispatch-ws:" + arg, "Hyprland.dispatch: workspace '" + arg + "' cannot be resolved");
			return false;
		}
		return model->switchWorkspace(id);
	}
	if (name == "movetoworkspace" || name == "movetoworkspacesilent") {
		auto ws = arg.section(',', 0, 0);
		auto win = arg.contains(',') ? arg.section(',', 1) : QString();
		return moveTo(ws, win, name == "movetoworkspace");
	}
	if (name == "focuswindow") return model->focusWindow(resolveWindow(arg));
	if (name == "focusmonitor") return focusMonitorFallback(arg);
	if (name == "killactive") return model->closeWindow(model->activeWindow());
	if (name == "closewindow" || name == "killwindow") return model->closeWindow(resolveWindow(arg));
	if (name == "exec" || name == "execr") {
		// Parse Hyprland exec rules ("[workspace 2 silent; float] cmd").
		int targetWs = 0;
		bool silent = false;
		if (arg.startsWith('[')) {
			const auto closeBracket = arg.indexOf(']');
			if (closeBracket > 0) {
				const auto rulesText = arg.mid(1, closeBracket - 1);
				arg = arg.mid(closeBracket + 1).trimmed();
				for (const auto& rulePart: rulesText.split(';', Qt::SkipEmptyParts)) {
					const auto tokens = rulePart.trimmed().split(QRegularExpression("\\s+"), Qt::SkipEmptyParts);
					if (tokens.size() >= 2 && tokens[0].compare("workspace", Qt::CaseInsensitive) == 0) {
						if (tokens[1].compare("unset", Qt::CaseInsensitive) != 0) {
							targetWs = resolveWorkspace(tokens[1]);
						}
						for (qsizetype ti = 2; ti < tokens.size(); ++ti) {
							if (tokens[ti].compare("silent", Qt::CaseInsensitive) == 0) silent = true;
						}
					} else if (tokens.size() == 1 && tokens[0].compare("silent", Qt::CaseInsensitive) == 0) {
						silent = true;
					}
				}
			}
		}
		return execCommand(arg, targetWs, silent);
	}
	if (name == "fullscreen" || name == "fullscreenstate") {
		auto h = model->activeWindow();
		const auto* info = model->window(h);
		return info && model->setMaximized(h, !info->maximized);
	}
	if (name == "togglefloating" || name == "setfloating" || name == "settiled") {
		desktop::logOnce("togglefloating", "Hyprland.dispatch: togglefloating has no effect on Windows (every window floats)");
		return false;
	}
	if (name == "global") return GlobalShortcut::trigger(arg);
	if (name == "dpms") return dpms(!arg.startsWith("off"));
	unsupported(name);
	return false;
}

} // namespace qmlhost::hyprland
