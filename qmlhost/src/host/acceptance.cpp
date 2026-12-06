// --acceptance <dir>: renders the bundled samples (and, when present, the pinned fixtures) by
// spawning this executable with --render, runs --check on each, and writes
// <dir>\qmlhost-acceptance.json plus one PNG per case. Exit 0 when every sample renders.
#include <qcoreapplication.h>
#include <qdir.h>
#include <qfileinfo.h>
#include <qjsonarray.h>
#include <qjsondocument.h>
#include <qjsonobject.h>
#include <qdiriterator.h>
#include <qprocess.h>

#include "hostcommon.hpp"
#include "launch.hpp"

namespace qmlhost {

namespace {

// Copies a config tree (minus .git) so fixtures stay untouched; compat overlays patch the copy.
bool copyTree(const QString& from, const QString& to) {
	QDir(to).removeRecursively();
	QDirIterator it(from, QDir::Files | QDir::Hidden | QDir::NoDotAndDotDot, QDirIterator::Subdirectories);
	while (it.hasNext()) {
		auto src = it.next();
		auto rel = src.mid(from.size() + 1);
		if (rel.startsWith(".git/") || rel == ".git") continue;
		QDir().mkpath(QFileInfo(to + "/" + rel).absolutePath());
		if (!QFile::copy(src, to + "/" + rel)) return false;
	}
	return true;
}

// Fixture caelestia as a CONTRACT shell folder: <out>/work/caelestia/{shell.json,config,home}.
QString stageCaelestia(const QString& fixture, const QString& outDir) {
	auto shell = outDir + "/work/caelestia";
	if (!copyTree(fixture, shell + "/config")) return {};
	QDir().mkpath(shell + "/home");
	writeJson(shell + "/shell.json", QJsonDocument(QJsonObject {{"id", "caelestia"}, {"acknowledged", false}}));
	auto r = applyCompatOverlays(shell + "/config", false);
	for (const auto& l: r.lines) printOut("  compat: " + l);
	return shell;
}

// end_4 dots-hyprland ii as a CONTRACT shell folder <out>/work/end4-<family>: applyCompatOverlays
// populates the vendored `shapes` submodule and patches XDG paths; config.json selects the family.
QString stageEnd4(const QString& ii, const QString& fixtures, const QString& outDir, const QString& family) {
	Q_UNUSED(fixtures);
	auto shell = outDir + "/work/end4-" + family;
	if (!copyTree(ii, shell + "/config")) return {};
	QDir(shell + "/home").removeRecursively();
	QDir().mkpath(shell + "/home/.config/illogical-impulse");
	writeJson(shell + "/home/.config/illogical-impulse/config.json", QJsonDocument(QJsonObject {{"panelFamily", family}}));
	writeJson(shell + "/shell.json", QJsonDocument(QJsonObject {{"id", "end4-" + family}, {"acknowledged", false}, {"usePalette", true}}));
	auto r = applyCompatOverlays(shell + "/config", false);
	for (const auto& l: r.lines) printOut("  compat: " + l);
	return shell;
}

} // namespace

int runAcceptance(const QStringList& args) {
	if (args.isEmpty() || args.first().startsWith("--")) {
		printErr("usage: QmlHost --acceptance <dir>");
		return ExitBadArgs;
	}
	auto outDir = normPath(args.first());
	QDir().mkpath(outDir);

	// Samples ship next to the launcher: <out>\samples (core lives in <out>\qt).
	auto exe = QDir(exeDir());
	QStringList sampleRoots {exe.filePath("../samples"), exe.filePath("samples"), exe.filePath("../../samples")};
	QString samples;
	for (const auto& s: sampleRoots) {
		if (QFileInfo(s).isDir()) {
			samples = normPath(s);
			break;
		}
	}

	struct Case {
		QString name;
		QString dir;
		bool required;
		QStringList extraArgs;
	};
	QList<Case> cases;
	if (!samples.isEmpty()) {
		for (const auto& d: QDir(samples).entryList(QDir::Dirs | QDir::NoDotAndDotDot, QDir::Name)) {
			if (QFileInfo(samples + "/" + d + "/shell.qml").isFile()) cases.append({d, samples + "/" + d, true});
		}
	}
	// Optional fixtures (data only, not shipped): QMLHOST_FIXTURES=<dir with caelestia, dots-hyprland>,
	// else the dev checkout's qmlhost\.fixtures next to out*\qt. Missing fixtures are skipped.
	auto fixtures = qEnvironmentVariable("QMLHOST_FIXTURES");
	if (fixtures.isEmpty()) {
		for (const auto& f: {exe.filePath("../../.fixtures"), exe.filePath("../.fixtures")}) {
			if (QFileInfo(f).isDir()) {
				fixtures = normPath(f);
				break;
			}
		}
	}
	// Dev fonts (not shipped) for fixtures that expect Material Symbols / Rubik / a Nerd Font.
	auto env = QProcessEnvironment::systemEnvironment();
	if (!env.contains("QMLHOST_FONT_DIRS")) {
		for (const auto& f: {exe.filePath("../../.tools/fonts"), exe.filePath("../.tools/fonts")}) {
			if (QFileInfo(f).isDir()) {
				env.insert("QMLHOST_FONT_DIRS", QDir::toNativeSeparators(normPath(f)));
				break;
			}
		}
	}
	if (!fixtures.isEmpty()) {
		if (QFileInfo(fixtures + "/caelestia/shell.qml").isFile()) {
			auto shell = stageCaelestia(normPath(fixtures + "/caelestia"), outDir);
			QStringList common {"--time", "2500", "--background", "gradient:#0b0f1a,#1a1030"};
			if (shell.isEmpty()) printOut("SKIP fixture-caelestia (could not copy the fixture)");
			else {
				cases.append({"fixture-caelestia", shell, false, common});
				cases.append({"fixture-caelestia-dashboard", shell, false, common + QStringList {"--ipc", "drawers toggle dashboard"}});
			}
		} else {
			printOut("SKIP fixture-caelestia (no " + QDir::toNativeSeparators(fixtures + "/caelestia") + ")");
		}
		auto ii = fixtures + "/dots-hyprland/dots/.config/quickshell/ii";
		if (QFileInfo(ii + "/shell.qml").isFile()) {
			QStringList common {"--time", "2500", "--background", "gradient:#1b1d2b,#0f1018"};
			auto iiShell = stageEnd4(normPath(ii), normPath(fixtures), outDir, "ii");
			auto waffleShell = stageEnd4(normPath(ii), normPath(fixtures), outDir, "waffle");
			if (iiShell.isEmpty() || waffleShell.isEmpty()) printOut("SKIP end4 (could not copy the fixture)");
			else {
				cases.append({"end4-ii", iiShell, false, common});
				cases.append({"end4-waffle", waffleShell, false, common});
				if (QFileInfo(iiShell + "/config/settings.qml").isFile()) {
					cases.append({"end4-settings", iiShell + "/config/settings.qml", false, {"--time", "2000", "--size", "1280x860", "--background", "#141318"}});
				}
			}
		} else {
			printOut("SKIP fixture-end4 (no " + QDir::toNativeSeparators(ii) + ")");
		}
	} else {
		printOut("SKIP fixtures (set QMLHOST_FIXTURES or keep qmlhost\\.fixtures)");
	}

	QJsonArray results;
	int failedRequired = 0;
	for (const auto& c: cases) {
		auto png = outDir + "/" + c.name + ".png";
		QFile::remove(png);
		QProcess p;
		p.setProcessEnvironment(env);
		p.start(QCoreApplication::applicationFilePath(), QStringList {"--render", c.dir, png, "--fake-data"} + c.extraArgs);
		auto finished = p.waitForFinished(120000);
		if (!finished) p.kill();
		auto code = finished ? p.exitCode() : -1;
		auto err = QString::fromUtf8(p.readAllStandardError());

		QProcess chk;
		chk.setProcessEnvironment(env);
		auto checkTarget = QFileInfo(c.dir).isFile() ? QFileInfo(c.dir).absolutePath() : c.dir;
		chk.start(QCoreApplication::applicationFilePath(), {"--check", checkTarget, "--json", outDir + "/" + c.name + ".diagnostics.json"});
		chk.waitForFinished(60000);

		auto ok = code == 0 && QFileInfo(png).isFile();
		if (!ok && c.required) failedRequired++;
		QJsonArray errLines;
		for (const auto& l: err.split('\n', Qt::SkipEmptyParts).mid(0, 50)) errLines.append(l.trimmed());
		results.append(QJsonObject {
		    {"name", c.name},
		    {"configDir", QDir::toNativeSeparators(c.dir)},
		    {"required", c.required},
		    {"pass", ok},
		    {"exitCode", code},
		    {"png", ok ? QJsonValue(QDir::toNativeSeparators(png)) : QJsonValue(QJsonValue::Null)},
		    {"checkExitCode", chk.exitCode()},
		    {"errors", errLines},
		});
		printOut(QString("%1 %2 (exit %3)").arg(ok ? "PASS" : (c.required ? "FAIL" : "INFO")).arg(c.name).arg(code));
	}

	QJsonObject root {
	    {"version", 1},
	    {"host", versionString()},
	    {"cases", results},
	    {"pass", failedRequired == 0 && !cases.isEmpty()},
	};
	writeJson(outDir + "/qmlhost-acceptance.json", QJsonDocument(root));
	return failedRequired == 0 && !cases.isEmpty() ? ExitOk : ExitProblems;
}

} // namespace qmlhost
