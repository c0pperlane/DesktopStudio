// QmlHostCore.exe entry point (started by QmlHost.exe; see CONTRACT.md "Command line").
#include <qcoreapplication.h>
#include <qdir.h>
#include <qfileinfo.h>
#include <qjsondocument.h>
#include <qjsonobject.h>
#include <qstringlist.h>

#include <windows.h>
// windows.h first
#include <shellapi.h>

#include "commands/commands.hpp"
#include "host/hostcommon.hpp"
#include "host/launch.hpp"
#include "modules/desktop/notifysend.hpp"
#include "win/appbar.hpp"
#include "win/process_win.hpp"

using namespace qmlhost;

namespace {

QStringList commandLineArgs() {
	int argc = 0;
	auto** argv = CommandLineToArgvW(GetCommandLineW(), &argc);
	QStringList args;
	for (int i = 1; i < argc; i++) args.append(QString::fromWCharArray(argv[i]));
	LocalFree(argv);
	return args;
}

void usage() {
	printErr(
	    "usage:\n"
	    "  QmlHost --run <shellDir> [--parent <pid>] [--stop-event <name>] [--force] [--perf-report [s]]\n"
	    "  QmlHost --app <qmlFile> [--shell <shellDir>] [--parent <pid>] [--stop-event <name>]\n"
	    "  QmlHost --check <configDir> [--json <out.json>]\n"
	    "  QmlHost --render <configDir|qmlFile> <out.png> [--size WxH] [--fake-data] [--time <ms>]\n"
	    "                   [--clock <epoch ms>] [--screen-name DP-1]\n"
	    "                   [--background <image|#rrggbb|gradient:#top,#bottom>] [--ipc \"target fn args\"]...\n"
	    "                   [--type \"text{Enter}\"]... [--use-palette]\n"
	    "                   [--idle-probe <ms> [--idle-report <json>]]\n"
	    "  QmlHost --apply-compat <configDir|shellDir> [--dry-run] [--json <out.json>]\n"
	    "  QmlHost --self-test [--report <txt>]\n"
	    "  QmlHost --acceptance <dir>\n"
	    "  QmlHost --notify-send [notify-send options] <summary> [body]\n"
	    "  QmlHost --shim-exec <linux-command> [args...]\n"
	    "  QmlHost --version"
	);
}

// <dir> may be a CONTRACT shell folder (shell.json + config\ + home\) or a plain config folder.
struct ShellFolder {
	bool isShell = false;
	QString shellDir;
	QString configDir;
	QString homeDir;
	QJsonObject manifest;
};

ShellFolder resolveFolder(const QString& dirIn) {
	ShellFolder f;
	auto dir = normPath(dirIn);
	if (QFileInfo(dir + "/shell.json").isFile()) {
		f.isShell = true;
		f.shellDir = dir;
		f.configDir = dir + "/config";
		f.homeDir = dir + "/home";
		QFile mf(dir + "/shell.json");
		if (mf.open(QFile::ReadOnly)) f.manifest = QJsonDocument::fromJson(mf.readAll()).object();
	} else if (QFileInfo(dir + "/../shell.json").isFile() && QFileInfo(dir).fileName().compare("config", Qt::CaseInsensitive) == 0) {
		return resolveFolder(dir + "/..");
	} else {
		f.configDir = dir;
	}
	return f;
}

// Resolves a standalone `.qml` file to its enclosing CONTRACT shell folder (if inside `<shellDir>/config`)
// or to its parent folder, preserving `qs.*` relative imports.
bool resolveQmlFileTarget(const QString& qmlIn, const QString& explicitShell, HostOptions& o) {
	auto qmlPath = normPath(qmlIn);
	QFileInfo fi(qmlPath);
	if (!fi.isFile()) return false;
	auto absFile = normPath(fi.absoluteFilePath());
	ShellFolder folder;
	if (!explicitShell.isEmpty()) {
		folder = resolveFolder(explicitShell);
	} else {
		QDir d(fi.absolutePath());
		for (int depth = 0; depth < 6; ++depth) {
			auto cur = normPath(d.absolutePath());
			if (QFileInfo(cur + "/shell.json").isFile() && absFile.startsWith(cur + "/config/", Qt::CaseInsensitive)) {
				folder = resolveFolder(cur);
				break;
			}
			if (!d.cdUp()) break;
		}
	}
	if (folder.isShell) {
		o.shellDir = folder.shellDir;
		o.configDir = folder.configDir;
		o.homeDir = folder.homeDir;
		o.shellId = folder.manifest["id"].toString();
		o.usePalette = folder.manifest["usePalette"].toBool();
		if (absFile.startsWith(o.configDir + "/", Qt::CaseInsensitive)) {
			o.entry = QDir(o.configDir).relativeFilePath(absFile);
		} else {
			o.configDir = normPath(fi.absolutePath());
			o.entry = fi.fileName();
		}
		return true;
	}
	auto envCfg = normPath(qEnvironmentVariable("QMLHOST_CONFIG_DIR"));
	if (!envCfg.isEmpty() && QFileInfo(envCfg).isDir() && absFile.startsWith(envCfg + "/", Qt::CaseInsensitive)) {
		o.configDir = envCfg;
		o.entry = QDir(envCfg).relativeFilePath(absFile);
	} else {
		o.configDir = normPath(fi.absolutePath());
		o.entry = fi.fileName();
	}
	auto envHome = qEnvironmentVariable("HOME");
	if (!envHome.isEmpty() && QFileInfo(envHome).isDir()) o.homeDir = normPath(envHome);
	return true;
}

int appMode(const QStringList& rest) {
	if (rest.isEmpty() || rest.first().startsWith("--")) {
		usage();
		return ExitBadArgs;
	}
	HostOptions o;
	o.mode = HostOptions::App;
	if (!resolveQmlFileTarget(rest.first(), argValue(rest, "--shell"), o)) {
		printErr("QmlHost --app: QML file not found: " + QDir::toNativeSeparators(rest.first()));
		return ExitBadArgs;
	}
	if (argFlag(rest, "--use-palette")) o.usePalette = true;
	bool ok = true;
	if (auto v = argValue(rest, "--parent"); !v.isEmpty()) {
		o.parentPid = v.toLongLong(&ok);
		if (!ok) {
			printErr("QmlHost --app: bad --parent");
			return ExitBadArgs;
		}
	}
	o.stopEvent = argValue(rest, "--stop-event");
	process::install();
	commands::install();
	return runHost(o);
}

int runMode(const QStringList& rest) {
	if (rest.isEmpty() || rest.first().startsWith("--")) {
		usage();
		return ExitBadArgs;
	}
	auto target = rest.first();
	auto shellsRoot = argValue(rest, "--shells-root");
	if (!QFileInfo(target).isDir() && !shellsRoot.isEmpty()) target = QDir(shellsRoot).filePath(target);
	if (!QFileInfo(target).isDir()) {
		printErr("QmlHost --run: not a directory: " + QDir::toNativeSeparators(target));
		return ExitBadArgs;
	}

	HostOptions o;
	o.mode = HostOptions::Run;
	o.force = argFlag(rest, "--force");
	auto folder = resolveFolder(target);

	if (folder.isShell) {
		if (!folder.manifest["acknowledged"].toBool() && !o.force) {
			printErr("QmlHost --run: shell is not acknowledged (shell.json \"acknowledged\": false)");
			return ExitNotAcknowledged;
		}
		o.shellDir = folder.shellDir;
		o.configDir = folder.configDir;
		o.homeDir = folder.homeDir;
		o.shellId = folder.manifest["id"].toString();
		o.usePalette = folder.manifest["usePalette"].toBool();
		auto entry = folder.manifest["entry"].toString();
		if (!entry.isEmpty()) o.entry = entry;
	} else {
		if (!o.force) {
			printErr("QmlHost --run: no shell.json (unacknowledged); pass --force to run a bare config folder");
			return ExitNotAcknowledged;
		}
		o.configDir = folder.configDir;
	}

	bool ok = true;
	if (auto v = argValue(rest, "--parent"); !v.isEmpty()) {
		o.parentPid = v.toLongLong(&ok);
		if (!ok) {
			printErr("QmlHost --run: bad --parent");
			return ExitBadArgs;
		}
	}
	o.stopEvent = argValue(rest, "--stop-event");
	if (argFlag(rest, "--perf-report")) {
		auto s = argValue(rest, "--perf-report").toInt();
		o.perfReportSeconds = s > 0 ? s : 10;
	} else if (qEnvironmentVariableIsSet("QMLHOST_PERF_REPORT")) {
		auto s = qEnvironmentVariableIntValue("QMLHOST_PERF_REPORT");
		o.perfReportSeconds = s > 0 ? s : 10;
	}

	process::install();
	commands::install();
	appbar::installSafetyNets();
	return runHost(o);
}

int renderMode(const QStringList& rest) {
	if (rest.size() < 2 || rest[0].startsWith("--") || rest[1].startsWith("--")) {
		usage();
		return ExitBadArgs;
	}
	HostOptions o;
	o.mode = HostOptions::Render;
	if (QFileInfo(rest[0]).isFile()) {
		resolveQmlFileTarget(rest[0], argValue(rest, "--shell"), o);
		if (argFlag(rest, "--use-palette")) o.usePalette = true;
	} else {
		auto folder = resolveFolder(rest[0]);
		o.shellDir = folder.shellDir;
		o.configDir = folder.configDir;
		o.homeDir = folder.homeDir; // empty -> a temp home
		o.shellId = folder.manifest["id"].toString();
		o.usePalette = folder.manifest["usePalette"].toBool() || argFlag(rest, "--use-palette");
		if (auto entry = folder.manifest["entry"].toString(); !entry.isEmpty()) o.entry = entry;
	}
	o.outPng = QDir::fromNativeSeparators(QFileInfo(rest[1]).absoluteFilePath());
	o.fakeData = argFlag(rest, "--fake-data");
	o.screenName = argValue(rest, "--screen-name", o.screenName);
	o.background = argValue(rest, "--background");
	for (int i = 0; i + 1 < rest.size(); i++) {
		if (rest[i] == "--ipc") o.ipcCalls.append(rest[i + 1]);
		if (rest[i] == "--type") o.typeTexts.append(rest[i + 1]);
		if (rest[i] == "--idle-probe") o.idleProbeMs = rest[i + 1].toInt();
		if (rest[i] == "--idle-report") o.idleReport = QDir::fromNativeSeparators(QFileInfo(rest[i + 1]).absoluteFilePath());
	}

	if (auto s = argValue(rest, "--size"); !s.isEmpty()) {
		auto parts = s.toLower().split('x');
		bool okw = false;
		bool okh = false;
		auto w = parts.value(0).toInt(&okw);
		auto h = parts.value(1).toInt(&okh);
		if (!okw || !okh || w <= 0 || h <= 0 || w > 16384 || h > 16384) {
			printErr("QmlHost --render: bad --size " + s);
			return ExitBadArgs;
		}
		o.size = QSize(w, h);
	}
	// --time <ms>: settle time (animation steps) before capture. A value that looks like an
	// epoch timestamp (>= 1e11) is taken as the fixed clock instead, like --clock.
	if (auto t = argValue(rest, "--time"); !t.isEmpty()) {
		bool ok = false;
		auto v = t.toLongLong(&ok);
		if (!ok || v < 0) {
			printErr("QmlHost --render: bad --time " + t);
			return ExitBadArgs;
		}
		if (v >= 100000000000LL) o.clockMs = v;
		else o.settleMs = static_cast<int>(v);
	}
	if (auto c = argValue(rest, "--clock"); !c.isEmpty()) {
		bool ok = false;
		o.clockMs = c.toLongLong(&ok);
		if (!ok) {
			printErr("QmlHost --render: bad --clock " + c);
			return ExitBadArgs;
		}
	}

	process::install();
	commands::install();
	return runHost(o);
}

} // namespace

int main(int /*argc*/, char** argv) {
	auto args = commandLineArgs();
	if (args.isEmpty()) {
		usage();
		return ExitBadArgs;
	}
	auto mode = args.first();
	auto rest = args.mid(1);

	if (mode == "--version" || mode == "-v") {
		printOut(versionString());
		return ExitOk;
	}
	if (mode == "--run") return runMode(rest);
	if (mode == "--app") return appMode(rest);
	// notify-send(1) equivalent (Windows toast), see modules/desktop/notifysend.hpp.
	if (mode == "--notify-send") return desktop::notifySendMain(rest);
	// Linux command handlers without a running host (ds-shim fallback), see commands/commands.hpp.
	if (mode == "--shim-exec") {
		int qArgC = 1;
		QCoreApplication app(qArgC, argv);
		process::install();
		return commands::shimExecMain(rest);
	}
	if (mode == "--render") return renderMode(rest);

	if (mode == "--check" || mode == "--self-test" || mode == "--acceptance" || mode == "--apply-compat") {
		int qArgC = 1;
		QCoreApplication app(qArgC, argv);
		process::install();
		if (mode == "--check") return runCheck(rest);
		if (mode == "--self-test") return runSelfTest(rest);
		if (mode == "--apply-compat") return runApplyCompat(rest);
		return runAcceptance(rest);
	}

	usage();
	return ExitBadArgs;
}
