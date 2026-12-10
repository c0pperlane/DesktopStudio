// --self-test [--report <txt>]: unit checks plus end-to-end checks that spawn this executable
// (--render, --check, --run with --stop-event / --parent). Uses only temporary folders.
#include <functional>

#include <qcoreapplication.h>
#include <qdir.h>
#include <qelapsedtimer.h>
#include <qfile.h>
#include <qfileinfo.h>
#include <qimage.h>
#include <qjsondocument.h>
#include <qjsonobject.h>
#include <qprocess.h>
#include <qtemporarydir.h>
#include <qthread.h>
#include <quuid.h>

#include <windows.h>

#include "hostcommon.hpp"
#include "io/processcore.hpp"
#include "launch.hpp"
#include "modules/desktop/selftest_desktop.hpp"
#include "wm/selftest_wm.hpp"
#include "win/appbar.hpp"
#include "win/process_win.hpp"

namespace qmlhost {

namespace {

struct Results {
	QStringList lines;
	int failed = 0;
	void check(const QString& name, bool ok, const QString& detail = QString()) {
		auto line = QString(ok ? "PASS " : "FAIL ") + name + (detail.isEmpty() ? "" : ": " + detail);
		lines.append(line);
		printOut(line);
		if (!ok) failed++;
	}
};

void writeText(const QString& path, const QString& text) {
	QDir().mkpath(QFileInfo(path).absolutePath());
	QFile f(path);
	if (f.open(QFile::WriteOnly | QFile::Truncate)) f.write(text.toUtf8());
}

QString selfExe() { return QCoreApplication::applicationFilePath(); }

struct RunResult {
	int code = -1;
	bool finished = false;
	QString out;
	QString err;
};

RunResult runSelf(const QStringList& args, int timeoutMs) {
	QProcess p;
	p.start(selfExe(), args);
	RunResult r;
	r.finished = p.waitForFinished(timeoutMs);
	if (!r.finished) {
		p.kill();
		p.waitForFinished(2000);
	}
	r.code = p.exitCode();
	r.out = QString::fromUtf8(p.readAllStandardOutput());
	r.err = QString::fromUtf8(p.readAllStandardError());
	return r;
}

QJsonObject readJson(const QString& path) {
	QFile f(path);
	if (!f.open(QFile::ReadOnly)) return {};
	return QJsonDocument::fromJson(f.readAll()).object();
}

bool waitFor(const std::function<bool()>& pred, int timeoutMs) {
	QElapsedTimer t;
	t.start();
	while (t.elapsed() < timeoutMs) {
		if (pred()) return true;
		QThread::msleep(50);
	}
	return pred();
}

const char* kPanelQml = R"(import QtQuick
import Quickshell
import qs.components

ShellRoot {
	PanelWindow {
		anchors { top: true; left: true; right: true }
		implicitHeight: 40
		color: "transparent"
		Badge { anchors.centerIn: parent }
	}
}
)";

const char* kBadgeQml = R"(import QtQuick
Rectangle { width: 120; height: 24; radius: 12; color: "#ff3366" }
)";

} // namespace

// selftest_services.cpp: UPower, Pipewire, Mpris, Networking, Bluetooth, idle.
void servicesSelfTest(const std::function<void(const QString&, bool, const QString&)>& check, const QString& base);
// selftest_lock.cpp: lockMode, lock keyboard filter, PamContext (fake authenticator), ScreencopyView.
void lockSelfTest(const std::function<void(const QString&, bool, const QString&)>& check, const QString& base);
// selftest_nativelock.cpp: Win-key hardening, Start guard, native-lock takeover (fake settings backend).
void nativeLockSelfTest(const std::function<void(const QString&, bool, const QString&)>& check, const QString& base);
// selftest_perf.cpp: idle governor (hidden animations render no frames).
void perfSelfTest(const std::function<void(const QString&, bool, const QString&)>& check, const QString& base);
// selftest_gamemode.cpp: game mode classification, state machine, shortcut pause (pure).
void gameModeSelfTest(const std::function<void(const QString&, bool, const QString&)>& check, const QString& base);
// selftest_cae3.cpp: caelestia window previews (test window), temperatures, dynamic scheme.
void caelestiaRound3SelfTest(const std::function<void(const QString&, bool, const QString&)>& check, const QString& base);

} // namespace qmlhost
namespace qmlhost::commands {
// commands/selftest_commands.cpp: Linux command layer (dry run).
void commandsSelfTest(const std::function<void(const QString&, bool, const QString&)>& check, const QString& base);
} // namespace qmlhost::commands
namespace qmlhost {

int runSelfTest(const QStringList& args) {
	Results r;
	auto report = argValue(args, "--report");
	// Child --run hosts of the self-test never touch Windows' lock settings (host/nativelock.hpp).
	qputenv("QMLHOST_NO_LOCK_TAKEOVER", "1");
	// --run children: Windows locked / screen off must not pause their live views (perf.cpp).
	qputenv("QMLHOST_NO_IDLE_SUPPRESS", "1");
	// --run children never watch the real foreground for full-screen apps (host/gamemode.hpp).
	qputenv("QMLHOST_NO_GAME_MODE", "1");

	// ---- unit ---------------------------------------------------------------------------
	r.check("normPath forward slashes", normPath("C:\\Windows\\System32").contains("/System32", Qt::CaseInsensitive));
	r.check("relativePath case-insensitive", relativePath("C:/Foo/Bar", "c:/foo/bar/mod/A.qml") == "mod/A.qml",
	        relativePath("C:/Foo/Bar", "c:/foo/bar/mod/A.qml"));

	QTemporaryDir tmp;
	r.check("temp dir", tmp.isValid());
	auto base = normPath(tmp.path());

	writeText(base + "/pragma/shell.qml", "//@ pragma UseQApplication\n//@ pragma Env FOO = bar\n//@ pragma ShellId test\nimport QtQuick\n//@ pragma IconTheme ignored\n");
	auto pr = readPragmas(base + "/pragma/shell.qml");
	r.check("pragmas parsed", pr.useQApplication && pr.shellId == "test" && pr.env.size() == 1 && pr.env.first().second == "bar" && pr.iconTheme.isEmpty() == qEnvironmentVariable("QS_ICON_THEME").isEmpty());

	{
		QFile f(":/qmlhost/capabilities.json");
		auto ok = f.open(QFile::ReadOnly);
		auto doc = QJsonDocument::fromJson(f.readAll()).object();
		r.check("capabilities.json loads", ok && doc["modules"].toObject().contains("Quickshell.Hyprland"));
	}

	auto env = QProcessEnvironment::systemEnvironment();
	auto rc = process::resolve("cmd", {"/c", "echo"}, env);
	r.check("resolve cmd.exe", rc.kind == "exe" && rc.program.endsWith("cmd.exe", Qt::CaseInsensitive), rc.kind + " " + rc.program);
	auto rm = process::resolve("definitely-not-a-command-qmlhost", {}, env);
	r.check("resolve missing command", rm.kind == "missing", rm.kind);
	auto renv = process::resolve("/usr/bin/env", {"cmd", "/c", "echo"}, env);
	r.check("resolve /usr/bin/env", renv.program.endsWith("cmd.exe", Qt::CaseInsensitive), renv.program);
	auto rb = process::resolve("sh", {"-c", "echo hi"}, env);
	r.check("resolve sh -> Git bash (or missing)", rb.kind == "bash" || rb.kind == "missing", rb.kind + " " + rb.program);

	// Job-object termination: cmd keeps a child ping alive; terminate must end both.
	{
		QProcess p;
		QString prog = "cmd";
		QList<QString> pargs {"/c", "ping -n 30 127.0.0.1 >nul"};
		qs::io::process::platformPrepare(&p, prog, pargs, false);
		p.start(prog, pargs);
		auto started = p.waitForStarted(5000);
		QThread::msleep(300);
		QElapsedTimer t;
		t.start();
		qs::io::process::platformTerminate(&p);
		// The grace timer needs a running event loop (as in the host).
		while (p.state() != QProcess::NotRunning && t.elapsed() < 5000) {
			QCoreApplication::processEvents(QEventLoop::AllEvents, 50);
			p.waitForFinished(50);
		}
		auto done = p.state() == QProcess::NotRunning;
		// The grandchild (ping) must be gone too: no ping.exe bound to our job remains.
		QProcess tl;
		tl.start("tasklist", {"/fi", "imagename eq PING.EXE", "/fo", "csv", "/nh"});
		tl.waitForFinished(5000);
		auto pings = QString::fromLocal8Bit(tl.readAllStandardOutput()).count("PING.EXE", Qt::CaseInsensitive);
		r.check("process terminate via job (child + grandchild)", started && done && pings == 0,
		        QString("%1 ms, %2 ping.exe left").arg(t.elapsed()).arg(pings));
	}

	// ---- end to end: render + qs.* imports on a drive-letter path ------------------------
	writeText(base + "/panel/shell.qml", kPanelQml);
	writeText(base + "/panel/components/Badge.qml", kBadgeQml);
	auto png = base + "/panel.png";
	auto rr = runSelf({"--render", base + "/panel", png, "--size", "800x200"}, 60000);
	QImage img(png);
	bool painted = false;
	if (!img.isNull()) {
		auto px = img.pixelColor(400, 20);
		painted = px.alpha() > 200 && px.red() > 200;
	}
	r.check("--render panel + qs.components", rr.finished && rr.code == 0 && painted,
	        QString("exit %1 %2").arg(rr.code).arg(rr.err.trimmed().left(300)));
	// Imported Quickshell dotfiles name icon ligatures as text ("settings", "power_settings_new").
	// Without Material Symbols Rounded those render as words. The host must find bin\fonts before
	// QML starts, even for a shell that ships no fonts itself.
	{
		auto log = rr.out + rr.err;
		r.check("bundled shell fonts load for a font-less shell (Material Symbols Rounded, Rubik)",
		        log.contains("Material Symbols Rounded") && log.contains("Rubik"),
		        log.contains("qmlhost.fonts") ? "font log present" : "no qmlhost.fonts line");
	}

	writeText(base + "/broken/shell.qml", "import QtQuick\nimport Quickshell\nShellRoot {\n  Item { width: }\n}\n");
	auto rbk = runSelf({"--render", base + "/broken", base + "/broken.png"}, 60000);
	r.check("--render load error exit 4 with file:line", rbk.code == ExitLoadError && rbk.err.contains("shell.qml:4"),
	        QString("exit %1 %2").arg(rbk.code).arg(rbk.err.trimmed().left(200)));

	auto rck = runSelf({"--check", base + "/panel", "--json", base + "/diag.json"}, 60000);
	auto diag = readJson(base + "/diag.json");
	r.check("--check writes diagnostics.json", (rck.code == 0 || rck.code == 1) && diag["version"].toInt() == 1 && diag["qmlFiles"].toInt() == 2,
	        QString("exit %1").arg(rck.code));

	// ---- end to end: --run lifecycle ------------------------------------------------------
	auto shell = base + "/shells/selftest";
	writeText(shell + "/config/shell.qml", "import Quickshell\nShellRoot {}\n");
	writeText(shell + "/shell.json", R"({"version":1,"id":"selftest","name":"Self test","entry":"shell.qml","acknowledged":false})");
	auto rna = runSelf({"--run", shell}, 30000);
	r.check("--run refuses unacknowledged shell (exit 3)", rna.code == ExitNotAcknowledged, QString("exit %1").arg(rna.code));

	writeText(shell + "/shell.json", R"({"version":1,"id":"selftest","name":"Self test","entry":"shell.qml","acknowledged":true})");
	auto eventName = "DesktopStudio.QmlHost.Stop.selftest-" + QUuid::createUuid().toString(QUuid::Id128);
	auto wname = eventName.toStdWString();
	HANDLE ev = CreateEventW(nullptr, TRUE, FALSE, wname.c_str());
	QProcess run;
	run.start(selfExe(), {"--run", shell, "--stop-event", eventName, "--parent", QString::number(GetCurrentProcessId())});
	auto running = waitFor([&] { return readJson(shell + "/status.json")["state"].toString() == "running"; }, 30000);
	r.check("--run reaches state running", running, readJson(shell + "/status.json")["state"].toString());
	QElapsedTimer stopT;
	stopT.start();
	SetEvent(ev);
	auto stopped = run.waitForFinished(3000);
	if (!stopped) run.kill();
	r.check("--stop-event exits within 3 s", stopped && run.exitCode() == 0, QString("%1 ms").arg(stopT.elapsed()));
	auto st = readJson(shell + "/status.json");
	r.check("status.json state stopped", st["state"].toString() == "stopped" && st["generation"].toInt() >= 1, st["state"].toString());
	r.check("logs\\qml.log written", QFileInfo(shell + "/logs/qml.log").size() > 0);
	r.check("fake HOME created", QFileInfo(shell + "/home/.local/state").isDir());
	CloseHandle(ev);

	// --parent pointing at a pid that is not running.
	auto rdead = runSelf({"--run", shell, "--parent", "999999"}, 15000);
	r.check("--parent dead pid exits", rdead.finished && rdead.code == 0, QString("exit %1").arg(rdead.code));

	// ---- Windows desktop backends (read-only smoke tests) -------------------------------
	desktop::runDesktopSelfTests(base, [&](const QString& name, bool ok, const QString& detail) { r.check(name, ok, detail); });

	// ---- Windows service backends -------------------------------------------------------
	servicesSelfTest([&](const QString& n, bool ok, const QString& d) { r.check(n, ok, d); }, base);

	// ---- lock screen: lockMode, key filter, Pam (fake authenticator), ScreencopyView ----------
	lockSelfTest([&](const QString& n, bool ok, const QString& d) { r.check(n, ok, d); }, base);
	nativeLockSelfTest([&](const QString& n, bool ok, const QString& d) { r.check(n, ok, d); }, base);

	// ---- idle governor: hidden animations stop rendering ---------------------------------------
	perfSelfTest([&](const QString& n, bool ok, const QString& d) { r.check(n, ok, d); }, base);

	// ---- game mode: full-screen classification, enter/leave, shortcut pause (pure) -------------
	gameModeSelfTest([&](const QString& n, bool ok, const QString& d) { r.check(n, ok, d); }, base);

	// ---- caelestia: window previews, temperatures, dynamic scheme -----------------------------
	caelestiaRound3SelfTest([&](const QString& n, bool ok, const QString& d) { r.check(n, ok, d); }, base);

	// ---- Linux command layer (dry run) ----------------------------------------------------
	commands::commandsSelfTest([&](const QString& n, bool ok, const QString& d) { r.check(n, ok, d); }, base);

	// ---- AppBar granted rect vs. a taskbar Desktop Studio hid (pure; fake taskbar rects) ------------
	{
		const char* fail = appbar::grantSelfTest();
		r.check("appbar: gap from a hidden Desktop Studio taskbar is recognised", fail == nullptr, fail ? QString(fail) : QString());
	}

	// ---- tiling window manager (pure engine, rules, config parsers; no window is moved) ----------
	// With --report, the layout diagrams land next to the report.
	wm::wmSelfTest([&](const QString& n, bool ok, const QString& d) { r.check(n, ok, d); }, base,
	               report.isEmpty() ? QString() : QFileInfo(report).absolutePath());

	printOut(QString("%1 checks, %2 failed").arg(r.lines.size()).arg(r.failed));
	if (!report.isEmpty()) writeText(report, r.lines.join("\n") + QString("\n%1 failed\n").arg(r.failed));
	return r.failed == 0 ? ExitOk : ExitProblems;
}

} // namespace qmlhost
