#include "trayquit.hpp"

#include <vector>

#include <qdir.h>

#include <windows.h>
// windows.h first
#include <tlhelp32.h>

#include "common.hpp"

namespace qmlhost::desktop {

// ---- pure -------------------------------------------------------------------------------------
QList<TrayFallbackEntry> trayFallbackEntries(const TrayFallbackState& st) {
	using K = TrayFallbackKind;
	QList<TrayFallbackEntry> out;
	auto name = st.title.trimmed();
	if (st.readOk) {
		// The app's own entries are shown; only a pending force quit is added after them.
		if (st.quitPending && !st.protectedApp) {
			out << TrayFallbackEntry {K::Separator, {}};
			out << TrayFallbackEntry {K::ForceQuit, name.isEmpty() ? QStringLiteral("Force quit") : "Force quit " + name};
		}
		return out;
	}
	for (const auto& l: st.lines) out << TrayFallbackEntry {K::Label, l};
	if (!st.lines.isEmpty()) out << TrayFallbackEntry {K::Separator, {}};
	out << TrayFallbackEntry {K::Open, name.isEmpty() ? QStringLiteral("Open") : "Open " + name};
	if (!st.protectedApp) {
		if (st.hasWindows) out << TrayFallbackEntry {K::CloseWindow, QStringLiteral("Close window")};
		if (st.quitPending) out << TrayFallbackEntry {K::ForceQuit, name.isEmpty() ? QStringLiteral("Force quit") : "Force quit " + name};
		else out << TrayFallbackEntry {K::Quit, name.isEmpty() ? QStringLiteral("Quit") : "Quit " + name};
	}
	if (st.unreadable || st.nativeFallbackEnv) {
		out << TrayFallbackEntry {K::Separator, {}};
		out << TrayFallbackEntry {K::AppMenu, QStringLiteral("Show app's own menu")};
	}
	return out;
}

namespace {
QString normDir(QString dir) {
	dir = QDir::fromNativeSeparators(dir.trimmed()).toLower();
	while (dir.endsWith('/')) dir.chop(1);
	return dir.isEmpty() ? dir : dir + '/';
}
} // namespace

bool trayProtectedImage(const QString& exePath, const QString& windowsDir, const QStringList& ownDirs) {
	auto path = QDir::fromNativeSeparators(exePath.trimmed()).toLower();
	if (path.isEmpty()) return true; // unknown: never touched
	auto win = normDir(windowsDir);
	if (!win.isEmpty() && path.startsWith(win)) return true;
	for (const auto& d: ownDirs) {
		auto own = normDir(d);
		if (!own.isEmpty() && path.startsWith(own)) return true;
	}
	static const QStringList kNames {"explorer.exe", "csrss.exe",   "winlogon.exe", "lsass.exe",      "services.exe",
	                                 "smss.exe",     "wininit.exe", "dwm.exe",      "svchost.exe",    "sihost.exe",
	                                 "fontdrvhost.exe", "qmlhost.exe", "qmlhostcore.exe", "ds-shim.exe"};
	return kNames.contains(path.section('/', -1));
}

// ---- live -------------------------------------------------------------------------------------
namespace {

QString imagePath(DWORD pid) {
	QString out;
	if (HANDLE p = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid)) {
		wchar_t buf[MAX_PATH * 2];
		DWORD size = MAX_PATH * 2;
		if (QueryFullProcessImageNameW(p, 0, buf, &size)) out = QString::fromWCharArray(buf, static_cast<qsizetype>(size));
		CloseHandle(p);
	}
	return out;
}

quint64 creationTime(HANDLE p) {
	FILETIME c {}, e {}, k {}, u {};
	if (!GetProcessTimes(p, &c, &e, &k, &u)) return 0;
	return (static_cast<quint64>(c.dwHighDateTime) << 32) | c.dwLowDateTime;
}

QString windowsDir() {
	wchar_t buf[MAX_PATH] {};
	UINT n = GetWindowsDirectoryW(buf, MAX_PATH);
	return n > 0 && n < MAX_PATH ? QString::fromWCharArray(buf, static_cast<qsizetype>(n)) : QStringLiteral("C:\\Windows");
}

// This exe's folder, plus the install folder when it is the deploy's qt\ subfolder.
QStringList ownDirs() {
	wchar_t buf[MAX_PATH * 2] {};
	DWORD n = GetModuleFileNameW(nullptr, buf, MAX_PATH * 2);
	QStringList out;
	if (!n) return out;
	auto dir = QDir::fromNativeSeparators(QString::fromWCharArray(buf, static_cast<qsizetype>(n))).section('/', 0, -2);
	out << dir;
	if (dir.section('/', -1).compare("qt", Qt::CaseInsensitive) == 0) out << dir.section('/', 0, -2);
	return out;
}

DWORD shellPid() {
	DWORD pid = 0;
	if (HWND tray = FindWindowW(L"Shell_TrayWnd", nullptr)) GetWindowThreadProcessId(tray, &pid);
	if (!pid)
		if (HWND shell = GetShellWindow()) GetWindowThreadProcessId(shell, &pid);
	return pid;
}

bool protectedPid(DWORD pid, const QString& image) {
	if (pid <= 4 || pid == GetCurrentProcessId() || pid == shellPid()) return true;
	if (HANDLE p = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid)) {
		BOOL critical = FALSE;
		bool isCritical = IsProcessCritical(p, &critical) && critical;
		CloseHandle(p);
		if (isCritical) return true;
	} else {
		return true; // cannot even query it (elevated / system): not ours to touch
	}
	return trayProtectedImage(image, windowsDir(), ownDirs());
}

bool isAppWindow(HWND h) {
	if (!IsWindowVisible(h) || GetWindow(h, GW_OWNER)) return false;
	if (GetWindowLongPtrW(h, GWL_EXSTYLE) & WS_EX_TOOLWINDOW) return false;
	RECT r {};
	GetWindowRect(h, &r);
	return r.right - r.left > 1 && r.bottom - r.top > 1;
}

struct WindowScan {
	QList<quint32> pids;
	std::vector<HWND> visible; // app windows
	std::vector<HWND> hidden;  // hidden top-level windows (the tray owner among them)
};

BOOL CALLBACK scanWindows(HWND h, LPARAM lp) {
	auto* s = reinterpret_cast<WindowScan*>(lp);
	DWORD pid = 0;
	GetWindowThreadProcessId(h, &pid);
	if (!s->pids.contains(pid)) return TRUE;
	if (isAppWindow(h)) s->visible.push_back(h);
	else if (!IsWindowVisible(h)) s->hidden.push_back(h);
	return TRUE;
}

WindowScan scanApp(const QList<quint32>& pids) {
	WindowScan s;
	s.pids = pids;
	EnumWindows(scanWindows, reinterpret_cast<LPARAM>(&s));
	return s;
}

} // namespace

bool trayProtectedProcess(quint32 pid) { return protectedPid(pid, imagePath(pid)); }

TrayAppInfo trayAppInfo(quint32 pid) {
	TrayAppInfo info;
	if (!pid) return info;
	HANDLE p = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION | SYNCHRONIZE, FALSE, pid);
	if (!p) return info;
	info.running = WaitForSingleObject(p, 0) == WAIT_TIMEOUT;
	info.created = creationTime(p);
	CloseHandle(p);
	if (!info.running) return info;
	info.protectedApp = trayProtectedProcess(pid);
	info.visibleWindows = static_cast<int>(scanApp({pid}).visible.size());
	return info;
}

bool trayProcessAlive(quint32 pid, quint64 created) {
	if (!pid || !created) return false;
	HANDLE p = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION | SYNCHRONIZE, FALSE, pid);
	if (!p) return false;
	bool alive = WaitForSingleObject(p, 0) == WAIT_TIMEOUT && creationTime(p) == created;
	CloseHandle(p);
	return alive;
}

QList<quint32> trayAppProcesses(quint32 pid) {
	QList<quint32> out;
	auto rootImage = imagePath(pid);
	if (!pid || protectedPid(pid, rootImage)) return out;
	auto appDir = normDir(QDir::fromNativeSeparators(rootImage).section('/', 0, -2));
	auto lowerImage = QDir::fromNativeSeparators(rootImage).toLower();
	struct Proc {
		DWORD pid, parent;
	};
	std::vector<Proc> all;
	if (HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0); snap != INVALID_HANDLE_VALUE) {
		PROCESSENTRY32W e {};
		e.dwSize = sizeof(e);
		for (BOOL more = Process32FirstW(snap, &e); more; more = Process32NextW(snap, &e)) all.push_back({e.th32ProcessID, e.th32ParentProcessID});
		CloseHandle(snap);
	}
	out << pid;
	// Other processes of the same exe (multi-process apps: Electron, Chromium, CEF).
	for (const auto& p: all) {
		if (p.pid == pid || out.size() >= 128) continue;
		auto img = imagePath(p.pid);
		if (QDir::fromNativeSeparators(img).toLower() == lowerImage && !protectedPid(p.pid, img)) out << p.pid;
	}
	// Descendants whose exe sits in the app's folder (helpers; not a game a launcher started).
	for (qsizetype i = 0; i < out.size() && out.size() < 128; i++) {
		for (const auto& p: all) {
			if (p.parent != out[i] || p.pid == out[i] || out.contains(p.pid)) continue;
			auto img = imagePath(p.pid);
			if (QDir::fromNativeSeparators(img).toLower().startsWith(appDir) && !protectedPid(p.pid, img)) out << p.pid;
		}
	}
	return out;
}

int trayCloseWindows(quint32 pid) {
	auto pids = trayAppProcesses(pid);
	if (pids.isEmpty()) return 0;
	auto scan = scanApp(pids);
	for (HWND h: scan.visible) PostMessageW(h, WM_CLOSE, 0, 0);
	return static_cast<int>(scan.visible.size());
}

QString trayQuitApp(quint32 pid) {
	auto pids = trayAppProcesses(pid);
	if (pids.isEmpty()) return QStringLiteral("refused (protected or gone)");
	auto scan = scanApp(pids);
	for (HWND h: scan.visible) PostMessageW(h, WM_CLOSE, 0, 0);
	// Hidden windows (the tray owner among them) get the Restart Manager's close request, never
	// WM_CLOSE: DefWindowProc ignores both end-session messages, apps that handle them exit.
	int asked = 0;
	int agreed = 0;
	auto deadline = GetTickCount64() + 3000;
	for (HWND h: scan.hidden) {
		if (GetTickCount64() > deadline) break;
		if (!IsWindow(h)) continue;
		DWORD_PTR ok = 0;
		asked++;
		if (!SendMessageTimeoutW(h, WM_QUERYENDSESSION, 0, ENDSESSION_CLOSEAPP, SMTO_ABORTIFHUNG | SMTO_NORMAL, 500, &ok) || !ok) continue;
		agreed++;
		DWORD_PTR ignored = 0;
		SendMessageTimeoutW(h, WM_ENDSESSION, TRUE, ENDSESSION_CLOSEAPP, SMTO_ABORTIFHUNG | SMTO_NORMAL, 1000, &ignored);
	}
	return QString("%1 process(es): WM_CLOSE to %2 window(s), close request to %3 hidden window(s) (%4 agreed)")
	    .arg(pids.size())
	    .arg(scan.visible.size())
	    .arg(asked)
	    .arg(agreed);
}

QString trayForceQuit(quint32 pid, quint64 created) {
	if (!trayProcessAlive(pid, created)) return QStringLiteral("already gone");
	auto pids = trayAppProcesses(pid);
	if (pids.isEmpty()) return QStringLiteral("refused (protected)");
	int killed = 0;
	for (auto p: pids) {
		HANDLE h = OpenProcess(PROCESS_TERMINATE | PROCESS_QUERY_LIMITED_INFORMATION, FALSE, p);
		if (!h) continue;
		if (TerminateProcess(h, 1)) killed++;
		CloseHandle(h);
	}
	return QString("terminated %1 of %2 process(es)").arg(killed).arg(pids.size());
}

// ---- self-test ----------------------------------------------------------------------------------
void runTrayQuitSelfTests(const std::function<void(const QString&, bool, const QString&)>& check) {
	using K = TrayFallbackKind;
	auto kinds = [](const QList<TrayFallbackEntry>& es) {
		QStringList out;
		for (const auto& e: es) {
			switch (e.kind) {
			case K::Label: out << "L:" + e.text; break;
			case K::Separator: out << "-"; break;
			default: out << e.text; break;
			}
		}
		return out.join(" | ");
	};
	TrayFallbackState base;
	base.lines = {"Discord"};
	base.title = "Discord";
	base.hasWindows = true;

	auto pending = base; // read not done yet
	check("tray fallback while the menu is being read: Open, Close window, Quit (no app menu)",
	      kinds(trayFallbackEntries(pending)) == "L:Discord | - | Open Discord | Close window | Quit Discord", kinds(trayFallbackEntries(pending)));

	auto failed = base;
	failed.unreadable = true;
	check("tray fallback when the menu could not be read: + Show app's own menu",
	      kinds(trayFallbackEntries(failed)) == "L:Discord | - | Open Discord | Close window | Quit Discord | - | Show app's own menu",
	      kinds(trayFallbackEntries(failed)));

	auto noWindows = failed;
	noWindows.hasWindows = false;
	noWindows.quitPending = true;
	check("tray fallback after Quit (app still running, no window): Force quit replaces Quit",
	      kinds(trayFallbackEntries(noWindows)) == "L:Discord | - | Open Discord | Force quit Discord | - | Show app's own menu",
	      kinds(trayFallbackEntries(noWindows)));

	auto read = base;
	read.readOk = true;
	auto readPending = read;
	readPending.quitPending = true;
	check("tray menu read: only the app's entries (+ Force quit while a quit is pending)",
	      trayFallbackEntries(read).isEmpty() && kinds(trayFallbackEntries(readPending)) == "- | Force quit Discord",
	      kinds(trayFallbackEntries(readPending)));

	auto prot = failed;
	prot.protectedApp = true;
	prot.quitPending = true;
	auto protRead = readPending;
	protRead.protectedApp = true;
	auto protKinds = kinds(trayFallbackEntries(prot));
	check("tray fallback never offers Close / Quit / Force quit for a protected process",
	      !protKinds.contains("Quit") && !protKinds.contains("Close") && protKinds.contains("Open Discord") && trayFallbackEntries(protRead).isEmpty(),
	      protKinds);

	auto env = base;
	env.nativeFallbackEnv = true;
	check("tray fallback: QMLHOST_TRAY_NATIVE_FALLBACK=1 always offers the app's own menu",
	      kinds(trayFallbackEntries(env)).endsWith("- | Show app's own menu"), kinds(trayFallbackEntries(env)));

	auto win = QStringLiteral("C:\\Windows");
	QStringList own {"D:/DesktopStudio/bin/qt", "D:/DesktopStudio/bin"};
	bool images = trayProtectedImage("C:\\Windows\\explorer.exe", win, own) && trayProtectedImage("c:/windows/System32/svchost.exe", win, own)
	           && trayProtectedImage("", win, own) && trayProtectedImage("D:\\DesktopStudio\\bin\\Runtime.exe", win, own)
	           && trayProtectedImage("D:/DesktopStudio/bin/qt/QmlHostCore.exe", win, own)
	           && trayProtectedImage("E:\\Tools\\explorer.exe", win, own)
	           && !trayProtectedImage("C:\\Users\\u\\AppData\\Local\\Discord\\app-1.0.9\\Discord.exe", win, own)
	           && !trayProtectedImage("C:\\Windows2\\app.exe", win, own) && !trayProtectedImage("D:\\DesktopStudioOther\\a.exe", win, own);
	check("tray protected images (Windows folder, Explorer, our own folders, unknown path)", images, QString());

	auto self = static_cast<quint32>(GetCurrentProcessId());
	auto info = trayAppInfo(self);
	DWORD shell = shellPid();
	check("tray force quit never targets this process, Explorer or the System process",
	      trayProtectedProcess(self) && info.protectedApp && trayAppProcesses(self).isEmpty() && trayProtectedProcess(4)
	          && (!shell || (trayProtectedProcess(shell) && trayAppProcesses(shell).isEmpty())),
	      QString("self %1, shell %2").arg(self).arg(shell));
	check("tray quit: pid reuse guard (pid + creation time)",
	      info.running && trayProcessAlive(self, info.created) && !trayProcessAlive(self, info.created + 1) && !trayProcessAlive(0, 0),
	      QString());
}

} // namespace qmlhost::desktop
