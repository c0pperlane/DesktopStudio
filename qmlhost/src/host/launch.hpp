#pragma once
// QmlHost launch sequence: a Windows fork of upstream src/launch/launch.cpp.
// Reads root-file pragmas, maps HOME/XDG_* and the Quickshell data/state/cache dirs onto the
// CONTRACT shell folder (<shellDir>\home), names the IPC pipe, creates the application and the
// RootWrapper (upstream generations + hot reload), then runs either --run or --render.

#include <qhash.h>
#include <qjsonobject.h>
#include <qlist.h>
#include <qsize.h>
#include <qstring.h>

#include "core/dshooks.hpp"

namespace qmlhost {

struct Pragmas {
	bool useQApplication = false;
	bool nativeTextRendering = false;
	bool desktopSettingsAware = true;
	bool useSystemStyle = false;
	bool dropExpensiveFonts = false;
	QString iconTheme;
	QString appId;
	QString shellId;
	QString dataDir;
	QString stateDir;
	QString cacheDir;
	QList<QPair<QString, QString>> env;
	QList<QPair<QString, QString>> defaultEnv;
	QStringList unknown;
	QString error;
};

// Parses `//@ pragma` lines before the first import (same rules as upstream).
Pragmas readPragmas(const QString& rootFile);

struct HostOptions {
	enum Mode { Run, Render, App } mode = Run;

	QString shellDir;  // --run: the CONTRACT shell folder (may be empty for --render)
	QString configDir; // folder holding the entry file
	QString entry = QStringLiteral("shell.qml");
	QString homeDir;   // fake HOME
	QString shellId;   // from shell.json, else derived from the path
	bool usePalette = false; // shell.json "usePalette" (or --use-palette): export the DS palette

	// --run
	qint64 parentPid = 0;
	QString stopEvent;
	bool force = false;

	// --render
	QString outPng;
	QSize size = QSize(1920, 1080);
	bool fakeData = false;
	int settleMs = 1500;
	qint64 clockMs = -1; // fixed SystemClock time (epoch ms); -1 = default sample time
	QString screenName = QStringLiteral("DP-1");
	// --background <image path | #rrggbb | gradient:#top,#bottom>: canvas backdrop (default transparent)
	QString background;
	// --ipc "target function args..." (repeatable): IpcHandler calls run after the settle time;
	// the scene settles again before capture.
	QStringList ipcCalls;
	// --type "text" (repeatable): typed into the focused text field (else the first visible
	// TextInput) after the --ipc calls; the scene settles again after each.
	QStringList typeTexts;
	// --idle-probe <ms> [--idle-report out.json]: after the capture, count idle frames (perf.hpp).
	int idleProbeMs = 0;
	QString idleReport;

	// --run --perf-report [seconds] (or QMLHOST_PERF_REPORT): frame report at info level.
	int perfReportSeconds = 0;
};

// Runs the host until it stops. Returns the process exit code.
int runHost(HostOptions& options);

// render.cpp: grabs every window that wants to be visible, composites by layer, saves the PNG.
int renderCapture(const HostOptions& options);
// render.cpp: runs one --ipc call against the current generation; false (and a message on
// stderr) when the target/function is missing or the arguments do not parse.
bool renderIpcCall(const QString& call);
// render.cpp: sends `text` as key events to the focused TextInput/TextEdit (or the first visible
// one); "{Enter}", "{Escape}", "{Tab}", "{Backspace}", "{Down}", "{Up}" are keys.
bool renderTypeText(const QString& text);

// fonts.cpp: registers fonts shipped with a shell (<configDir>\**\*.ttf|otf, <home>\.local\share\fonts,
// <home>\.fonts) and any QMLHOST_FONT_DIRS (';'-separated). Returns the number of font files loaded.
int loadShellFonts(const QString& configDir, const QString& homeDir);

// shadercache.cpp: bakes *.frag/*.vert shipped in the config into <home>\.cache\qmlhost-qsb\ with
// HLSL/GLSL/MSL/SPIR-V, and redirects .qsb URLs under the config to the baked copies.
void installShaderCache(const QString& configDir, const QString& homeDir);

// compatoverlay.cpp: per-config compat overlays (embedded :/qmlhost/overlays/*.json) applied to a
// copy of a config. --apply-compat is the CLI; acceptance uses applyCompatOverlays directly.
struct CompatResult {
	QStringList overlays; // matching overlay ids
	int applied = 0;      // patched now (or would be, with dryRun)
	int unchanged = 0;    // already applied / not needed on this Qt
	int failed = 0;       // anchor not found, file missing, write failed
	QStringList lines;
	QJsonObject report;
};
CompatResult applyCompatOverlays(const QString& configDir, bool dryRun = false);
int runApplyCompat(const QStringList& args);

// watchdog.cpp: QMLHOST_WATCHDOG=<s> prints the GUI thread stack when it stalls (debug aid).
void installWatchdog();

// Other modes (argument lists exclude the mode flag itself).
// qmllstooling.cpp: qmldir files for `import qs.*` under <vfsDir>/qs (editors / qmlls).
int writeQmllsTooling(const QString& configDir, const QString& vfsDir);
int runCheck(const QStringList& args);      // check.cpp
int runSelfTest(const QStringList& args);   // selftest.cpp
int runAcceptance(const QStringList& args); // acceptance.cpp

} // namespace qmlhost
