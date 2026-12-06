// Session, process, clipboard, IPC and small POSIX tools.
//
// Linux tools (always shimmed, also inside bash): loginctl, systemctl, reboot, poweroff,
// xdg-open, pidof, pkill, killall, notify-send, wl-copy, wl-paste, cliphist, qs, matugen, jq,
// lscpu, checkupdates.
// Coreutils (direct Process calls; Git's usr\bin wins when installed): whoami, hostname, uname,
// date, cat, ls, echo, printf, mkdir, rm, touch, sleep, true, false, basename, dirname, head, wc,
// file.
//
// Power/lock/kill/open/clipboard writes are guarded: never executed under dryRun().
#include <qcryptographichash.h>
#include <qdatetime.h>
#include <qdir.h>
#include <qdiriterator.h>
#include <qfile.h>
#include <qfileinfo.h>
#include <qimage.h>
#include <qlocale.h>
#include <qset.h>
#include <qbuffer.h>
#include <qjsonarray.h>
#include <qjsondocument.h>
#include <qjsonobject.h>
#include <qmimedatabase.h>
#include <qmutex.h>
#include <qprocess.h>
#include <qregularexpression.h>
#include <qsavefile.h>
#include <qthread.h>
#include <qurl.h>

#include <windows.h>
// windows.h first
#include <knownfolders.h>
#include <powrprof.h>
#include <shellapi.h>
#include <shlobj.h>
#include <shobjidl.h>
#include <tlhelp32.h>
#include <wincrypt.h>
#ifdef small
#undef small
#endif

#include "commands.hpp"
#include "core/desktopentry.hpp"
#include "core/dshooks.hpp"
#include "core/generation.hpp"
#include "io/ipchandler.hpp"
#include "modules/desktop/launchfollow.hpp"
#include "modules/desktop/notifysend.hpp"
#include "modules/support/stubhost.hpp"
#include "win/process_win.hpp"

namespace qmlhost {
QString parseLockMode(const QJsonObject& manifest, QString* warning); // modules/support/sessionlock.hpp
} // namespace qmlhost

namespace qmlhost::commands {

namespace {

// ---- session / power -------------------------------------------------------------------------
enum class Power { Lock, Logout, PowerOff, Reboot, Suspend, Hibernate };

QString powerName(Power p) {
	switch (p) {
	case Power::Lock: return "lock";
	case Power::Logout: return "logout";
	case Power::PowerOff: return "poweroff";
	case Power::Reboot: return "reboot";
	case Power::Suspend: return "suspend";
	case Power::Hibernate: return "hibernate";
	}
	return {};
}

bool enableShutdownPrivilege() {
	HANDLE token = nullptr;
	if (!OpenProcessToken(GetCurrentProcess(), TOKEN_ADJUST_PRIVILEGES | TOKEN_QUERY, &token)) return false;
	TOKEN_PRIVILEGES tp {};
	LookupPrivilegeValueW(nullptr, SE_SHUTDOWN_NAME, &tp.Privileges[0].Luid);
	tp.PrivilegeCount = 1;
	tp.Privileges[0].Attributes = SE_PRIVILEGE_ENABLED;
	auto ok = AdjustTokenPrivileges(token, FALSE, &tp, 0, nullptr, nullptr) && GetLastError() == ERROR_SUCCESS;
	CloseHandle(token);
	return ok;
}

// The only place that acts on the session. Never reached in tests: dryRun() is true under
// --render and the self-test, and QMLHOST_NO_POWER=1 disables it too.
int powerAction(Ctx& c, Power p) {
	if (dryRun() || qEnvironmentVariable("QMLHOST_NO_POWER") == "1") {
		note("power-dry:" + powerName(p), "session action '" + powerName(p) + "' requested (dry run, not executed)");
		return 0;
	}
	note("power:" + powerName(p), "session action '" + powerName(p) + "' requested by the shell");
	BOOL ok = FALSE;
	switch (p) {
	case Power::Lock: ok = LockWorkStation(); break;
	case Power::Logout: ok = ExitWindowsEx(EWX_LOGOFF, SHTDN_REASON_MAJOR_OTHER | SHTDN_REASON_FLAG_PLANNED); break;
	case Power::PowerOff:
		enableShutdownPrivilege();
		ok = ExitWindowsEx(EWX_SHUTDOWN | EWX_POWEROFF, SHTDN_REASON_MAJOR_OTHER | SHTDN_REASON_FLAG_PLANNED);
		break;
	case Power::Reboot:
		enableShutdownPrivilege();
		ok = ExitWindowsEx(EWX_REBOOT, SHTDN_REASON_MAJOR_OTHER | SHTDN_REASON_FLAG_PLANNED);
		break;
	case Power::Suspend: ok = SetSuspendState(FALSE, FALSE, FALSE); break;
	case Power::Hibernate: ok = SetSuspendState(TRUE, FALSE, FALSE); break;
	}
	if (!ok) {
		c.eprintln("Failed to " + powerName(p) + ": " + QString::number(GetLastError()));
		return 1;
	}
	return 0;
}

QMutex gLockHandlerMutex;
std::function<bool()> gLockHandler;

// shell.json "lockMode" of the running shell (next to QMLHOST_CONFIG_DIR); "shell" by default.
QString shellLockMode() {
	auto config = qEnvironmentVariable("QMLHOST_CONFIG_DIR");
	QJsonObject manifest;
	if (!config.isEmpty()) {
		QFile f(QFileInfo(QDir::fromNativeSeparators(config)).absolutePath() + "/shell.json");
		if (f.open(QFile::ReadOnly)) manifest = QJsonDocument::fromJson(f.readAll()).object();
	}
	return qmlhost::parseLockMode(manifest, nullptr);
}

int sessionVerb(Ctx& c, const QString& verb) {
	if (c.args.contains("--firmware-setup")) {
		c.eprintln("Rebooting into firmware setup is not supported by QmlHost");
		return 1;
	}
	if (verb == "lock-session" || verb == "lock-sessions" || verb == "lock") {
		auto mode = shellLockMode();
		std::function<bool()> handler;
		{
			QMutexLocker lock(&gLockHandlerMutex);
			handler = gLockHandler;
		}
		auto route = lockRoute(c.hosted && static_cast<bool>(handler), mode);
		if (dryRun()) {
			note("power-dry:lock-" + lockRouteName(route), "session lock requested (lockMode " + mode + ", route " + lockRouteName(route) + "; dry run, not executed)");
			return 0;
		}
		if (route == LockRoute::ShellHandler) {
			if (handler()) {
				note("power:lock-shell", "session lock requested: the shell's lock screen (lockMode " + mode + ")");
				return 0;
			}
			route = lockRoute(false, mode); // the registering service is gone
		}
		if (route == LockRoute::ShellIpc) {
			// lockMode "shell": the shell's own lock screen, never LockWorkStation. caelestia's
			// IpcHandler is `lock lock`, end_4's `lock activate`.
			for (const auto* fn: {"lock", "activate"}) {
				if (!c.hosted) break;
				auto r = run("qs", {"ipc", "call", "lock", fn}, {}, true);
				if (r.code == 0) {
					note("power:lock-shell-ipc", QString("session lock requested: qs ipc call lock %1 (lockMode shell)").arg(fn));
					return 0;
				}
			}
			c.eprintln("loginctl lock-session: the shell has no lock screen to show (lockMode \"shell\"; set lockMode \"windows\" in shell.json to lock Windows instead, or press Win+L)");
			return 1;
		}
		return powerAction(c, Power::Lock);
	}
	if (verb == "terminate-user" || verb == "terminate-session" || verb == "kill-session" || verb == "kill-user")
		return powerAction(c, Power::Logout);
	if (verb == "poweroff" || verb == "halt" || verb == "shutdown") return powerAction(c, Power::PowerOff);
	if (verb == "reboot") return powerAction(c, Power::Reboot);
	if (verb == "suspend" || verb == "suspend-then-hibernate" || verb == "hybrid-sleep") return powerAction(c, Power::Suspend);
	if (verb == "hibernate") return powerAction(c, Power::Hibernate);
	return -1;
}

int loginctl(Ctx& c) {
	auto verb = c.args.value(0);
	auto r = sessionVerb(c, verb);
	if (r >= 0) return r;
	if (verb == "show-session" || verb == "session-status") {
		c.println("Type=windows\nState=active\nActive=yes");
		return 0;
	}
	c.eprintln("loginctl: '" + verb + "' is not emulated");
	return 1;
}

int systemctl(Ctx& c) {
	QStringList t;
	for (const auto& a: c.args)
		if (!a.startsWith("--") && a != "-q") t << a;
	auto verb = t.value(0);
	auto r = sessionVerb(c, verb);
	if (r >= 0) return r;
	if (verb == "is-active" || verb == "is-enabled" || verb == "is-failed") {
		c.println(verb == "is-failed" ? "inactive" : "inactive");
		return verb == "is-failed" ? 1 : 3;
	}
	if (verb == "start" || verb == "stop" || verb == "restart" || verb == "enable" || verb == "disable" || verb == "daemon-reload") {
		note("systemctl-" + verb, "systemctl " + c.args.join(' ') + ": no systemd on Windows (ignored)");
		return 0;
	}
	c.eprintln("systemctl: '" + verb + "' is not emulated");
	return 1;
}

int reboot(Ctx& c) { return powerAction(c, Power::Reboot); }
int poweroff(Ctx& c) { return powerAction(c, Power::PowerOff); }

int xdgOpen(Ctx& c) {
	auto target = c.args.value(0);
	if (target.isEmpty()) {
		c.eprintln("xdg-open: file or URL required");
		return 1;
	}
	if (target.startsWith("file://")) target = QUrl(target).toLocalFile();
	if (dryRun()) {
		note("xdg-open-dry", "xdg-open (dry run, not opened): " + target.left(200));
		return 0;
	}
	// `bash -c "xdg-open ..."` reaches this through ds-shim: an app launch opens on this desktop.
	if (c.hosted) desktop::LaunchFollow::noteCommand("xdg-open", {target}, "ds-shim");
	auto w = (QFileInfo(target).exists() ? QDir::toNativeSeparators(target) : target).toStdWString();
	auto r = reinterpret_cast<quintptr>(ShellExecuteW(nullptr, L"open", w.c_str(), nullptr, nullptr, SW_SHOWNORMAL));
	return r > 32 ? 0 : 4;
}

// ---- processes ----------------------------------------------------------------------------------
struct Proc {
	DWORD pid;
	QString exe; // lower-case base name without .exe
};

QList<Proc> processes() {
	QList<Proc> out;
	auto snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
	if (snap == INVALID_HANDLE_VALUE) return out;
	PROCESSENTRY32W e {};
	e.dwSize = sizeof(e);
	if (Process32FirstW(snap, &e)) {
		do {
			auto name = QString::fromWCharArray(e.szExeFile).toLower();
			if (name.endsWith(".exe")) name.chop(4);
			out.append({e.th32ProcessID, name});
		} while (Process32NextW(snap, &e));
	}
	CloseHandle(snap);
	return out;
}

QString normName(QString n) {
	n = n.toLower();
	if (n.endsWith(".exe")) n.chop(4);
	return n;
}

int pidof(Ctx& c) {
	QStringList names;
	for (const auto& a: c.args)
		if (!a.startsWith('-')) names << normName(a);
	QStringList pids;
	for (const auto& p: processes())
		if (names.contains(p.exe)) pids << QString::number(p.pid);
	if (pids.isEmpty()) return 1;
	c.println(pids.join(' '));
	return 0;
}

bool isProtected(const QString& exe) {
	static const QSet<QString> p {"system", "idle", "csrss", "wininit", "winlogon", "services", "lsass", "smss", "svchost",
	                              "explorer", "dwm", "fontdrvhost", "sihost", "ctfmon", "runtimebroker", "qmlhostcore",
	                              "qmlhost", "runtime", "desktopstudio", "taskmgr", "conhost", "registry", "memcompression"};
	return p.contains(exe);
}

// pkill/killall: exact image-name matches only (no -f pattern matching), never system processes.
int killByName(Ctx& c, bool patternTool) {
	QStringList names;
	bool ignoreCase = true;
	for (int i = 0; i < c.args.size(); i++) {
		const auto& a = c.args[i];
		if (a == "-f" || a == "--full") {
			note("pkill-f", "pkill -f (command-line patterns) is not supported on Windows; matching image names only");
			continue;
		}
		if (a == "-u" || a == "-U" || a == "-g" || a == "-s" || a == "--signal") {
			i++;
			continue;
		}
		if (a.startsWith('-')) continue;
		names << normName(a);
	}
	(void) ignoreCase;
	(void) patternTool;
	int matched = 0;
	for (const auto& p: processes()) {
		if (!names.contains(p.exe) || isProtected(p.exe) || p.pid == GetCurrentProcessId()) continue;
		matched++;
		if (dryRun()) {
			note("kill-dry:" + p.exe, "kill " + p.exe + " (dry run, not executed)");
			continue;
		}
		if (auto h = OpenProcess(PROCESS_TERMINATE, FALSE, p.pid)) {
			TerminateProcess(h, 1);
			CloseHandle(h);
		}
	}
	if (matched == 0 && !patternTool && !c.args.contains("-q")) {
		for (const auto& n: names) c.eprintln(n + ": no process found");
	}
	return matched > 0 ? 0 : 1;
}

int pkill(Ctx& c) { return killByName(c, true); }
int killall(Ctx& c) { return killByName(c, false); }

// ---- notifications ----------------------------------------------------------------------------
int notifySend(Ctx& c) {
	desktop::NotifySendArgs a;
	QString error;
	if (!desktop::parseNotifySend(c.args, a, &error)) {
		c.eprintln("notify-send: " + error);
		return 1;
	}
	static quint32 next = 1;
	auto id = a.replaceId ? a.replaceId : next++;
	if (dryRun()) note("notify-dry", "notify-send (dry run): " + a.summary.left(80));
	else {
		auto args = c.args;
		args.removeAll("-p");
		args.removeAll("--print-id");
		desktop::notifySendMain(args);
	}
	if (a.printId) c.println(QString::number(id));
	return 0;
}

// ---- clipboard -----------------------------------------------------------------------------------
struct ClipEntry {
	quint32 id;
	QByteArray data;
	QString mime;
};

QMutex gClipMutex;            // NOLINT
QList<ClipEntry> gHistory;    // NOLINT, newest first
quint32 gNextClipId = 1;      // NOLINT
QByteArray gDryClip;          // NOLINT
QString gDryClipMime;         // NOLINT

void remember(const QByteArray& data, const QString& mime) {
	QMutexLocker lock(&gClipMutex);
	if (!gHistory.isEmpty() && gHistory.first().data == data) return;
	gHistory.prepend({gNextClipId++, data, mime});
	while (gHistory.size() > 200) gHistory.removeLast();
}

UINT pngFormat() {
	static UINT f = RegisterClipboardFormatW(L"PNG");
	return f;
}

bool openClipboard() {
	for (int i = 0; i < 10; i++) {
		if (OpenClipboard(nullptr)) return true;
		Sleep(20);
	}
	return false;
}

bool setClipboard(const QByteArray& data, const QString& mime) {
	if (!openClipboard()) return false;
	EmptyClipboard();
	bool ok = false;
	if (mime.startsWith("image/")) {
		auto img = QImage::fromData(data);
		if (!img.isNull()) {
			QByteArray png;
			QBuffer b(&png);
			b.open(QIODevice::WriteOnly);
			img.save(&b, "PNG");
			if (auto h = GlobalAlloc(GMEM_MOVEABLE, png.size())) {
				memcpy(GlobalLock(h), png.constData(), png.size());
				GlobalUnlock(h);
				ok = SetClipboardData(pngFormat(), h) != nullptr;
			}
			// CF_DIB for apps that do not read PNG.
			auto rgb = img.convertToFormat(QImage::Format_ARGB32);
			BITMAPINFOHEADER bih {};
			bih.biSize = sizeof(bih);
			bih.biWidth = rgb.width();
			bih.biHeight = -rgb.height();
			bih.biPlanes = 1;
			bih.biBitCount = 32;
			bih.biCompression = BI_RGB;
			auto bytes = static_cast<size_t>(rgb.sizeInBytes());
			if (auto h = GlobalAlloc(GMEM_MOVEABLE, sizeof(bih) + bytes)) {
				auto* p = static_cast<char*>(GlobalLock(h));
				memcpy(p, &bih, sizeof(bih));
				memcpy(p + sizeof(bih), rgb.constBits(), bytes);
				GlobalUnlock(h);
				ok = SetClipboardData(CF_DIB, h) != nullptr || ok;
			}
		}
	} else {
		auto w = QString::fromUtf8(data).toStdWString();
		auto size = (w.size() + 1) * sizeof(wchar_t);
		if (auto h = GlobalAlloc(GMEM_MOVEABLE, size)) {
			memcpy(GlobalLock(h), w.c_str(), size);
			GlobalUnlock(h);
			ok = SetClipboardData(CF_UNICODETEXT, h) != nullptr;
		}
	}
	CloseClipboard();
	return ok;
}

bool getClipboard(QByteArray* data, QString* mime, bool wantImage) {
	if (!openClipboard()) return false;
	bool ok = false;
	if (wantImage || (!IsClipboardFormatAvailable(CF_UNICODETEXT) && (IsClipboardFormatAvailable(pngFormat()) || IsClipboardFormatAvailable(CF_DIB)))) {
		if (auto h = GetClipboardData(pngFormat())) {
			auto* p = static_cast<const char*>(GlobalLock(h));
			*data = QByteArray(p, static_cast<qsizetype>(GlobalSize(h)));
			GlobalUnlock(h);
			*mime = "image/png";
			ok = true;
		} else if (auto hd = GetClipboardData(CF_DIB)) {
			auto* bih = static_cast<const BITMAPINFOHEADER*>(GlobalLock(hd));
			if (bih && bih->biBitCount == 32) {
				auto height = std::abs(bih->biHeight);
				QImage img(reinterpret_cast<const uchar*>(bih) + bih->biSize, bih->biWidth, height, bih->biWidth * 4, QImage::Format_RGB32);
				img = bih->biHeight > 0 ? img.mirrored() : img.copy();
				QBuffer b(data);
				b.open(QIODevice::WriteOnly);
				img.save(&b, "PNG");
				*mime = "image/png";
				ok = true;
			}
			GlobalUnlock(hd);
		}
	} else if (auto h = GetClipboardData(CF_UNICODETEXT)) {
		auto* p = static_cast<const wchar_t*>(GlobalLock(h));
		*data = QString::fromWCharArray(p).toUtf8();
		GlobalUnlock(h);
		*mime = "text/plain;charset=utf-8";
		ok = true;
	}
	CloseClipboard();
	return ok;
}

int wlCopy(Ctx& c) {
	QString mime;
	bool trim = false;
	QStringList text;
	bool clear = false;
	for (int i = 0; i < c.args.size(); i++) {
		const auto& a = c.args[i];
		if (a == "-t" || a == "--type") mime = c.args.value(++i);
		else if (a.startsWith("--type=")) mime = a.mid(7);
		else if (a == "-n" || a == "--trim-newline") trim = true;
		else if (a == "-c" || a == "--clear") clear = true;
		else if (a.startsWith('-')) continue;
		else text << a;
	}
	QByteArray data = text.isEmpty() ? c.input : text.join(' ').toUtf8();
	if (trim && data.endsWith('\n')) data.chop(1);
	if (mime.isEmpty()) {
		auto detected = QMimeDatabase().mimeTypeForData(data).name();
		mime = detected.startsWith("image/") ? detected : "text/plain;charset=utf-8";
	}
	if (clear) data.clear();
	remember(data, mime);
	if (dryRun()) {
		QMutexLocker lock(&gClipMutex);
		gDryClip = data;
		gDryClipMime = mime;
		return 0;
	}
	return setClipboard(data, mime) ? 0 : 1;
}

int wlPaste(Ctx& c) {
	bool noNewline = c.has("-n") || c.has("--no-newline");
	auto t = c.args.indexOf("-t") >= 0 ? c.args.value(c.args.indexOf("-t") + 1) : (c.args.indexOf("--type") >= 0 ? c.args.value(c.args.indexOf("--type") + 1) : QString());
	QByteArray data;
	QString mime;
	if (dryRun()) {
		QMutexLocker lock(&gClipMutex);
		data = gDryClip;
		mime = gDryClipMime.isEmpty() ? "text/plain;charset=utf-8" : gDryClipMime;
	} else if (!getClipboard(&data, &mime, t.startsWith("image"))) {
		c.eprintln("Nothing is copied");
		return 1;
	}
	if (c.has("-l") || c.has("--list-types")) {
		c.println(mime.startsWith("image/") ? "image/png" : "text/plain;charset=utf-8\ntext/plain\nUTF8_STRING\nTEXT\nSTRING");
		return 0;
	}
	if (data.isEmpty()) {
		c.eprintln("Nothing is copied");
		return 1;
	}
	c.out += data;
	if (!noNewline && !mime.startsWith("image/")) c.out += '\n';
	return 0;
}

QString preview(const ClipEntry& e) {
	if (e.mime.startsWith("image/")) {
		auto img = QImage::fromData(e.data);
		return QString("[[ binary data %1 KiB %2 %3x%4 ]]").arg(e.data.size() / 1024).arg(e.mime.section('/', 1)).arg(img.width()).arg(img.height());
	}
	auto s = QString::fromUtf8(e.data).simplified();
	return s.left(100);
}

int cliphist(Ctx& c) {
	auto verb = c.args.value(0);
	auto seed = [] {
		static bool seeded = false;
		if (seeded) return;
		seeded = true;
		if (stubConfig().fakeData) {
			remember("https://github.com/end-4/dots-hyprland", "text/plain");
			remember("Desktop Studio QmlHost", "text/plain");
		} else if (!dryRun()) {
			QByteArray d;
			QString m;
			if (getClipboard(&d, &m, false) && !d.isEmpty()) remember(d, m);
		}
	};
	seed();
	auto idOf = [](const QString& line) { return line.section('\t', 0, 0).trimmed().toUInt(); };
	if (verb == "list") {
		QMutexLocker lock(&gClipMutex);
		for (const auto& e: gHistory) c.println(QString("%1\t%2").arg(e.id).arg(preview(e)));
		return 0;
	}
	if (verb == "store") {
		remember(c.input, QMimeDatabase().mimeTypeForData(c.input).name());
		return 0;
	}
	if (verb == "decode" || verb == "delete") {
		auto key = c.args.size() > 1 ? c.args[1] : QString::fromUtf8(c.input).section('\n', 0, 0);
		auto id = idOf(key);
		QMutexLocker lock(&gClipMutex);
		for (int i = 0; i < gHistory.size(); i++) {
			if (gHistory[i].id != id) continue;
			if (verb == "decode") c.out += gHistory[i].data;
			else gHistory.removeAt(i);
			return 0;
		}
		c.eprintln("cliphist: entry not found");
		return 1;
	}
	if (verb == "wipe") {
		QMutexLocker lock(&gClipMutex);
		gHistory.clear();
		return 0;
	}
	c.eprintln("usage: cliphist list|decode|delete|wipe|store");
	return 1;
}

// ---- qs (Quickshell CLI) ------------------------------------------------------------------------
QStringList splitWords(const QStringList& in) { return in; }

int qsCli(Ctx& c) {
	QStringList t;
	for (int i = 0; i < c.args.size(); i++) {
		const auto& a = c.args[i];
		if (a == "-p" || a == "--path" || a == "-c" || a == "--config" || a == "-i" || a == "--id" || a == "--pid" || a == "-m" || a == "--manifest") {
			auto value = c.args.value(++i);
			if ((a == "-p" || a == "--path") && value.endsWith(".qml", Qt::CaseInsensitive) && !c.args.mid(i + 1).contains("ipc")) {
				auto home = QDir::fromNativeSeparators(qEnvironmentVariable("HOME"));
				if (value.startsWith("~/") && !home.isEmpty()) value = home + value.mid(1);
				if (!home.isEmpty()) {
					value.replace("${HOME}", home);
					value.replace("$HOME", home);
				}
				if (QFileInfo(value).isRelative()) {
					auto cfg = QDir::fromNativeSeparators(qEnvironmentVariable("QMLHOST_CONFIG_DIR"));
					if (!cfg.isEmpty() && QFileInfo(QDir(cfg).filePath(value)).isFile()) value = QDir(cfg).filePath(value);
					else if (!c.cwd.isEmpty()) value = QDir(c.cwd).filePath(value);
				}
				if (dryRun()) {
					note("qs-p-dry:" + QFileInfo(value).fileName(), "qs -p " + value + " (dry run, not started)");
					return 0;
				}
				if (!QFileInfo(value).isFile()) {
					c.eprintln("qs -p: file not found: " + QDir::toNativeSeparators(value));
					return 1;
				}
				QProcess p;
				auto env = QProcessEnvironment::systemEnvironment();
				if (c.hosted && !shimPipeName().isEmpty()) env.insert("QMLHOST_SHIM_PIPE", shimPipeName());
				p.setProcessEnvironment(env);
				p.setProgram(coreExe());
				QStringList appArgs {"--app", QDir::toNativeSeparators(QFileInfo(value).absoluteFilePath())};
				if (c.hosted) appArgs << "--parent" << QString::number(GetCurrentProcessId());
				if (!p.startDetached()) {
					c.eprintln("qs -p: could not start QmlHostCore --app for " + value);
					return 1;
				}
				return 0;
			}
		} else if (a == "-n" || a == "--newest" || a == "-d" || a == "--daemonize" || a == "--no-duplicate") continue;
		else t << a;
	}
	if (t.value(0) == "--version" || t.value(0) == "-V") {
		c.println("quickshell 0.3.2 (Desktop Studio QmlHost)");
		return 0;
	}
	if (t.value(0) != "ipc") {
		note("qs-" + t.value(0), "qs " + t.join(' ') + " is not emulated");
		return t.isEmpty() ? 0 : 1;
	}
	if (!c.hosted) {
		c.eprintln("No running instances of the shell (QmlHost is not running)");
		return 1;
	}
	auto* generation = EngineGeneration::currentGeneration();
	if (!generation) {
		c.eprintln("No running generation");
		return 1;
	}
	auto* registry = qs::io::ipc::IpcHandlerRegistry::forGeneration(generation);
	auto sub = t.value(1);
	if (sub == "show") {
		c.println("(target listing is not available in QmlHost; use the config's IpcHandler targets)");
		return 0;
	}
	if (sub != "call") {
		c.eprintln("qs ipc: only `call` and `show` are supported");
		return 1;
	}
	auto target = t.value(2);
	auto fn = t.value(3);
	auto args = t.mid(4);
	auto* handler = registry->findHandler(target);
	if (!handler) {
		c.eprintln("Target not found: " + target);
		return 1;
	}
	auto* func = handler->findFunction(fn);
	if (!func) {
		c.eprintln("Function not found: " + target + "." + fn);
		return 1;
	}
	if (func->argumentTypes.length() != args.length()) {
		c.eprintln(QString("Function %1.%2 takes %3 arguments, got %4").arg(target, fn).arg(func->argumentTypes.length()).arg(args.length()));
		return 1;
	}
	auto storage = qs::io::ipc::IpcCallStorage(*func);
	for (int i = 0; i < args.length(); i++) {
		if (!storage.setArgumentStr(static_cast<size_t>(i), args[i])) {
			c.eprintln(QString("Could not parse argument %1").arg(i + 1));
			return 1;
		}
	}
	func->invoke(handler, storage);
	if (!func->returnType.isVoid()) c.println(storage.getReturnStr());
	return 0;
}

// ---- matugen (subset) ---------------------------------------------------------------------------
// `matugen image <file> [-m dark|light] [-t scheme-*] [--json hex] [--dry-run]` and
// `matugen color hex <#rrggbb> ...`: derives the source colour (image: chroma-weighted average)
// and prints an approximate Material 3 scheme as JSON (--json). Template rendering is not done.
QColor sourceColor(const QImage& img) {
	auto small = img.scaled(64, 64, Qt::IgnoreAspectRatio, Qt::SmoothTransformation).convertToFormat(QImage::Format_RGB32);
	double r = 0, g = 0, b = 0, w = 0;
	for (int y = 0; y < small.height(); y++)
		for (int x = 0; x < small.width(); x++) {
			auto c = QColor(small.pixel(x, y));
			auto weight = 0.05 + c.hsvSaturationF() * c.valueF();
			r += c.redF() * weight;
			g += c.greenF() * weight;
			b += c.blueF() * weight;
			w += weight;
		}
	return w > 0 ? QColor::fromRgbF(static_cast<float>(r / w), static_cast<float>(g / w), static_cast<float>(b / w)) : QColor("#6750a4");
}

QString tone(const QColor& base, double lightness, double chromaScale) {
	auto h = base.hslHueF();
	auto s = std::min(1.0, base.hslSaturationF() * chromaScale);
	return QColor::fromHslF(h < 0 ? 0 : h, static_cast<float>(s), static_cast<float>(lightness)).name();
}

QJsonObject scheme(const QColor& src, bool dark) {
	auto sec = QColor::fromHslF(src.hslHueF(), static_cast<float>(src.hslSaturationF() * 0.35), 0.5F);
	auto ter = QColor::fromHslF(std::fmod(std::max(0.0F, src.hslHueF()) + 60.0F / 360.0F, 1.0F), static_cast<float>(src.hslSaturationF() * 0.5), 0.5F);
	auto L = [dark](double d, double l) { return dark ? d : l; };
	QJsonObject o;
	auto put = [&](const char* k, const QColor& c, double d, double l, double chroma = 1.0) { o[k] = tone(c, L(d, l), chroma); };
	put("primary", src, 0.80, 0.40);
	put("on_primary", src, 0.20, 1.0);
	put("primary_container", src, 0.30, 0.90);
	put("on_primary_container", src, 0.90, 0.10);
	put("secondary", sec, 0.80, 0.40);
	put("on_secondary", sec, 0.20, 1.0);
	put("secondary_container", sec, 0.30, 0.90);
	put("on_secondary_container", sec, 0.90, 0.10);
	put("tertiary", ter, 0.80, 0.40);
	put("on_tertiary", ter, 0.20, 1.0);
	put("tertiary_container", ter, 0.30, 0.90);
	put("on_tertiary_container", ter, 0.90, 0.10);
	o["error"] = dark ? "#ffb4ab" : "#ba1a1a";
	o["on_error"] = dark ? "#690005" : "#ffffff";
	o["error_container"] = dark ? "#93000a" : "#ffdad6";
	o["on_error_container"] = dark ? "#ffdad6" : "#410002";
	put("background", src, 0.07, 0.98, 0.15);
	put("on_background", src, 0.90, 0.10, 0.1);
	put("surface", src, 0.07, 0.98, 0.15);
	put("on_surface", src, 0.90, 0.10, 0.1);
	put("surface_variant", src, 0.28, 0.90, 0.2);
	put("on_surface_variant", src, 0.80, 0.30, 0.2);
	put("surface_dim", src, 0.07, 0.87, 0.15);
	put("surface_bright", src, 0.24, 0.98, 0.15);
	put("surface_container_lowest", src, 0.04, 1.0, 0.15);
	put("surface_container_low", src, 0.10, 0.96, 0.15);
	put("surface_container", src, 0.12, 0.94, 0.15);
	put("surface_container_high", src, 0.17, 0.92, 0.15);
	put("surface_container_highest", src, 0.22, 0.90, 0.15);
	put("outline", src, 0.58, 0.48, 0.15);
	put("outline_variant", src, 0.30, 0.80, 0.15);
	put("inverse_surface", src, 0.90, 0.20, 0.1);
	put("inverse_on_surface", src, 0.20, 0.95, 0.1);
	put("inverse_primary", src, 0.40, 0.80);
	o["shadow"] = "#000000";
	o["scrim"] = "#000000";
	o["source_color"] = src.name();
	return o;
}

int matugen(Ctx& c) {
	bool dark = true;
	bool json = false;
	bool matDryRun = false;
	QStringList pos;
	for (int i = 0; i < c.args.size(); i++) {
		const auto& a = c.args[i];
		if (a == "-m" || a == "--mode") {
			if (c.args.value(++i) == "light") dark = false;
		} else if (a == "--json" || a == "-j") {
			json = true;
			if (i + 1 < c.args.size() && (c.args[i + 1] == "hex" || c.args[i + 1] == "rgb" || c.args[i + 1] == "rgba" || c.args[i + 1] == " stripped")) ++i;
		} else if (a == "-t" || a == "--type" || a == "--source-color-index" || a == "-c" || a == "--config" || a == "--prefer" || a == "--fallback-color") {
			++i;
		} else if (a == "--dry-run") {
			matDryRun = true;
		} else if (a.startsWith('-')) {
			continue;
		} else {
			pos << a;
		}
	}
	const auto kind = pos.value(0);
	QColor src;
	QString imagePath;
	if (kind == "image") {
		imagePath = pos.value(1);
		if (imagePath.startsWith("file://")) imagePath = QUrl(imagePath).toLocalFile();
		QImage img(imagePath);
		if (img.isNull()) {
			c.eprintln("matugen: could not read image " + imagePath);
			return 1;
		}
		src = sourceColor(img);
	} else if (kind == "color") {
		auto hexArg = pos.value(1).compare("hex", Qt::CaseInsensitive) == 0 ? pos.value(2) : pos.value(1);
		src = QColor(hexArg.startsWith('#') ? hexArg : "#" + hexArg);
		if (!src.isValid()) {
			c.eprintln("matugen: bad colour " + hexArg);
			return 1;
		}
	} else {
		c.eprintln("matugen (QmlHost subset): matugen [flags] image <file> | matugen [flags] color hex <#rrggbb>");
		return 1;
	}
	const auto activeScheme = scheme(src, dark);
	if (!matDryRun) {
		auto stateBase = qEnvironmentVariable("XDG_STATE_HOME");
		if (stateBase.isEmpty() && qEnvironmentVariableIsSet("HOME")) stateBase = qEnvironmentVariable("HOME") + "/.local/state";
		if (!stateBase.isEmpty()) {
			const auto colorsPath = QDir::fromNativeSeparators(stateBase) + "/quickshell/user/generated/colors.json";
			QDir().mkpath(QFileInfo(colorsPath).absolutePath());
			QSaveFile sf(colorsPath);
			if (sf.open(QFile::WriteOnly)) {
				sf.write(QJsonDocument(activeScheme).toJson(QJsonDocument::Indented));
				sf.commit();
			}
		}
		if (kind == "image" && !dryRun() && QFileInfo(imagePath).isFile()) {
			auto cfgDir = QDir::fromNativeSeparators(qEnvironmentVariable("QMLHOST_CONFIG_DIR"));
			auto absImg = QDir::fromNativeSeparators(QFileInfo(imagePath).absoluteFilePath());
			if (cfgDir.isEmpty() || !absImg.startsWith(QDir::cleanPath(cfgDir) + "/", Qt::CaseInsensitive)) {
				auto wpath = QDir::toNativeSeparators(absImg).toStdWString();
				SystemParametersInfoW(SPI_SETDESKWALLPAPER, 0, wpath.data(), SPIF_UPDATEINIFILE | SPIF_SENDCHANGE);
			}
		}
	}
	if (json) {
		c.println(QString::fromUtf8(QJsonDocument(QJsonObject {
		    {"colors", QJsonObject {{"dark", scheme(src, true)}, {"light", scheme(src, false)}}},
		    {"mode", dark ? "dark" : "light"},
		}).toJson(QJsonDocument::Indented)).trimmed());
	}
	return 0;
}

// ---- jq (subset) --------------------------------------------------------------------------------
// Paths (.a.b, .[n], .["k"], .[], ..?), pipes, commas, [..] and {k: ..} construction, literals,
// comparisons, and/or/not, and: length keys values add max min first last sort unique reverse
// map(f) select(f) has(k) tostring tonumber type join(s) ascii_downcase ascii_upcase floor
// split(s) test(re) empty. Flags: -r -j -c -e -n -s --arg n v.
class Jq {
public:
	Jq(QString src, QHash<QString, QJsonValue> vars): s(std::move(src)), vars(std::move(vars)) {}
	QString error;

	QList<QJsonValue> run(const QJsonValue& input) {
		this->p = 0;
		auto r = this->pipe(QList<QJsonValue> {input});
		this->ws();
		if (this->p < this->s.size() && this->error.isEmpty()) this->error = "syntax error near: " + this->s.mid(this->p, 20);
		return r;
	}

private:
	QString s;
	QHash<QString, QJsonValue> vars;
	qsizetype p = 0;

	void ws() {
		while (this->p < this->s.size() && this->s[this->p].isSpace()) this->p++;
	}
	bool eat(const QString& tok) {
		this->ws();
		if (this->s.mid(this->p, tok.size()) == tok) {
			this->p += tok.size();
			return true;
		}
		return false;
	}
	bool peek(const QString& tok) {
		this->ws();
		return this->s.mid(this->p, tok.size()) == tok;
	}

	// Each level evaluates its sub-expression for every input; streams are lists of values.
	using Stream = QList<QJsonValue>;

	Stream pipe(const Stream& in) {
		auto start = this->p;
		Stream cur = this->comma(in);
		while (this->peek("|") && !this->peek("|=") && !this->peek("||")) {
			this->p++;
			cur = this->comma(cur);
		}
		(void) start;
		return cur;
	}

	Stream comma(const Stream& in) {
		// Parse once per input so that `a, b` keeps per-input ordering.
		auto save = this->p;
		Stream out;
		qsizetype end = save;
		if (in.isEmpty()) {
			// still need to consume the syntax
			this->p = save;
			this->assignExpr(Stream {});
			while (this->eat(",")) this->assignExpr(Stream {});
			return out;
		}
		for (const auto& v: in) {
			this->p = save;
			out += this->assignExpr(Stream {v});
			while (this->eat(",")) out += this->assignExpr(Stream {v});
			end = this->p;
		}
		this->p = end;
		return out;
	}

	struct PathSeg {
		bool isIndex = false;
		int index = 0;
		QString key;
	};

	static bool parseLhsPath(const QString& raw, QList<PathSeg>& segs) {
		auto t = raw.trimmed();
		if (t == ".") return true;
		if (!t.startsWith('.')) return false;
		qsizetype i = 0;
		while (i < t.size()) {
			while (i < t.size() && t[i].isSpace()) ++i;
			if (i >= t.size()) break;
			if (t[i] == '.') {
				++i;
				while (i < t.size() && t[i].isSpace()) ++i;
				if (i >= t.size()) break;
				if (t[i] == '[') continue;
				if (t[i] == '"') {
					++i;
					QString k;
					while (i < t.size() && t[i] != '"') {
						if (t[i] == '\\' && i + 1 < t.size()) ++i;
						k += t[i++];
					}
					if (i < t.size() && t[i] == '"') ++i;
					segs.append({false, 0, k});
				} else {
					QString k;
					while (i < t.size() && (t[i].isLetterOrNumber() || t[i] == '_' || t[i] == '-')) k += t[i++];
					if (k.isEmpty()) return false;
					segs.append({false, 0, k});
				}
			} else if (t[i] == '[') {
				++i;
				while (i < t.size() && t[i].isSpace()) ++i;
				if (i < t.size() && t[i] == '"') {
					++i;
					QString k;
					while (i < t.size() && t[i] != '"') {
						if (t[i] == '\\' && i + 1 < t.size()) ++i;
						k += t[i++];
					}
					if (i < t.size() && t[i] == '"') ++i;
					while (i < t.size() && t[i] != ']') ++i;
					if (i < t.size() && t[i] == ']') ++i;
					segs.append({false, 0, k});
				} else {
					QString num;
					while (i < t.size() && t[i] != ']') num += t[i++];
					if (i < t.size() && t[i] == ']') ++i;
					bool ok = false;
					int idx = num.trimmed().toInt(&ok);
					if (!ok) return false;
					segs.append({true, idx, {}});
				}
			} else {
				return false;
			}
		}
		return true;
	}

	static QJsonValue getAtPath(const QJsonValue& cur, const QList<PathSeg>& segs, int depth) {
		if (depth >= segs.size()) return cur;
		const auto& seg = segs[depth];
		if (seg.isIndex) {
			auto arr = cur.toArray();
			int idx = seg.index < 0 ? static_cast<int>(arr.size()) + seg.index : seg.index;
			return (idx >= 0 && idx < arr.size()) ? getAtPath(arr[idx], segs, depth + 1) : QJsonValue();
		}
		return getAtPath(cur.toObject().value(seg.key), segs, depth + 1);
	}

	static QJsonValue setAtPath(const QJsonValue& cur, const QList<PathSeg>& segs, int depth, const QJsonValue& val) {
		if (depth >= segs.size()) return val;
		const auto& seg = segs[depth];
		if (seg.isIndex) {
			auto arr = cur.toArray();
			int idx = seg.index < 0 ? static_cast<int>(arr.size()) + seg.index : seg.index;
			if (idx >= 0) {
				while (arr.size() <= idx) arr.append(QJsonValue());
				arr[idx] = setAtPath(arr[idx], segs, depth + 1, val);
			}
			return arr;
		}
		auto obj = cur.isObject() ? cur.toObject() : QJsonObject();
		obj.insert(seg.key, setAtPath(obj.value(seg.key), segs, depth + 1, val));
		return obj;
	}

	Stream assignExpr(const Stream& in) {
		this->ws();
		const qsizetype start = this->p;
		int depth = 0;
		bool inStr = false;
		qsizetype opPos = -1;
		bool isUpdate = false;
		for (qsizetype i = start; i < this->s.size(); ++i) {
			const QChar ch = this->s[i];
			if (inStr) {
				if (ch == '\\') ++i;
				else if (ch == '"') inStr = false;
				continue;
			}
			if (ch == '"') {
				inStr = true;
				continue;
			}
			if (ch == '(' || ch == '[' || ch == '{') {
				++depth;
				continue;
			}
			if (ch == ')' || ch == ']' || ch == '}') {
				if (depth == 0) break;
				--depth;
				continue;
			}
			if (depth > 0) continue;
			if (ch == ',') break;
			if (ch == '|') {
				if (i + 1 < this->s.size() && this->s[i + 1] == '=') {
					opPos = i;
					isUpdate = true;
				}
				break;
			}
			if (ch == '=') {
				const QChar prev = i > start ? this->s[i - 1] : QChar();
				const QChar next = i + 1 < this->s.size() ? this->s[i + 1] : QChar();
				if (prev != '=' && prev != '!' && prev != '<' && prev != '>' && next != '=') {
					opPos = i;
					isUpdate = false;
					break;
				}
			}
		}
		if (opPos < 0) return this->alt(in);
		QList<PathSeg> segs;
		if (!parseLhsPath(this->s.mid(start, opPos - start), segs)) return this->alt(in);
		const qsizetype rhsStart = opPos + (isUpdate ? 2 : 1);
		if (in.isEmpty()) {
			this->p = rhsStart;
			this->alt(Stream {});
			return {};
		}
		Stream out;
		qsizetype endPos = rhsStart;
		for (const auto& v: in) {
			this->p = rhsStart;
			const auto evalIn = isUpdate ? getAtPath(v, segs, 0) : v;
			const auto rhsStream = this->alt(Stream {evalIn});
			const QJsonValue rhsVal = rhsStream.isEmpty() ? QJsonValue() : rhsStream.first();
			out << setAtPath(v, segs, 0, rhsVal);
			endPos = this->p;
		}
		this->p = endPos;
		return out;
	}

	Stream alt(const Stream& in) {
		auto r = this->orExpr(in);
		while (this->eat("//")) {
			auto rhs = this->orExpr(in);
			Stream keep;
			for (const auto& v: r)
				if (!v.isNull() && !(v.isBool() && !v.toBool())) keep << v;
			r = keep.isEmpty() ? rhs : keep;
		}
		return r;
	}

	static bool truthy(const QJsonValue& v) { return !(v.isNull() || v.isUndefined() || (v.isBool() && !v.toBool())); }

	Stream orExpr(const Stream& in) {
		auto l = this->andExpr(in);
		while (this->eatWord("or")) {
			auto r = this->andExpr(in);
			Stream out;
			for (int i = 0; i < l.size(); i++) out << QJsonValue(truthy(l[i]) || (i < r.size() && truthy(r[i])));
			l = out;
		}
		return l;
	}
	Stream andExpr(const Stream& in) {
		auto l = this->cmp(in);
		while (this->eatWord("and")) {
			auto r = this->cmp(in);
			Stream out;
			for (int i = 0; i < l.size(); i++) out << QJsonValue(truthy(l[i]) && (i < r.size() && truthy(r[i])));
			l = out;
		}
		return l;
	}
	bool eatWord(const QString& w) {
		this->ws();
		if (this->s.mid(this->p, w.size()) == w && (this->p + w.size() >= this->s.size() || !this->s[this->p + w.size()].isLetterOrNumber())) {
			this->p += w.size();
			return true;
		}
		return false;
	}

	static int compare(const QJsonValue& a, const QJsonValue& b) {
		auto rank = [](const QJsonValue& v) {
			switch (v.type()) {
			case QJsonValue::Null: return 0;
			case QJsonValue::Bool: return 1;
			case QJsonValue::Double: return 2;
			case QJsonValue::String: return 3;
			case QJsonValue::Array: return 4;
			default: return 5;
			}
		};
		if (rank(a) != rank(b)) return rank(a) < rank(b) ? -1 : 1;
		if (a.isDouble()) return a.toDouble() < b.toDouble() ? -1 : (a.toDouble() > b.toDouble() ? 1 : 0);
		if (a.isString()) return QString::compare(a.toString(), b.toString());
		if (a.isBool()) return a.toBool() == b.toBool() ? 0 : (a.toBool() ? 1 : -1);
		return a == b ? 0 : 1;
	}

	Stream cmp(const Stream& in) {
		auto l = this->additive(in);
		for (const char* op: {"==", "!=", "<=", ">=", "<", ">"}) {
			if (this->eat(op)) {
				auto r = this->additive(in);
				Stream out;
				for (int i = 0; i < l.size() && i < r.size(); i++) {
					auto c = compare(l[i], r[i]);
					QString o = op;
					bool v = o == "==" ? c == 0 : o == "!=" ? c != 0 : o == "<=" ? c <= 0 : o == ">=" ? c >= 0 : o == "<" ? c < 0 : c > 0;
					out << QJsonValue(v);
				}
				return out;
			}
		}
		return l;
	}

	Stream additive(const Stream& in) {
		auto l = this->multiplicative(in);
		for (;;) {
			bool plus = false;
			this->ws();
			if (this->peek("+")) plus = true;
			else if (!(this->peek("-") && !this->peek("->"))) break;
			this->p++;
			auto r = this->multiplicative(in);
			Stream out;
			for (int i = 0; i < l.size() && i < r.size(); i++) {
				const auto &a = l[i], &b = r[i];
				if (plus && a.isString()) out << QJsonValue(a.toString() + b.toString());
				else if (plus && a.isArray()) {
					auto x = a.toArray();
					for (const auto& e: b.toArray()) x.append(e);
					out << QJsonValue(x);
				} else if (plus && a.isNull()) out << b;
				else out << QJsonValue(plus ? a.toDouble() + b.toDouble() : a.toDouble() - b.toDouble());
			}
			l = out;
		}
		return l;
	}

	Stream multiplicative(const Stream& in) {
		auto l = this->postfix(in);
		for (;;) {
			this->ws();
			if (!(this->peek("*") || (this->peek("/") && !this->peek("//")) || this->peek("%"))) break;
			auto op = this->s[this->p++];
			auto r = this->postfix(in);
			Stream out;
			for (int i = 0; i < l.size() && i < r.size(); i++) {
				auto a = l[i].toDouble(), b = r[i].toDouble();
				out << QJsonValue(op == '*' ? a * b : op == '/' ? (b != 0 ? a / b : 0) : (b != 0 ? std::fmod(a, b) : 0));
			}
			l = out;
		}
		return l;
	}

	Stream postfix(const Stream& in) {
		auto cur = this->primary(in);
		for (;;) {
			this->ws();
			if (this->peek(".") && this->p + 1 < this->s.size() && (this->s[this->p + 1].isLetter() || this->s[this->p + 1] == '_' || this->s[this->p + 1] == '[' || this->s[this->p + 1] == '"')) {
				this->p++;
				cur = this->suffix(cur);
			} else if (this->peek("[")) cur = this->suffix(cur);
			else if (this->eat("?")) continue;
			else break;
		}
		return cur;
	}

	// After a '.', or at '[': .name | ."name" | [n] | [] | ["k"] | [a:b]
	Stream suffix(const Stream& in) {
		Stream out;
		this->ws();
		if (this->peek("[")) {
			this->p++;
			if (this->eat("]")) {
				for (const auto& v: in) {
					if (v.isArray())
						for (const auto& e: v.toArray()) out << e;
					else if (v.isObject())
						for (const auto& e: v.toObject()) out << e;
				}
				this->optionalQ();
				return out;
			}
			auto save = this->p;
			for (const auto& v: in) {
				this->p = save;
				auto idx = this->pipe(Stream {v});
				this->eat("]");
				for (const auto& k: idx) {
					if (k.isDouble() && v.isArray()) {
						auto arr = v.toArray();
						auto i = static_cast<qsizetype>(k.toDouble());
						if (i < 0) i += arr.size();
						out << (i >= 0 && i < arr.size() ? arr[i] : QJsonValue());
					} else if (k.isString() && v.isObject()) out << v.toObject().value(k.toString());
					else out << QJsonValue();
				}
			}
			if (in.isEmpty()) {
				this->p = save;
				this->pipe(Stream {});
				this->eat("]");
			}
			this->optionalQ();
			return out;
		}
		QString key;
		if (this->peek("\"")) key = this->stringLit();
		else
			while (this->p < this->s.size() && (this->s[this->p].isLetterOrNumber() || this->s[this->p] == '_')) key += this->s[this->p++];
		for (const auto& v: in) out << (v.isObject() ? v.toObject().value(key) : QJsonValue());
		for (auto& v: out)
			if (v.isUndefined()) v = QJsonValue();
		this->optionalQ();
		return out;
	}
	void optionalQ() { this->eat("?"); }

	QString stringLit() {
		this->ws();
		QString out;
		if (this->p >= this->s.size() || this->s[this->p] != '"') return out;
		this->p++;
		while (this->p < this->s.size() && this->s[this->p] != '"') {
			auto ch = this->s[this->p++];
			if (ch == '\\' && this->p < this->s.size()) {
				auto e = this->s[this->p++];
				out += e == 'n' ? QChar('\n') : e == 't' ? QChar('\t') : e;
			} else out += ch;
		}
		this->p++;
		return out;
	}

	Stream primary(const Stream& in) {
		this->ws();
		Stream out;
		if (this->eat("(")) {
			auto r = this->pipe(in);
			this->eat(")");
			return r;
		}
		if (this->peek("\"")) {
			auto str = this->stringLit();
			for (int i = 0; i < std::max<qsizetype>(1, in.size()); i++) out << QJsonValue(str);
			return in.isEmpty() ? Stream {} : out;
		}
		if (this->peek("[")) {
			this->p++;
			if (this->eat("]")) {
				for (int i = 0; i < in.size(); i++) out << QJsonValue(QJsonArray {});
				return out;
			}
			auto save = this->p;
			for (const auto& v: in) {
				this->p = save;
				auto items = this->pipe(Stream {v});
				out << QJsonValue(QJsonArray::fromVariantList([&] {
					QVariantList l;
					for (const auto& i: items) l << i.toVariant();
					return l;
				}()));
			}
			if (in.isEmpty()) {
				this->p = save;
				this->pipe(Stream {});
			}
			this->eat("]");
			return out;
		}
		if (this->peek("{")) {
			this->p++;
			QList<QPair<QString, qsizetype>> fields; // key, value expr position (-1 = shorthand)
			auto start = this->p;
			Stream results;
			for (const auto& v: in.isEmpty() ? Stream {QJsonValue()} : in) {
				this->p = start;
				QJsonObject o;
				while (!this->eat("}")) {
					this->ws();
					QString key = this->peek("\"") ? this->stringLit() : QString();
					if (key.isEmpty())
						while (this->p < this->s.size() && (this->s[this->p].isLetterOrNumber() || this->s[this->p] == '_')) key += this->s[this->p++];
					if (this->eat(":")) {
						auto val = this->alt(Stream {v});
						o[key] = val.value(0);
					} else o[key] = v.toObject().value(key);
					this->eat(",");
					if (this->p >= this->s.size()) break;
				}
				results << QJsonValue(o);
			}
			return in.isEmpty() ? Stream {} : results;
		}
		if (this->peek("$")) {
			this->p++;
			QString name;
			while (this->p < this->s.size() && (this->s[this->p].isLetterOrNumber() || this->s[this->p] == '_')) name += this->s[this->p++];
			for (int i = 0; i < in.size(); i++) out << this->vars.value(name);
			return out;
		}
		if (this->peek("..")) {
			this->p += 2;
			return in; // recursive descent is not supported; identity
		}
		if (this->peek(".")) {
			this->p++;
			this->ws();
			if (this->p < this->s.size() && (this->s[this->p].isLetter() || this->s[this->p] == '_' || this->s[this->p] == '[' || this->s[this->p] == '"'))
				return this->suffix(in);
			return in;
		}
		if (this->p < this->s.size() && (this->s[this->p].isDigit() || (this->s[this->p] == '-' && this->p + 1 < this->s.size() && this->s[this->p + 1].isDigit()))) {
			QString num;
			if (this->s[this->p] == '-') num += this->s[this->p++];
			while (this->p < this->s.size() && (this->s[this->p].isDigit() || this->s[this->p] == '.')) num += this->s[this->p++];
			for (int i = 0; i < in.size(); i++) out << QJsonValue(num.toDouble());
			return out;
		}
		QString word;
		while (this->p < this->s.size() && (this->s[this->p].isLetterOrNumber() || this->s[this->p] == '_')) word += this->s[this->p++];
		if (word.isEmpty()) {
			this->error = "unexpected token near: " + this->s.mid(this->p, 20);
			this->p = this->s.size();
			return {};
		}
		return this->function(word, in);
	}

	Stream argument(const QJsonValue& v) {
		this->eat("(");
		auto r = this->pipe(Stream {v});
		this->eat(")");
		return r;
	}

	Stream function(const QString& f, const Stream& in) {
		Stream out;
		auto hasArgs = this->peek("(");
		auto argStart = this->p;
		auto skipArgs = [&] {
			if (!hasArgs) return;
			int depth = 0;
			QChar quote;
			for (; this->p < this->s.size(); this->p++) {
				auto ch = this->s[this->p];
				if (!quote.isNull()) {
					if (ch == '\\') this->p++;
					else if (ch == quote) quote = QChar();
					continue;
				}
				if (ch == '"') quote = ch;
				else if (ch == '(') depth++;
				else if (ch == ')' && --depth == 0) {
					this->p++;
					return;
				}
			}
		};
		auto withArg = [&](const QJsonValue& v) {
			this->p = argStart;
			return this->argument(v);
		};
		if (f == "true" || f == "false" || f == "null") {
			for (int i = 0; i < in.size(); i++) out << (f == "null" ? QJsonValue() : QJsonValue(f == "true"));
			return out;
		}
		if (f == "empty") return {};
		if (f == "not") {
			for (const auto& v: in) out << QJsonValue(!truthy(v));
			return out;
		}
		for (const auto& v: in) {
			if (f == "length") {
				out << QJsonValue(v.isArray() ? v.toArray().size() : v.isObject() ? v.toObject().size() : v.isString() ? v.toString().size() : v.isNull() ? 0 : std::abs(v.toDouble()));
			} else if (f == "keys") {
				QJsonArray a;
				auto k = v.toObject().keys();
				k.sort();
				for (const auto& x: k) a << x;
				if (v.isArray())
					for (int i = 0; i < v.toArray().size(); i++) a << i;
				out << QJsonValue(a);
			} else if (f == "values") {
				out << v;
			} else if (f == "add" || f == "max" || f == "min" || f == "first" || f == "last" || f == "sort" || f == "unique" || f == "reverse") {
				auto arr = v.toArray();
				if (f == "first" && !hasArgs) out << (arr.isEmpty() ? QJsonValue() : arr.first());
				else if (f == "last" && !hasArgs) out << (arr.isEmpty() ? QJsonValue() : arr.last());
				else if (f == "add") {
					QJsonValue acc;
					for (const auto& e: arr) {
						if (acc.isNull() || acc.isUndefined()) acc = e;
						else if (acc.isString()) acc = acc.toString() + e.toString();
						else if (acc.isArray()) {
							auto x = acc.toArray();
							for (const auto& y: e.toArray()) x << y;
							acc = x;
						} else acc = acc.toDouble() + e.toDouble();
					}
					out << acc;
				} else if (f == "max" || f == "min") {
					QJsonValue best;
					for (const auto& e: arr)
						if (best.isNull() || best.isUndefined() || (f == "max" ? compare(e, best) > 0 : compare(e, best) < 0)) best = e;
					out << best;
				} else {
					QList<QJsonValue> l(arr.begin(), arr.end());
					if (f == "reverse") std::reverse(l.begin(), l.end());
					else std::stable_sort(l.begin(), l.end(), [](const QJsonValue& a, const QJsonValue& b) { return compare(a, b) < 0; });
					if (f == "unique") l.erase(std::unique(l.begin(), l.end(), [](const QJsonValue& a, const QJsonValue& b) { return compare(a, b) == 0; }), l.end());
					QJsonArray r;
					for (const auto& x: l) r << x;
					out << QJsonValue(r);
				}
			} else if (f == "map") {
				QJsonArray r;
				for (const auto& e: v.toArray())
					for (const auto& x: withArg(e)) r << x;
				out << QJsonValue(r);
			} else if (f == "select") {
				auto c = withArg(v);
				if (!c.isEmpty() && truthy(c.first())) out << v;
			} else if (f == "has") {
				auto k = withArg(v).value(0);
				out << QJsonValue(k.isString() ? v.toObject().contains(k.toString()) : (k.toDouble() >= 0 && k.toDouble() < v.toArray().size()));
			} else if (f == "tostring") {
				out << QJsonValue(v.isString() ? v.toString() : QString::fromUtf8(QJsonDocument(QJsonArray {v}).toJson(QJsonDocument::Compact)).mid(1).chopped(1));
			} else if (f == "tonumber") {
				out << QJsonValue(v.isString() ? v.toString().toDouble() : v.toDouble());
			} else if (f == "type") {
				static const char* names[] = {"null", "boolean", "number", "string", "array", "object"};
				int t = v.isNull() ? 0 : v.isBool() ? 1 : v.isDouble() ? 2 : v.isString() ? 3 : v.isArray() ? 4 : 5;
				out << QJsonValue(names[t]);
			} else if (f == "join") {
				auto sep = withArg(v).value(0).toString();
				QStringList parts;
				for (const auto& e: v.toArray()) parts << (e.isString() ? e.toString() : e.isNull() ? QString() : QString::number(e.toDouble()));
				out << QJsonValue(parts.join(sep));
			} else if (f == "split") {
				auto sep = withArg(v).value(0).toString();
				QJsonArray r;
				for (const auto& x: v.toString().split(sep)) r << x;
				out << QJsonValue(r);
			} else if (f == "test") {
				auto re = withArg(v).value(0).toString();
				out << QJsonValue(QRegularExpression(re).match(v.toString()).hasMatch());
			} else if (f == "ascii_downcase" || f == "ascii_upcase") {
				out << QJsonValue(f == "ascii_downcase" ? v.toString().toLower() : v.toString().toUpper());
			} else if (f == "floor" || f == "round" || f == "ceil") {
				auto d = v.toDouble();
				out << QJsonValue(f == "floor" ? std::floor(d) : f == "ceil" ? std::ceil(d) : std::round(d));
			} else if (f == "to_entries") {
				QJsonArray r;
				auto o = v.toObject();
				for (auto it = o.begin(); it != o.end(); ++it) r << QJsonObject {{"key", it.key()}, {"value", it.value()}};
				out << QJsonValue(r);
			} else {
				this->error = "jq function not supported by QmlHost: " + f;
				return {};
			}
		}
		this->p = argStart;
		skipArgs();
		return out;
	}
};

bool truthy(const QJsonValue& v) { return !(v.isNull() || v.isUndefined() || (v.isBool() && !v.toBool())); }

QString jqFormat(const QJsonValue& v, bool raw, bool compact) {
	if (raw && v.isString()) return v.toString();
	if (v.isDouble()) {
		auto d = v.toDouble();
		if (d == std::floor(d) && std::abs(d) < 1e15) return QString::number(static_cast<qint64>(d));
		return QString::number(d, 'g', 17);
	}
	if (v.isNull() || v.isUndefined()) return "null";
	if (v.isBool()) return v.toBool() ? "true" : "false";
	if (v.isString()) return QString::fromUtf8(QJsonDocument(QJsonArray {v}).toJson(QJsonDocument::Compact)).mid(1).chopped(1);
	auto doc = v.isArray() ? QJsonDocument(v.toArray()) : QJsonDocument(v.toObject());
	auto text = QString::fromUtf8(doc.toJson(compact ? QJsonDocument::Compact : QJsonDocument::Indented)).trimmed();
	return text;
}

int jq(Ctx& c) {
	bool raw = false, compact = false, nullInput = false, slurp = false, exitStatus = false, join = false;
	QString filter;
	QStringList files;
	QHash<QString, QJsonValue> vars;
	for (int i = 0; i < c.args.size(); i++) {
		const auto& a = c.args[i];
		if (a == "--arg") {
			vars.insert(c.args.value(i + 1), c.args.value(i + 2));
			i += 2;
		} else if (a == "--argjson") {
			vars.insert(c.args.value(i + 1), QJsonDocument::fromJson("[" + c.args.value(i + 2).toUtf8() + "]").array().at(0));
			i += 2;
		} else if (a == "--rawfile") {
			QFile f(c.args.value(i + 2));
			vars.insert(c.args.value(i + 1), f.open(QFile::ReadOnly) ? QString::fromUtf8(f.readAll()) : QString());
			i += 2;
		} else if (a.startsWith("-") && a.size() > 1 && !a.startsWith("--") && filter.isEmpty()) {
			for (auto ch: a.mid(1)) {
				if (ch == 'r') raw = true;
				else if (ch == 'c') compact = true;
				else if (ch == 'n') nullInput = true;
				else if (ch == 's') slurp = true;
				else if (ch == 'e') exitStatus = true;
				else if (ch == 'j') raw = join = true;
			}
		} else if (a == "--raw-output") raw = true;
		else if (a == "--compact-output") compact = true;
		else if (filter.isEmpty()) filter = a;
		else files << a;
	}
	if (filter.isEmpty()) filter = ".";
	QByteArray data = c.input;
	for (const auto& f: files) {
		QFile file(f);
		if (file.open(QFile::ReadOnly)) data += file.readAll() + '\n';
		else {
			c.eprintln("jq: error: Could not open " + f);
			return 2;
		}
	}
	// Inputs: a stream of JSON texts (newline/whitespace separated values).
	QList<QJsonValue> inputs;
	if (nullInput) inputs << QJsonValue();
	else {
		auto text = QString::fromUtf8(data).trimmed();
		auto doc = QJsonDocument::fromJson(("[" + text + "]").toUtf8());
		if (!doc.isNull()) {
			const auto arr = doc.array();
			for (const auto& v: arr) inputs << v;
		}
		else {
			// Concatenated values ("{...}\n{...}"): split at top-level boundaries.
			int depth = 0;
			bool inStr = false;
			QString cur;
			for (int i = 0; i < text.size(); i++) {
				auto ch = text[i];
				cur += ch;
				if (inStr) {
					if (ch == '\\') cur += text[++i];
					else if (ch == '"') inStr = false;
					continue;
				}
				if (ch == '"') inStr = true;
				else if (ch == '{' || ch == '[') depth++;
				else if (ch == '}' || ch == ']') depth--;
				if (depth == 0 && (ch == '}' || ch == ']' || (ch.isSpace() && !cur.trimmed().isEmpty()))) {
					auto d = QJsonDocument::fromJson(("[" + cur.trimmed() + "]").toUtf8());
					if (!d.isNull() && !cur.trimmed().isEmpty()) inputs << d.array().at(0);
					cur.clear();
				}
			}
			if (inputs.isEmpty() && !text.isEmpty()) {
				c.eprintln("jq: error: input is not valid JSON");
				return 2;
			}
		}
	}
	if (slurp) {
		QJsonArray a;
		for (const auto& v: inputs) a << v;
		inputs = {QJsonValue(a)};
	}
	Jq engine(filter, vars);
	QJsonValue last;
	for (const auto& in: inputs) {
		auto outs = engine.run(in);
		if (!engine.error.isEmpty()) {
			c.eprintln("jq: error: " + engine.error);
			note("jq-unsupported", "jq (QmlHost subset): " + engine.error);
			return 3;
		}
		for (const auto& v: outs) {
			c.print(jqFormat(v, raw, compact));
			if (!join) c.print("\n");
			last = v;
		}
	}
	if (exitStatus) return truthy(last) ? 0 : 1;
	return 0;
}
// ---- coreutils ------------------------------------------------------------------------------------
QDateTime now() {
	auto& h = qs::ds::hooks();
	return h.now ? h.now() : QDateTime::currentDateTime();
}

QString userName() {
	wchar_t buf[256];
	DWORD n = 256;
	return GetUserNameW(buf, &n) ? QString::fromWCharArray(buf) : qEnvironmentVariable("USERNAME");
}

int whoami(Ctx& c) {
	c.println(userName());
	return 0;
}

int hostname(Ctx& c) {
	wchar_t buf[256];
	DWORD n = 256;
	c.println(GetComputerNameExW(ComputerNameDnsHostname, buf, &n) ? QString::fromWCharArray(buf) : qEnvironmentVariable("COMPUTERNAME"));
	return 0;
}

QString osVersion() {
	using RtlGetVersionFn = LONG(WINAPI*)(OSVERSIONINFOW*);
	OSVERSIONINFOW v {};
	v.dwOSVersionInfoSize = sizeof(v);
	if (auto fn = reinterpret_cast<RtlGetVersionFn>(GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "RtlGetVersion"))) fn(&v);
	return QString("%1.%2.%3").arg(v.dwMajorVersion).arg(v.dwMinorVersion).arg(v.dwBuildNumber);
}

int uname(Ctx& c) {
	QStringList out;
	auto flags = c.args.join("");
	auto all = flags.contains('a');
	wchar_t host[256];
	DWORD n = 256;
	GetComputerNameExW(ComputerNameDnsHostname, host, &n);
	if (flags.isEmpty() || all || flags.contains('s')) out << "Windows_NT";
	if (all || flags.contains('n')) out << QString::fromWCharArray(host);
	if (all || flags.contains('r')) out << osVersion();
	if (all || flags.contains('v')) out << "#1";
	if (all || flags.contains('m') || flags.contains('p') || flags.contains('i')) out << "x86_64";
	if (all || flags.contains('o')) out << "Windows";
	c.println(out.join(' '));
	return 0;
}

QString strftime(const QDateTime& t, const QString& fmt) {
	QString out;
	for (int i = 0; i < fmt.size(); i++) {
		if (fmt[i] != '%' || i + 1 >= fmt.size()) {
			out += fmt[i];
			continue;
		}
		auto ch = fmt[++i];
		bool noPad = false;
		if (ch == '-' && i + 1 < fmt.size()) {
			noPad = true;
			ch = fmt[++i];
		}
		auto pad = [&](int v, int w = 2) { return noPad ? QString::number(v) : QString("%1").arg(v, w, 10, QChar('0')); };
		auto d = t.date();
		auto tm = t.time();
		switch (ch.unicode()) {
		case 'Y': out += QString::number(d.year()); break;
		case 'y': out += pad(d.year() % 100); break;
		case 'm': out += pad(d.month()); break;
		case 'd': out += pad(d.day()); break;
		case 'e': out += QString("%1").arg(d.day(), 2); break;
		case 'H': out += pad(tm.hour()); break;
		case 'I': out += pad(tm.hour() % 12 == 0 ? 12 : tm.hour() % 12); break;
		case 'M': out += pad(tm.minute()); break;
		case 'S': out += pad(tm.second()); break;
		case 'p': out += tm.hour() < 12 ? "AM" : "PM"; break;
		case 'P': out += tm.hour() < 12 ? "am" : "pm"; break;
		case 's': out += QString::number(t.toSecsSinceEpoch()); break;
		case 'N': out += QString("%1").arg(tm.msec() * 1000000, 9, 10, QChar('0')); break;
		case 'a': out += QLocale::c().dayName(d.dayOfWeek(), QLocale::ShortFormat); break;
		case 'A': out += QLocale::c().dayName(d.dayOfWeek()); break;
		case 'b':
		case 'h': out += QLocale::c().monthName(d.month(), QLocale::ShortFormat); break;
		case 'B': out += QLocale::c().monthName(d.month()); break;
		case 'j': out += pad(d.dayOfYear(), 3); break;
		case 'u': out += QString::number(d.dayOfWeek()); break;
		case 'w': out += QString::number(d.dayOfWeek() % 7); break;
		case 'Z': out += t.timeZoneAbbreviation(); break;
		case 'z': {
			auto off = t.offsetFromUtc() / 60;
			out += QString("%1%2%3").arg(off < 0 ? '-' : '+').arg(std::abs(off) / 60, 2, 10, QChar('0')).arg(std::abs(off) % 60, 2, 10, QChar('0'));
			break;
		}
		case 'T': out += strftime(t, "%H:%M:%S"); break;
		case 'R': out += strftime(t, "%H:%M"); break;
		case 'F': out += strftime(t, "%Y-%m-%d"); break;
		case 'D': out += strftime(t, "%m/%d/%y"); break;
		case 'c': out += strftime(t, "%a %b %e %H:%M:%S %Y"); break;
		case 'n': out += '\n'; break;
		case 't': out += '\t'; break;
		case '%': out += '%'; break;
		default: out += '%' + QString(ch);
		}
	}
	return out;
}

int date(Ctx& c) {
	auto t = now();
	QString fmt = "%a %b %e %H:%M:%S %Z %Y";
	for (int i = 0; i < c.args.size(); i++) {
		const auto& a = c.args[i];
		if (a.startsWith('+')) fmt = a.mid(1);
		else if (a == "-u" || a == "--utc") t = t.toUTC();
		else if (a == "-d" || a == "--date") {
			auto v = c.args.value(++i);
			if (v.startsWith('@')) t = QDateTime::fromSecsSinceEpoch(v.mid(1).toLongLong());
			else if (auto p = QDateTime::fromString(v, Qt::ISODate); p.isValid()) t = p;
		} else if (a.startsWith("--date=")) {
			auto v = a.mid(7);
			if (v.startsWith('@')) t = QDateTime::fromSecsSinceEpoch(v.mid(1).toLongLong());
		} else if (a == "-I" || a == "--iso-8601") fmt = "%F";
	}
	c.println(strftime(t, fmt));
	return 0;
}

// Synthesized Linux pseudo-files for `cat` (configs parse these).
QByteArray pseudoFile(const QString& path) {
	// Renders are reproducible: fixed numbers instead of this machine's.
	const bool fixed = qEnvironmentVariableIntValue("QMLHOST_RENDER") == 1;
	if (fixed) {
		if (path == "/proc/meminfo")
			return "MemTotal:       16318412 kB\nMemFree:         6815744 kB\nMemAvailable:    9437184 kB\nBuffers:               0 kB\n"
			       "Cached:                0 kB\nSwapTotal:       8388608 kB\nSwapFree:        7340032 kB\n";
		if (path == "/proc/stat") return "cpu  2200 0 1100 7700 0 0 0 0 0 0\n";
		if (path == "/proc/uptime") return "16620.00 15000.00\n";
	}
	if (path == "/proc/meminfo") {
		MEMORYSTATUSEX m {};
		m.dwLength = sizeof(m);
		GlobalMemoryStatusEx(&m);
		auto kb = [](DWORDLONG b) { return QString::number(b / 1024).rightJustified(8) + " kB"; };
		return QString("MemTotal:       %1\nMemFree:        %2\nMemAvailable:   %2\nBuffers:               0 kB\nCached:                0 kB\n"
		               "SwapTotal:      %3\nSwapFree:       %4\n")
		    .arg(kb(m.ullTotalPhys), kb(m.ullAvailPhys), kb(m.ullTotalPageFile - m.ullTotalPhys), kb(m.ullAvailPageFile > m.ullAvailPhys ? m.ullAvailPageFile - m.ullAvailPhys : 0))
		    .toUtf8();
	}
	if (path == "/proc/stat") {
		FILETIME idle, kernel, user;
		GetSystemTimes(&idle, &kernel, &user);
		auto ticks = [](FILETIME f) { return ((static_cast<quint64>(f.dwHighDateTime) << 32) | f.dwLowDateTime) / 100000; };
		auto i = ticks(idle), k = ticks(kernel) - ticks(idle), u = ticks(user);
		return QString("cpu  %1 0 %2 %3 0 0 0 0 0 0\n").arg(u).arg(k).arg(i).toUtf8();
	}
	if (path == "/proc/uptime") {
		auto s = GetTickCount64() / 1000.0;
		return QString("%1 %2\n").arg(s, 0, 'f', 2).arg(s * 0.9, 0, 'f', 2).toUtf8();
	}
	if (path == "/proc/loadavg") return "0.00 0.00 0.00 1/1 1\n";
	if (path == "/etc/os-release" || path == "/usr/lib/os-release") {
		return QString("NAME=\"Windows\"\nPRETTY_NAME=\"Windows %1\"\nID=windows\nVERSION_ID=\"%1\"\nHOME_URL=\"https://www.microsoft.com/windows\"\nLOGO=windows\n")
		    .arg(osVersion())
		    .toUtf8();
	}
	if (path == "/proc/sys/kernel/osrelease" || path == "/proc/version")
		return (path == "/proc/version" ? "Windows_NT version " : "") + osVersion().toUtf8() + "\n";
	if (path == "/usr/share/X11/xkb/rules/base.lst") {
		// Hypr.qml maps the active layout code to a description; end the `! layout` section with `\n\n`!
		QStringList lines {
		    "! layout",
		    "  us              English (US)",
		    "  gb              English (UK)",
		    "  de              German",
		    "  fr              French",
		    "  es              Spanish",
		    "  it              Italian",
		    "  pt              Portuguese",
		    "  nl              Dutch",
		    "  pl              Polish",
		    "  ru              Russian",
		    "  uk              Ukrainian",
		    "  cs              Czech",
		    "  sv              Swedish",
		    "  no              Norwegian",
		    "  da              Danish",
		    "  fi              Finnish",
		    "  tr              Turkish",
		    "  ja              Japanese",
		    "  ko              Korean",
		    "  cn              Chinese",
		};
		QSet<QString> known {"us", "gb", "de", "fr", "es", "it", "pt", "nl", "pl", "ru", "uk", "cs", "sv", "no", "da", "fi", "tr", "ja", "ko", "cn"};
		HKL hkls[32] {};
		int count = GetKeyboardLayoutList(32, hkls);
		for (int i = 0; i < count; ++i) {
			auto lang = LOWORD(reinterpret_cast<quintptr>(hkls[i]));
			wchar_t iso[16] {};
			wchar_t disp[128] {};
			LCID lcid = MAKELCID(lang, SORT_DEFAULT);
			GetLocaleInfoW(lcid, LOCALE_SISO3166CTRYNAME, iso, 16);
			GetLocaleInfoW(lcid, LOCALE_SENGLISHDISPLAYNAME, disp, 128);
			auto code = QString::fromWCharArray(iso).toLower();
			auto desc = QString::fromWCharArray(disp).trimmed();
			if (!code.isEmpty() && !desc.isEmpty() && !known.contains(code)) {
				known.insert(code);
				lines << QString("  %1%2").arg(code.leftJustified(16), desc);
			}
		}
		return (lines.join('\n') + "\n\n! variant\n").toUtf8();
	}
	if (path == "/etc/hostname" || path == "/proc/sys/kernel/hostname") {
		wchar_t buf[256];
		DWORD n = 256;
		GetComputerNameExW(ComputerNameDnsHostname, buf, &n);
		return QString::fromWCharArray(buf).toUtf8() + "\n";
	}
	return {};
}

int cat(Ctx& c) {
	QStringList files;
	for (const auto& a: c.args)
		if (a == "-" || !a.startsWith('-')) files << a;
	if (files.isEmpty()) {
		c.out += c.input;
		return 0;
	}
	int code = 0;
	for (const auto& f: files) {
		if (f == "-") {
			c.out += c.input;
			continue;
		}
		auto pseudo = pseudoFile(f);
		if (!pseudo.isEmpty()) {
			c.out += pseudo;
			continue;
		}
		QFile file(f);
		if (!file.open(QFile::ReadOnly)) {
			c.eprintln("cat: " + f + ": No such file or directory");
			code = 1;
			continue;
		}
		c.out += file.readAll();
	}
	return code;
}

int ls(Ctx& c) {
	bool all = false, almost = false, longFmt = false;
	QStringList paths;
	for (const auto& a: c.args) {
		if (a.startsWith('-') && a.size() > 1) {
			all |= a.contains('a');
			almost |= a.contains('A');
			longFmt |= a.contains('l');
		} else paths << a;
	}
	if (paths.isEmpty()) paths << ".";
	int code = 0;
	for (const auto& p: paths) {
		QFileInfo fi(p);
		if (!fi.exists()) {
			c.eprintln("ls: cannot access '" + p + "': No such file or directory");
			code = 2;
			continue;
		}
		QStringList names;
		if (fi.isDir()) {
			auto filter = QDir::AllEntries | QDir::NoDotAndDotDot | ((all || almost) ? QDir::Hidden : QDir::Filters());
			names = QDir(p).entryList(filter, QDir::Name);
			if (all) names = QStringList {".", ".."} + names;
		} else names << p;
		if (paths.size() > 1 && fi.isDir()) c.println(p + ":");
		for (const auto& n: names) {
			if (longFmt) {
				QFileInfo e(fi.isDir() ? QDir(p).filePath(n) : n);
				c.println(QString("%1 1 %2 %2 %3 %4 %5").arg(e.isDir() ? "drwxr-xr-x" : "-rw-r--r--", userName()).arg(e.size(), 8)
				              .arg(e.lastModified().toString("MMM dd HH:mm"), n));
			} else c.println(n);
		}
	}
	return code;
}

int echo(Ctx& c) {
	bool newline = true, escapes = false;
	auto args = c.args;
	while (!args.isEmpty() && (args.first() == "-n" || args.first() == "-e" || args.first() == "-ne" || args.first() == "-en")) {
		auto a = args.takeFirst();
		if (a.contains('n')) newline = false;
		if (a.contains('e')) escapes = true;
	}
	auto s = args.join(' ');
	if (escapes) s.replace("\\n", "\n").replace("\\t", "\t").replace("\\\\", "\\");
	c.print(s + (newline ? "\n" : ""));
	return 0;
}

int printfCmd(Ctx& c) {
	auto fmt = c.args.value(0);
	auto args = c.args.mid(1);
	QString out;
	int ai = 0;
	for (int i = 0; i < fmt.size(); i++) {
		auto ch = fmt[i];
		if (ch == '\\' && i + 1 < fmt.size()) {
			auto e = fmt[++i];
			out += e == 'n' ? QChar('\n') : e == 't' ? QChar('\t') : e == '\\' ? QChar('\\') : e;
		} else if (ch == '%' && i + 1 < fmt.size()) {
			auto f = fmt[++i];
			while ((f.isDigit() || f == '.' || f == '-') && i + 1 < fmt.size()) f = fmt[++i];
			if (f == '%') out += '%';
			else out += args.value(ai++);
		} else out += ch;
	}
	c.print(out);
	return 0;
}

bool unsafeDelete(const QString& path) {
	auto p = QDir::cleanPath(QDir::fromNativeSeparators(QFileInfo(path).absoluteFilePath())).toLower();
	auto home = QDir::cleanPath(QDir::fromNativeSeparators(qEnvironmentVariable("USERPROFILE"))).toLower();
	return p.count('/') < 2 || p == home || p.endsWith(":") || p.endsWith(":/") || p.startsWith("c:/windows");
}

int mkdir(Ctx& c) {
	bool parents = c.has("-p") || c.has("--parents");
	int code = 0;
	for (const auto& a: c.args) {
		if (a.startsWith('-')) continue;
		auto ok = parents ? QDir().mkpath(a) : QDir().mkdir(a);
		if (!ok && !(parents && QFileInfo(a).isDir())) {
			c.eprintln("mkdir: cannot create directory '" + a + "'");
			code = 1;
		}
	}
	return code;
}

int rm(Ctx& c) {
	bool recursive = false, force = false;
	QStringList paths;
	for (const auto& a: c.args) {
		if (a.startsWith('-') && a.size() > 1) {
			recursive |= a.contains('r') || a.contains('R');
			force |= a.contains('f');
		} else paths << a;
	}
	int code = 0;
	for (const auto& p: paths) {
		QFileInfo fi(p);
		if (!fi.exists() && !fi.isSymLink()) {
			if (!force) {
				c.eprintln("rm: cannot remove '" + p + "': No such file or directory");
				code = 1;
			}
			continue;
		}
		if (unsafeDelete(p)) {
			c.eprintln("rm: refusing to remove '" + p + "' (QmlHost safety)");
			code = 1;
			continue;
		}
		bool ok = fi.isDir() ? (recursive && QDir(p).removeRecursively()) : QFile::remove(p);
		if (!ok) {
			c.eprintln("rm: cannot remove '" + p + "'");
			code = 1;
		}
	}
	return code;
}

int touch(Ctx& c) {
	for (const auto& a: c.args) {
		if (a.startsWith('-')) continue;
		QFile f(a);
		if (f.exists()) {
			f.open(QFile::ReadWrite);
			f.setFileTime(QDateTime::currentDateTime(), QFileDevice::FileModificationTime);
		} else f.open(QFile::WriteOnly);
	}
	return 0;
}

int sleepCmd(Ctx& c) {
	auto secs = c.args.value(0).remove('s').toDouble();
	if (c.hosted) return 0; // never block the host's GUI thread
	QThread::msleep(static_cast<unsigned long>(std::clamp(secs, 0.0, 60.0) * 1000));
	return 0;
}

int trueCmd(Ctx&) { return 0; }
int falseCmd(Ctx&) { return 1; }

int basenameCmd(Ctx& c) {
	auto p = c.args.value(0);
	while (p.size() > 1 && p.endsWith('/')) p.chop(1);
	auto b = p.section('/', -1).section('\\', -1);
	auto suffix = c.args.value(1);
	if (!suffix.isEmpty() && b.endsWith(suffix) && b != suffix) b.chop(suffix.size());
	c.println(b);
	return 0;
}

int dirnameCmd(Ctx& c) {
	auto p = QDir::fromNativeSeparators(c.args.value(0));
	auto i = p.lastIndexOf('/');
	c.println(i < 0 ? "." : (i == 0 ? "/" : p.left(i)));
	return 0;
}

QByteArray inputOrFiles(Ctx& c, const QStringList& files) {
	if (files.isEmpty()) return c.input;
	QByteArray d;
	for (const auto& f: files) {
		QFile file(f);
		if (file.open(QFile::ReadOnly)) d += file.readAll();
	}
	return d;
}

int head(Ctx& c) {
	int n = 10;
	QStringList files;
	for (int i = 0; i < c.args.size(); i++) {
		const auto& a = c.args[i];
		if (a == "-n") n = c.args.value(++i).toInt();
		else if (a.startsWith("-n")) n = a.mid(2).toInt();
		else if (a.startsWith('-') && a.mid(1).toInt() > 0) n = a.mid(1).toInt();
		else files << a;
	}
	auto lines = inputOrFiles(c, files).split('\n');
	if (!lines.isEmpty() && lines.last().isEmpty()) lines.removeLast();
	for (int i = 0; i < std::min<qsizetype>(n, lines.size()); i++) c.out += lines[i] + '\n';
	return 0;
}

int wc(Ctx& c) {
	QStringList files;
	for (const auto& a: c.args)
		if (!a.startsWith('-')) files << a;
	auto d = inputOrFiles(c, files);
	if (c.has("-l")) c.println(QString::number(d.count('\n')));
	else if (c.has("-c")) c.println(QString::number(d.size()));
	else if (c.has("-w")) c.println(QString::number(QString::fromUtf8(d).split(QRegularExpression("\\s+"), Qt::SkipEmptyParts).size()));
	else c.println(QString("%1 %2 %3").arg(d.count('\n')).arg(QString::fromUtf8(d).split(QRegularExpression("\\s+"), Qt::SkipEmptyParts).size()).arg(d.size()));
	return 0;
}

int fileCmd(Ctx& c) {
	bool mime = c.has("--mime") || c.has("-i") || c.has("--mime-type");
	bool brief = c.has("-b") || c.has("--brief");
	int code = 0;
	for (const auto& a: c.args) {
		if (a.startsWith('-')) continue;
		QFileInfo fi(a);
		QString desc;
		if (!fi.exists()) {
			desc = "cannot open `" + a + "' (No such file or directory)";
			code = 1;
		} else if (fi.isDir()) desc = mime ? "inode/directory" : "directory";
		else {
			auto t = QMimeDatabase().mimeTypeForFile(fi);
			desc = mime ? t.name() + (c.has("--mime-type") ? QString() : (t.name().startsWith("text/") ? "; charset=utf-8" : "; charset=binary")) : t.comment();
		}
		c.println(brief ? desc : a + ": " + desc);
	}
	return code;
}

int lscpu(Ctx& c) {
	SYSTEM_INFO si;
	GetNativeSystemInfo(&si);
	wchar_t name[256] {};
	DWORD size = sizeof(name);
	RegGetValueW(HKEY_LOCAL_MACHINE, L"HARDWARE\\DESCRIPTION\\System\\CentralProcessor\\0", L"ProcessorNameString", RRF_RT_REG_SZ, nullptr, name, &size);
	DWORD mhz = 0;
	size = sizeof(mhz);
	RegGetValueW(HKEY_LOCAL_MACHINE, L"HARDWARE\\DESCRIPTION\\System\\CentralProcessor\\0", L"~MHz", RRF_RT_REG_DWORD, nullptr, &mhz, &size);
	c.println("Architecture:            x86_64");
	c.println(QString("CPU(s):                  %1").arg(si.dwNumberOfProcessors));
	c.println("Model name:              " + QString::fromWCharArray(name).trimmed());
	c.println(QString("CPU max MHz:             %1.0000").arg(mhz));
	c.println("CPU min MHz:             400.0000");
	return 0;
}

int checkupdates(Ctx&) { return 2; } // exit 2 = no updates (pacman-contrib)

int whichCmd(Ctx& c) {
	bool silent = false;
	QStringList targets;
	for (const auto& a: c.args) {
		if (a == "-s") silent = true;
		else if (a.startsWith('-')) continue;
		else targets << a;
	}
	if (targets.isEmpty()) return 1;
	int code = 0;
	auto env = QProcessEnvironment::systemEnvironment();
	auto homeBin = QDir::fromNativeSeparators(qEnvironmentVariable("HOME"));
	if (!homeBin.isEmpty()) homeBin += "/bin";
	for (const auto& t: targets) {
		QString resolved;
		if (const auto* e = find(t)) {
			if (!homeBin.isEmpty() && QFileInfo(homeBin + "/" + e->name + ".exe").isFile()) resolved = homeBin + "/" + e->name + ".exe";
			else if (!shimExe().isEmpty()) resolved = shimExe();
			else resolved = coreExe();
		} else {
			resolved = process::findExecutable(t, env);
			if (resolved.isEmpty() && !gitUsrBin().isEmpty() && QFileInfo(gitUsrBin() + "/" + t + ".exe").isFile()) {
				resolved = gitUsrBin() + "/" + t + ".exe";
			}
		}
		if (resolved.isEmpty()) {
			code = 1;
		} else if (!silent) {
			c.println(QDir::fromNativeSeparators(resolved));
		}
	}
	return code;
}

// GNU-compatible `find` subset so `find <dir> -maxdepth 1 -type f -name "*.json" -exec basename {} .json ;`
// never collides with Windows' `C:\Windows\System32\find.exe`!
int findCmd(Ctx& c) {
	QStringList roots;
	int maxDepth = 1000;
	int minDepth = 0;
	QChar wantType; // 'f' or 'd'
	struct NamePat {
		QRegularExpression re;
		bool ci = false;
	};
	QList<NamePat> nameOrs;
	bool print0 = false;
	bool hasExec = false;
	QStringList execTpl;

	int i = 0;
	while (i < c.args.size()) {
		const auto& a = c.args[i];
		if (a == "(" || a == ")" || a == "-o" || a == "-or" || a == "-a" || a == "-and" || a == "-print" || a == "-follow" || a == "-L") {
			++i;
			continue;
		}
		if (a == "-print0") {
			print0 = true;
			++i;
			continue;
		}
		if (a == "-maxdepth" && i + 1 < c.args.size()) {
			maxDepth = c.args[++i].toInt();
			++i;
			continue;
		}
		if (a == "-mindepth" && i + 1 < c.args.size()) {
			minDepth = c.args[++i].toInt();
			++i;
			continue;
		}
		if (a == "-type" && i + 1 < c.args.size()) {
			auto tv = c.args[++i];
			if (!tv.isEmpty()) wantType = tv[0];
			++i;
			continue;
		}
		if ((a == "-name" || a == "-iname") && i + 1 < c.args.size()) {
			const bool ci = (a == "-iname");
			const auto glob = c.args[++i];
			auto rx = QRegularExpression::wildcardToRegularExpression(glob);
			nameOrs.append({QRegularExpression(rx, ci ? QRegularExpression::CaseInsensitiveOption : QRegularExpression::NoPatternOption), ci});
			++i;
			continue;
		}
		if (a == "-exec") {
			hasExec = true;
			++i;
			while (i < c.args.size() && c.args[i] != ";" && c.args[i] != "\\;" && c.args[i] != "+") {
				execTpl << c.args[i++];
			}
			if (i < c.args.size()) ++i;
			continue;
		}
		if (a.startsWith('-')) {
			++i;
			continue;
		}
		if (roots.isEmpty() || (i == roots.size())) {
			roots << a;
		}
		++i;
	}
	if (roots.isEmpty()) roots << ".";

	auto matchesItem = [&](const QFileInfo& fi, int depth) {
		if (depth < minDepth || depth > maxDepth) return false;
		if (wantType == 'f' && !fi.isFile()) return false;
		if (wantType == 'd' && !fi.isDir()) return false;
		if (!nameOrs.isEmpty()) {
			bool any = false;
			const auto fn = fi.fileName();
			for (const auto& pat: nameOrs) {
				if (pat.re.match(fn).hasMatch()) {
					any = true;
					break;
				}
			}
			if (!any) return false;
		}
		return true;
	};

	auto emitMatch = [&](const QString& matchPath) {
		const auto clean = QDir::fromNativeSeparators(matchPath);
		if (hasExec && !execTpl.isEmpty()) {
			QStringList argv;
			for (const auto& tok: execTpl) {
				auto expanded = tok;
				expanded.replace("{}", clean);
				argv << expanded;
			}
			auto cmdName = QFileInfo(argv.first()).completeBaseName();
			if (find(cmdName)) {
				auto r = run(cmdName, argv.mid(1), {}, c.hosted);
				c.out += r.out;
				c.err += r.err;
			}
		} else if (print0) {
			c.out += clean.toUtf8() + '\0';
		} else {
			c.println(clean);
		}
	};

	int exitCode = 0;
	std::function<void(const QString&, int)> walk = [&](const QString& dirPath, int depth) {
		if (depth > maxDepth) return;
		QDir dir(dirPath);
		const auto list = dir.entryInfoList(QDir::AllEntries | QDir::NoDotAndDotDot | QDir::Hidden | QDir::System, QDir::Name);
		for (const auto& fi: list) {
			if (matchesItem(fi, depth)) emitMatch(fi.filePath());
			if (fi.isDir() && depth < maxDepth) walk(fi.filePath(), depth + 1);
		}
	};

	for (const auto& root: roots) {
		QFileInfo rfi(root);
		if (!rfi.exists()) {
			c.eprintln("find: '" + root + "': No such file or directory");
			exitCode = 1;
			continue;
		}
		if (matchesItem(rfi, 0)) emitMatch(root);
		if (rfi.isDir() && maxDepth >= 1) walk(root, 1);
	}
	return exitCode;
}

// Windows DPAPI-backed `secret-tool` (`store`, `lookup`, `clear`) for end-4 AI sidebar API keys.
QMutex gSecretMutex;                  // NOLINT
QHash<QString, QByteArray> gDryStore; // NOLINT

QString keyringFilePath() {
	auto dataBase = qEnvironmentVariable("XDG_DATA_HOME");
	if (dataBase.isEmpty()) dataBase = qEnvironmentVariable("HOME", QDir::tempPath()) + "/.local/share";
	return QDir::fromNativeSeparators(dataBase) + "/qmlhost/keyring.json";
}

QByteArray dpapiEncrypt(const QByteArray& plain) {
	DATA_BLOB in {static_cast<DWORD>(plain.size()), reinterpret_cast<BYTE*>(const_cast<char*>(plain.constData()))};
	DATA_BLOB out {};
	if (!CryptProtectData(&in, L"DesktopStudio.QmlHost", nullptr, nullptr, nullptr, CRYPTPROTECT_UI_FORBIDDEN, &out)) return {};
	QByteArray b64 = QByteArray(reinterpret_cast<const char*>(out.pbData), static_cast<qsizetype>(out.cbData)).toBase64();
	LocalFree(out.pbData);
	return b64;
}

QByteArray dpapiDecrypt(const QByteArray& b64) {
	auto raw = QByteArray::fromBase64(b64);
	if (raw.isEmpty()) return {};
	DATA_BLOB in {static_cast<DWORD>(raw.size()), reinterpret_cast<BYTE*>(raw.data())};
	DATA_BLOB out {};
	if (!CryptUnprotectData(&in, nullptr, nullptr, nullptr, nullptr, CRYPTPROTECT_UI_FORBIDDEN, &out)) return {};
	QByteArray plain(reinterpret_cast<const char*>(out.pbData), static_cast<qsizetype>(out.cbData));
	LocalFree(out.pbData);
	return plain;
}

int secretTool(Ctx& c) {
	if (c.args.isEmpty()) {
		c.eprintln("usage: secret-tool store|lookup|clear [options] attr value ...");
		return 1;
	}
	const auto verb = c.args.first();
	QMap<QString, QString> attrs;
	QStringList rest;
	for (int i = 1; i < c.args.size(); ++i) {
		const auto& a = c.args[i];
		if (a.startsWith("--label=")) continue;
		if (a == "--label" || a == "-l") {
			++i;
			continue;
		}
		if (a.startsWith('-')) continue;
		rest << a;
	}
	for (int i = 0; i + 1 < rest.size(); i += 2) attrs.insert(rest[i], rest[i + 1]);
	QStringList parts;
	for (auto it = attrs.begin(); it != attrs.end(); ++it) parts << (it.key() + "=" + it.value());
	const auto attrKey = parts.join('&');
	if (attrKey.isEmpty()) return 1;

	QMutexLocker lock(&gSecretMutex);
	if (dryRun()) {
		if (verb == "store") {
			auto secret = c.input;
			while (secret.endsWith('\n') || secret.endsWith('\r')) secret.chop(1);
			gDryStore.insert(attrKey, secret);
			return 0;
		}
		if (verb == "lookup") {
			if (!gDryStore.contains(attrKey)) return 1;
			c.out += gDryStore.value(attrKey);
			return 0;
		}
		if (verb == "clear") {
			gDryStore.remove(attrKey);
			return 0;
		}
		return 1;
	}

	const auto path = keyringFilePath();
	QJsonObject root;
	{
		QFile f(path);
		if (f.open(QFile::ReadOnly)) root = QJsonDocument::fromJson(f.readAll()).object();
	}
	if (verb == "store") {
		auto secret = c.input;
		while (secret.endsWith('\n') || secret.endsWith('\r')) secret.chop(1);
		auto enc = dpapiEncrypt(secret);
		if (enc.isEmpty()) return 1;
		root.insert(attrKey, QString::fromLatin1(enc));
		QDir().mkpath(QFileInfo(path).absolutePath());
		QSaveFile sf(path);
		if (!sf.open(QFile::WriteOnly) || sf.write(QJsonDocument(root).toJson()) < 0 || !sf.commit()) return 1;
		return 0;
	}
	if (verb == "lookup") {
		if (!root.contains(attrKey)) return 1;
		auto dec = dpapiDecrypt(root.value(attrKey).toString().toLatin1());
		if (dec.isNull()) return 1;
		c.out += dec;
		return 0;
	}
	if (verb == "clear") {
		root.remove(attrKey);
		QDir().mkpath(QFileInfo(path).absolutePath());
		QSaveFile sf(path);
		if (sf.open(QFile::WriteOnly)) {
			sf.write(QJsonDocument(root).toJson());
			sf.commit();
		}
		return 0;
	}
	return 1;
}

int identifyCmd(Ctx& c) {
	QString fmt;
	QStringList files;
	for (int i = 0; i < c.args.size(); ++i) {
		if (c.args[i] == "-format" && i + 1 < c.args.size()) fmt = c.args[++i];
		else if (c.args[i] == "-ping") continue;
		else if (!c.args[i].startsWith('-')) files << c.args[i];
	}
	if (files.isEmpty()) return 1;
	for (const auto& f: files) {
		QImage img(f);
		if (img.isNull()) return 1;
		if (!fmt.isEmpty()) {
			auto out = fmt;
			out.replace("%w", QString::number(img.width()));
			out.replace("%h", QString::number(img.height()));
			out.replace("\\n", "\n");
			c.print(out);
		} else {
			c.println(QString("%1 PNG %2x%3 8-bit sRGB").arg(f).arg(img.width()).arg(img.height()));
		}
	}
	return 0;
}

int magickCmd(Ctx& c) {
	auto args = c.args;
	if (!args.isEmpty() && args.first() == "identify") {
		Ctx sub = c;
		sub.args = args.mid(1);
		int rc = identifyCmd(sub);
		c.out = sub.out;
		c.err = sub.err;
		return rc;
	}
	if (!args.isEmpty() && args.first() == "convert") args.removeFirst();
	QString resizeSpec;
	int quality = -1;
	QStringList files;
	for (int i = 0; i < args.size(); ++i) {
		const auto& a = args[i];
		if (a == "-resize" && i + 1 < args.size()) resizeSpec = args[++i];
		else if (a == "-quality" && i + 1 < args.size()) quality = args[++i].toInt();
		else if (a == "-strip" || a == "-coalesce" || a == "-gravity" || a == "-extent") {
			if (a == "-gravity" || a == "-extent") ++i;
		} else if (!a.startsWith('-')) {
			files << a;
		}
	}
	if (files.size() < 2) return 1;
	auto inPath = files.first();
	if (inPath.endsWith("[0]")) inPath.chop(3); // first GIF frame syntax `in.gif[0]`
	const auto outPath = files.last();
	QImage img(inPath);
	if (img.isNull()) return 1;
	if (!resizeSpec.isEmpty()) {
		bool keepAspect = !resizeSpec.endsWith('!');
		bool fill = resizeSpec.endsWith('^');
		auto clean = resizeSpec;
		while (!clean.isEmpty() && !clean.back().isDigit()) clean.chop(1);
		const auto parts = clean.split('x');
		const int w = parts.value(0).toInt();
		const int h = parts.value(1).toInt();
		if (w > 0 && h > 0) {
			img = img.scaled(w, h, !keepAspect ? Qt::IgnoreAspectRatio : (fill ? Qt::KeepAspectRatioByExpanding : Qt::KeepAspectRatio), Qt::SmoothTransformation);
		} else if (w > 0) {
			img = img.scaledToWidth(w, Qt::SmoothTransformation);
		} else if (h > 0) {
			img = img.scaledToHeight(h, Qt::SmoothTransformation);
		}
	}
	QDir().mkpath(QFileInfo(outPath).absolutePath());
	return img.save(outPath, nullptr, quality) ? 0 : 1;
}

int hyprpickerCmd(Ctx& c) {
	QString hex = "#6750a4";
	if (!dryRun()) {
		POINT pt {};
		if (GetCursorPos(&pt)) {
			HDC hdc = GetDC(nullptr);
			if (hdc) {
				COLORREF col = GetPixel(hdc, pt.x, pt.y);
				ReleaseDC(nullptr, hdc);
				if (col != CLR_INVALID) hex = QColor(GetRValue(col), GetGValue(col), GetBValue(col)).name();
			}
		}
	}
	if (c.has("-a") || c.has("--autocopy")) run("wl-copy", {}, hex.toUtf8(), c.hosted);
	c.println(hex);
	return 0;
}

int xdgUserDirCmd(Ctx& c) {
	const auto which = c.args.value(0).toUpper();
	auto home = QDir::fromNativeSeparators(qEnvironmentVariable("HOME", QDir::homePath()));
	if (which == "PICTURES") c.println(home + "/Pictures");
	else if (which == "DOCUMENTS") c.println(home + "/Documents");
	else if (which == "DOWNLOAD") c.println(home + "/Downloads");
	else if (which == "MUSIC") c.println(home + "/Music");
	else if (which == "VIDEOS") c.println(home + "/Videos");
	else if (which == "DESKTOP") c.println(home + "/Desktop");
	else c.println(home);
	return 0;
}

int kcmshellCmd(Ctx& c) {
	const auto mod = c.args.join(' ').toLower();
	QString uri = "ms-settings:";
	if (mod.contains("bluetooth")) uri = "ms-settings:bluetooth";
	else if (mod.contains("network")) uri = "ms-settings:network";
	else if (mod.contains("user")) uri = "ms-settings:yourinfo";
	else if (mod.contains("audio") || mod.contains("sound")) uri = "ms-settings:sound";
	else if (mod.contains("display") || mod.contains("kscreen")) uri = "ms-settings:display";
	if (!dryRun()) {
		auto w = uri.toStdWString();
		ShellExecuteW(nullptr, L"open", w.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
	}
	return 0;
}

int pavucontrolCmd(Ctx&) {
	if (!dryRun()) ShellExecuteW(nullptr, L"open", L"ms-settings:apps-volume", nullptr, nullptr, SW_SHOWNORMAL);
	return 0;
}

int sysMonitorCmd(Ctx&) {
	if (!dryRun()) ShellExecuteW(nullptr, L"open", L"taskmgr.exe", nullptr, nullptr, SW_SHOWNORMAL);
	return 0;
}

int fileManagerCmd(Ctx& c) {
	QString target;
	for (const auto& a: c.args) {
		if (!a.startsWith('-')) {
			target = a;
			break;
		}
	}
	if (target.startsWith("file://")) target = QUrl(target).toLocalFile();
	if (target.isEmpty()) target = qEnvironmentVariable("USERPROFILE", QDir::homePath());
	if (!dryRun()) {
		if (c.hosted) desktop::LaunchFollow::noteCommand("explorer", {target}, "launcher");
		auto w = QDir::toNativeSeparators(target).toStdWString();
		ShellExecuteW(nullptr, L"open", L"explorer.exe", w.c_str(), nullptr, SW_SHOWNORMAL);
	}
	return 0;
}

int kdialogCmd(Ctx& c) {
	if (dryRun()) return 1;
	bool openFile = c.has("--getopenfilename") || c.has("--file-selection");
	if (!openFile) return 0;
	QString startDir;
	for (int i = 1; i < c.args.size(); ++i) {
		if (!c.args[i].startsWith('-') && QFileInfo(c.args[i]).isDir()) {
			startDir = c.args[i];
			break;
		}
	}
	auto hrInit = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
	IFileOpenDialog* dlg = nullptr;
	int rc = 1;
	if (SUCCEEDED(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&dlg))) && dlg) {
		DWORD opts = 0;
		if (SUCCEEDED(dlg->GetOptions(&opts))) dlg->SetOptions(opts | FOS_FORCEFILESYSTEM | FOS_FILEMUSTEXIST);
		if (!startDir.isEmpty()) {
			IShellItem* folder = nullptr;
			auto wdir = QDir::toNativeSeparators(startDir).toStdWString();
			if (SUCCEEDED(SHCreateItemFromParsingName(wdir.c_str(), nullptr, IID_PPV_ARGS(&folder))) && folder) {
				dlg->SetFolder(folder);
				folder->Release();
			}
		}
		if (SUCCEEDED(dlg->Show(nullptr))) {
			IShellItem* res = nullptr;
			if (SUCCEEDED(dlg->GetResult(&res)) && res) {
				PWSTR path = nullptr;
				if (SUCCEEDED(res->GetDisplayName(SIGDN_FILESYSPATH, &path)) && path) {
					c.println(QDir::fromNativeSeparators(QString::fromWCharArray(path)));
					CoTaskMemFree(path);
					rc = 0;
				}
				res->Release();
			}
		}
		dlg->Release();
	}
	if (SUCCEEDED(hrInit)) CoUninitialize();
	return rc;
}

int appLauncherWrapper(Ctx& c) {
	QStringList rest = c.args;
	if (c.name == "uwsm" && rest.value(0) == "app") rest.removeFirst();
	if (c.name == "gio" && rest.value(0) == "launch") rest.removeFirst();
	while (!rest.isEmpty() && rest.first().startsWith('-')) {
		auto f = rest.takeFirst();
		if (f == "--") break;
	}
	if (rest.isEmpty()) return 0;
	auto first = rest.first();
	if (c.name == "gtk-launch" || first.endsWith(".desktop", Qt::CaseInsensitive)) {
		if (first.endsWith(".desktop", Qt::CaseInsensitive)) first.chop(8);
		if (dryRun()) return 0;
		if (auto* entry = DesktopEntryManager::instance()->byId(first)) {
			entry->execute();
			return 0;
		}
	}
	if (dryRun()) return 0;
	if (const auto* handler = find(QFileInfo(first).completeBaseName())) {
		auto r = run(handler->name, rest.mid(1), c.input, c.hosted);
		c.out += r.out;
		c.err += r.err;
		return r.code;
	}
	if (c.hosted) desktop::LaunchFollow::noteCommand(first, rest.mid(1), "launcher");
	QProcess::startDetached(first, rest.mid(1));
	return 0;
}

int ydotoolCmd(Ctx&) { return 0; }
int fprintdListCmd(Ctx& c) {
	c.println("found 0 devices");
	return 0;
}
int flatpakCmd(Ctx&) { return 0; }
int asdbctlCmd(Ctx&) { return 1; }
int ollamaCmd(Ctx& c) {
	auto real = process::findExecutable("ollama", QProcessEnvironment::systemEnvironment());
	if (real.isEmpty()) {
		auto cand = QDir::fromNativeSeparators(qEnvironmentVariable("LOCALAPPDATA")) + "/Programs/Ollama/ollama.exe";
		if (QFileInfo(cand).isFile()) real = cand;
	}
	if (!real.isEmpty()) {
		QProcess p;
		p.start(real, c.args);
		p.waitForFinished(15000);
		c.out += p.readAllStandardOutput();
		c.err += p.readAllStandardError();
		return p.exitCode();
	}
	c.eprintln("ollama: not installed");
	return 127;
}

} // namespace

QByteArray linuxPseudoFile(const QString& path) { return pseudoFile(path); }

void syncLiveClipboard() {
	if (dryRun()) return;
	QByteArray d;
	QString m;
	if (getClipboard(&d, &m, false) && !d.isEmpty()) remember(d, m);
}

LockRoute lockRoute(bool shellHandler, const QString& lockMode) {
	if (shellHandler) return LockRoute::ShellHandler; // the shell's lock; its WlSessionLock applies lockMode
	return lockMode == "windows" ? LockRoute::Windows : LockRoute::ShellIpc;
}

QString lockRouteName(LockRoute r) {
	switch (r) {
	case LockRoute::ShellHandler: return "shell";
	case LockRoute::ShellIpc: return "shell-ipc";
	case LockRoute::Windows: return "windows";
	}
	return {};
}

void setSessionLockHandler(std::function<bool()> handler) {
	QMutexLocker lock(&gLockHandlerMutex);
	gLockHandler = std::move(handler);
}

void registerSystem() {
	add("loginctl", &loginctl, Kind::Linux, "session lock/logout/power (guarded)");
	add("systemctl", &systemctl, Kind::Linux, "poweroff/reboot/suspend/hibernate (guarded); services are no-ops");
	add("reboot", &reboot, Kind::Linux, "restart Windows (guarded)");
	add("poweroff", &poweroff, Kind::Linux, "shut down Windows (guarded)");
	add("xdg-open", &xdgOpen, Kind::Linux, "ShellExecute open");
	add("pidof", &pidof, Kind::Linux, "process ids by image name");
	add("pkill", &pkill, Kind::Linux, "terminate by image name (exact names only)");
	add("killall", &killall, Kind::Linux, "terminate by image name (exact names only)");
	add("notify-send", &notifySend, Kind::Linux, "Windows toast (QmlHost --notify-send)");
	add("wl-copy", &wlCopy, Kind::Linux, "Windows clipboard (text, PNG)");
	add("wl-paste", &wlPaste, Kind::Linux, "Windows clipboard (text, PNG)");
	add("cliphist", &cliphist, Kind::Linux, "clipboard history kept by the host (copies made through wl-copy)");
	add("qs", &qsCli, Kind::Linux, "qs ipc call -> the running shell's IpcHandlers");
	add("quickshell", &qsCli, Kind::Linux, "qs ipc call -> the running shell's IpcHandlers");
	add("matugen", &matugen, Kind::Linux, "colour scheme subset (--json), no templates");
	add("jq", &jq, Kind::Linux, "JSON filter subset");
	add("lscpu", &lscpu, Kind::Linux, "CPU summary from the registry");
	add("checkupdates", &checkupdates, Kind::Linux, "always 'no updates'");
	add("which", &whichCmd, Kind::Linux, "command path lookup across shims and PATH");
	add("find", &findCmd, Kind::Linux, "GNU find subset (overrides System32\\find.exe)");
	add("secret-tool", &secretTool, Kind::Linux, "libsecret CLI backed by Windows DPAPI");
	add("identify", &identifyCmd, Kind::Linux, "ImageMagick identify via QImage");
	add("magick", &magickCmd, Kind::Linux, "ImageMagick convert/identify subset via QImage");
	add("convert", &magickCmd, Kind::Linux, "ImageMagick convert subset via QImage");
	add("hyprpicker", &hyprpickerCmd, Kind::Linux, "screen pixel colour picker");
	add("xdg-user-dir", &xdgUserDirCmd, Kind::Linux, "XDG user directory path");
	add("kcmshell6", &kcmshellCmd, Kind::Linux, "KDE settings module -> Windows ms-settings:");
	add("kcmshell5", &kcmshellCmd, Kind::Linux, "KDE settings module -> Windows ms-settings:");
	add("pavucontrol", &pavucontrolCmd, Kind::Linux, "volume mixer -> Windows sound settings");
	add("pavucontrol-qt", &pavucontrolCmd, Kind::Linux, "volume mixer -> Windows sound settings");
	add("plasma-systemmonitor", &sysMonitorCmd, Kind::Linux, "system monitor -> Task Manager");
	add("gnome-system-monitor", &sysMonitorCmd, Kind::Linux, "system monitor -> Task Manager");
	add("dolphin", &fileManagerCmd, Kind::Linux, "file manager -> File Explorer");
	add("nautilus", &fileManagerCmd, Kind::Linux, "file manager -> File Explorer");
	add("thunar", &fileManagerCmd, Kind::Linux, "file manager -> File Explorer");
	add("kdialog", &kdialogCmd, Kind::Linux, "KDE file/message dialog -> Win32 IFileOpenDialog");
	add("zenity", &kdialogCmd, Kind::Linux, "GTK file/message dialog -> Win32 IFileOpenDialog");
	add("app2unit", &appLauncherWrapper, Kind::Linux, "systemd app launcher wrapper");
	add("uwsm", &appLauncherWrapper, Kind::Linux, "UWSM app launcher wrapper");
	add("gtk-launch", &appLauncherWrapper, Kind::Linux, "desktop entry launcher");
	add("gio", &appLauncherWrapper, Kind::Linux, "gio launch wrapper");
	add("runapp", &appLauncherWrapper, Kind::Linux, "app launcher wrapper");
	add("ydotool", &ydotoolCmd, Kind::Linux, "synthetic input stub");
	add("fprintd-list", &fprintdListCmd, Kind::Linux, "fingerprint device list (none)");
	add("flatpak", &flatpakCmd, Kind::Linux, "flatpak list stub");
	add("asdbctl", &asdbctlCmd, Kind::Linux, "Apple display brightness stub");
	add("ollama", &ollamaCmd, Kind::Linux, "forwards to Windows Ollama when installed");
	add("cat", &cat, Kind::Linux, "files, stdin, /proc/{meminfo,stat,uptime}, /etc/os-release, base.lst");
	add("whoami", &whoami, Kind::Coreutils, "user name");
	add("hostname", &hostname, Kind::Coreutils, "computer name");
	add("uname", &uname, Kind::Coreutils, "Windows_NT kernel info");
	add("date", &date, Kind::Coreutils, "date +FORMAT (host clock; fixed under --render)");
	add("ls", &ls, Kind::Coreutils, "directory listing");
	add("echo", &echo, Kind::Coreutils, "echo");
	add("printf", &printfCmd, Kind::Coreutils, "printf (%s only)");
	add("mkdir", &mkdir, Kind::Coreutils, "mkdir [-p]");
	add("rm", &rm, Kind::Coreutils, "rm [-rf] (refuses drive roots and the profile root)");
	add("touch", &touch, Kind::Coreutils, "touch");
	add("sleep", &sleepCmd, Kind::Coreutils, "sleep");
	add("true", &trueCmd, Kind::Coreutils, "true");
	add("false", &falseCmd, Kind::Coreutils, "false");
	add("basename", &basenameCmd, Kind::Coreutils, "basename");
	add("dirname", &dirnameCmd, Kind::Coreutils, "dirname");
	add("head", &head, Kind::Coreutils, "head -n");
	add("wc", &wc, Kind::Coreutils, "wc -l/-c/-w");
	add("file", &fileCmd, Kind::Coreutils, "file --mime by content/extension");
}

} // namespace qmlhost::commands
