#pragma once
// Pure decisions of LaunchFollow (launchfollow.hpp): which commands are app launches, which app
// they start, and whether a window activation answers such a launch. Self-tested with fakes.

#include <functional>

#include <qfileinfo.h>
#include <qlist.h>
#include <qprocess.h>
#include <qregularexpression.h>
#include <qset.h>
#include <qstring.h>
#include <qstringlist.h>

namespace qmlhost::desktop::launchfollow {

// The app a launch starts: exe base names and / or an AppUserModelID.
struct AppId {
	QStringList exes; // lower-case exe base names without ".exe" ("spotify")
	QString aumid;    // compared case-insensitively
	[[nodiscard]] bool valid() const { return !this->exes.isEmpty() || !this->aumid.isEmpty(); }
};

// AppsFolder parsing name, desktop entry id or exe base name -> app (invalid when unknown).
using Catalog = std::function<AppId(const QString& name)>;

// "C:\\Apps\\Spotify.exe" / "spotify" / "/usr/bin/foo" -> "spotify" / "foo".
inline QString exeBase(QString path) {
	path.replace('\\', '/');
	auto name = path.mid(path.lastIndexOf('/') + 1).toLower();
	for (const char* ext: {".exe", ".cmd", ".bat", ".lnk"}) {
		if (name.endsWith(QLatin1String(ext))) {
			name.chop(4);
			break;
		}
	}
	return name;
}

inline QString unquote(QString s) {
	s = s.trimmed();
	if (s.size() >= 2 && (s.startsWith('"') || s.startsWith('\'')) && s.endsWith(s.front())) s = s.mid(1, s.size() - 2);
	return s;
}

// xdg-open / explorer / start target: shell:AppsFolder\<parsing name> or an .exe path. Files and
// URLs are not app launches (the handler app opens them where it likes).
inline AppId fromTarget(const QString& rawTarget, const Catalog& catalog) {
	auto target = unquote(rawTarget);
	static const QString kApps = QStringLiteral("shell:AppsFolder\\");
	if (target.startsWith(kApps, Qt::CaseInsensitive)) {
		auto parsing = target.mid(kApps.size());
		if (parsing.isEmpty()) return {};
		AppId a = catalog ? catalog(parsing) : AppId {};
		// A parsing name that is not a path is the app's AUMID (packaged "Family_hash!App" or a
		// desktop app's explicit ID such as "Spotify").
		if (a.aumid.isEmpty() && !parsing.contains('\\') && !parsing.contains('/')) a.aumid = parsing;
		if (a.exes.isEmpty() && parsing.endsWith(".exe", Qt::CaseInsensitive)) a.exes = {exeBase(parsing)};
		return a;
	}
	if (target.endsWith(".exe", Qt::CaseInsensitive) || target.endsWith(".lnk", Qt::CaseInsensitive)
	    || target.endsWith(".cmd", Qt::CaseInsensitive) || target.endsWith(".bat", Qt::CaseInsensitive))
	{
		AppId a = catalog ? catalog(exeBase(target)) : AppId {};
		if (target.endsWith(".exe", Qt::CaseInsensitive) && !a.exes.contains(exeBase(target))) a.exes.prepend(exeBase(target));
		return a;
	}
	return {};
}

// The app a command line launches, or an invalid AppId when it is not an app launch.
// Recognized: xdg-open / explorer.exe / gio open <target>, gtk-launch <id>, the launch wrappers
// app2unit / uwsm app / setsid / nohup / env / runapp in front of any of these, and
// `sh|bash -c "<first simple command>"`. A plain program (["spotify"], ["C:/x/app.exe"]) counts
// only when `plainIsLaunch` (Hyprland `exec`) or behind a launch wrapper, and then only when it is
// an absolute .exe path or a catalog app; shells' background helpers (hyprctl, powershell queries)
// are never launches.
inline AppId fromCommand(const QString& program, const QStringList& args, const Catalog& catalog, bool plainIsLaunch) {
	static const QSet<QString> kWrappers {"app2unit", "uwsm", "uwsm-app", "setsid", "nohup", "env", "runapp", "exec"};
	static const QSet<QString> kShells {"sh", "bash", "zsh", "fish", "dash"};
	QStringList argv = QStringList {program} + args;
	bool wrapped = plainIsLaunch;
	for (int depth = 0; depth < 6 && !argv.isEmpty(); depth++) {
		auto first = unquote(argv.takeFirst());
		auto name = exeBase(first);
		if (kWrappers.contains(name)) {
			wrapped = true;
			if (name == "uwsm" && argv.value(0) == "app") argv.removeFirst();
			if (auto dd = argv.indexOf("--"); dd >= 0) {
				argv = argv.mid(dd + 1);
			} else {
				while (!argv.isEmpty() && (argv.first().startsWith('-') || (name == "env" && argv.first().contains('='))))
					argv.removeFirst();
			}
			continue;
		}
		if (kShells.contains(name)) {
			auto c = argv.indexOf("-c");
			if (c < 0) c = argv.indexOf("-lc");
			if (c < 0) c = argv.indexOf("-ic");
			if (c < 0 || c + 1 >= argv.size()) return {};
			// Unwrapping an explicit `sh|bash -c "..."` in QML (`execDetached(["bash", "-c", "..."])`)
			// counts as wrapped; non-GUI CLI helpers are still rejected below because they are not in Catalog.
			wrapped = true;
			// First simple command of the script.
			QStringList words;
			for (auto w: QProcess::splitCommand(argv[c + 1])) {
				if (w == ";" || w == "&&" || w == "||" || w == "|" || w == "&") break;
				bool stop = false;
				while (w.endsWith(';') || w.endsWith('&')) {
					w.chop(1);
					stop = true;
				}
				if (!w.isEmpty()) words << w;
				if (stop) break;
			}
			// Leading VAR=value assignments.
			while (!words.isEmpty() && words.first().contains('=') && !words.first().startsWith('=')) words.removeFirst();
			argv = words;
			continue;
		}
		// Background PowerShell query scripts (`powershell -Command ...`) are never interactive app launches.
		if (name == "powershell" || name == "pwsh") {
			for (const auto& a: argv) {
				if (a.compare("-Command", Qt::CaseInsensitive) == 0 || a.compare("-c", Qt::CaseInsensitive) == 0
				    || a.compare("-EncodedCommand", Qt::CaseInsensitive) == 0 || a.compare("-File", Qt::CaseInsensitive) == 0)
				{
					return {};
				}
			}
		}
		if (name == "xdg-open" || name == "explorer" || name == "start") return fromTarget(argv.value(0), catalog);
		if (name == "gio") return argv.value(0) == "open" ? fromTarget(argv.value(1), catalog) : AppId {};
		if (name == "cmd") {
			// cmd /c start "" <target>
			auto s = argv.indexOf(QRegularExpression("^start$", QRegularExpression::CaseInsensitiveOption));
			if (s < 0) return {};
			auto rest = argv.mid(s + 1);
			if (!rest.isEmpty() && unquote(rest.first()).isEmpty()) rest.removeFirst();
			return fromTarget(rest.value(0), catalog);
		}
		if (name == "gtk-launch") {
			auto id = argv.value(0);
			if (id.endsWith(".desktop")) id.chop(8);
			return catalog && !id.isEmpty() ? catalog(id) : AppId {};
		}
		if (!wrapped || name.isEmpty()) return {};
		bool absExe = QFileInfo(first).isAbsolute() && first.endsWith(".exe", Qt::CaseInsensitive);
		AppId a = catalog ? catalog(name) : AppId {};
		if (absExe && !a.exes.contains(name)) a.exes.prepend(name);
		// The catalog matched by display name only (e.g. "steam" -> a launcher of another exe):
		// accept it; it names the app the user asked for.
		return a;
	}
	return {};
}

// ---- activation decision -------------------------------------------------------------------
constexpr qint64 kIntentMs = 5000;

struct Intent {
	AppId app;
	int workspace = 0; // the user's workspace when the launch was asked for (or explicit [workspace N])
	qint64 at = 0;     // ms, same clock as `now`
	QString source;    // "launcher", "exec", "tray", ...
	bool silent = false;
	QString monitor;   // target monitor alias ("DP-1"), empty = any/unset
};

// The window that just became the foreground window.
struct WindowFacts {
	QString exe;   // lower-case exe base name of its process
	QString aumid; // window or process AppUserModelID
	int workspace = 0; // > 0 a workspace, 0 unknown, -1 pinned (every workspace)
	bool switcher = false; // Alt / Win held (Alt+Tab, Win+Tab, Win+<n> on the taskbar): the user's own switch
	QString monitor; // current monitor alias ("DP-1"), empty = unknown
};

inline bool matches(const AppId& app, const WindowFacts& w) {
	if (!w.exe.isEmpty() && app.exes.contains(w.exe)) return true;
	if (!w.aumid.isEmpty() && !app.aumid.isEmpty() && w.aumid.compare(app.aumid, Qt::CaseInsensitive) == 0) return true;
	return false;
}

enum class Action {
	None,    // not about the intent: leave it pending
	Consume, // the launch was answered (app already where the user is, or the user's own switch): forget the intent
	Pull,    // move the window to intent.workspace, switch back there and focus it
};

inline bool live(const Intent& intent, qint64 now) {
	return intent.app.valid() && intent.workspace > 0 && now >= intent.at && now - intent.at <= kIntentMs;
}

inline Action decide(const Intent& intent, qint64 now, const WindowFacts& w, int currentWorkspace) {
	if (!live(intent, now) || !matches(intent.app, w)) return Action::None;
	if (w.switcher) return Action::Consume;
	const bool wrongMonitor = !intent.monitor.isEmpty() && !w.monitor.isEmpty() && w.monitor != intent.monitor;
	if (w.workspace == -1) return wrongMonitor ? Action::Pull : Action::Consume; // pinned: visible everywhere already
	if (w.workspace == 0 && currentWorkspace == intent.workspace) return wrongMonitor ? Action::Pull : Action::None;
	if (w.workspace == intent.workspace && currentWorkspace == intent.workspace && !wrongMonitor) return Action::Consume;
	return Action::Pull;
}

// Windows of the launched app to move to the user's workspace before the app activates one, so
// Windows has no reason to switch desktops. Only hidden windows (a tray app's main window): a
// visible window on another workspace may belong to a multi-window app (a browser) that answers
// the launch with a new window, and must stay where it is (the activation check covers the rest).
struct Candidate {
	quintptr hwnd = 0;
	QString exe;
	QString aumid;
	int workspace = 0;
	bool visible = false;
};

inline QList<quintptr> prePullTargets(const AppId& app, const QList<Candidate>& windows, int currentWorkspace, int max = 8) {
	QList<quintptr> out;
	if (!app.valid() || currentWorkspace <= 0) return out;
	for (const auto& c: windows) {
		WindowFacts f {c.exe, c.aumid, c.workspace, false};
		if (!matches(app, f)) continue;
		if (c.visible && (c.workspace == currentWorkspace || c.workspace == -1)) return {}; // app is already here
	}
	for (const auto& c: windows) {
		WindowFacts f {c.exe, c.aumid, c.workspace, false};
		if (!matches(app, f) || c.visible) continue;
		if (c.workspace > 0 && c.workspace != currentWorkspace && out.size() < max) out << c.hwnd;
	}
	return out;
}

} // namespace qmlhost::desktop::launchfollow
