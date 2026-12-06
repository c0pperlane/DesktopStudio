#pragma once
// Windows process layer for Quickshell's Process / execDetached (installed into the vendored
// io/processcore.hpp PlatformHooks):
//  - every non-detached Process runs in its own job object (KILL_ON_JOB_CLOSE), assigned
//    atomically at CreateProcess via PROC_THREAD_ATTRIBUTE_JOB_LIST; CREATE_NO_WINDOW so console
//    tools never flash a window;
//  - running = false: close stdin, WM_CLOSE (QProcess::terminate), then TerminateJobObject after
//    a grace period (QMLHOST_TERM_GRACE_MS, default 800);
//  - signal(): 9 kills the job, 1/2/3/15 terminate gracefully, others are ignored;
//  - detached processes get CREATE_NO_WINDOW instead of a new console, no job;
//  - unparsed stderr goes to logs\qml.log;
//  - command resolution: shim dir (QMLHOST_SHIM_DIR or $HOME/bin) first on PATH, PATHEXT lookup
//    for extensionless names, .cmd/.bat through cmd.exe, bash/sh/zsh/fish to Git for Windows
//    bash when installed, /usr/bin/x -> x. A custom resolver can run first (setCommandResolver).

#include <functional>

#include <qprocess.h>
#include <qstring.h>
#include <qstringlist.h>

namespace qmlhost::process {

// Return true when the resolver fully handled (rewrote) the command.
using CommandResolver = std::function<bool(QString& program, QStringList& args, QProcessEnvironment& env)>;

void install();
void setCommandResolver(CommandResolver resolver);

// Default resolution, exposed for --check and --self-test.
struct Resolution {
	QString program;
	QStringList args;
	QString kind; // "exe", "cmd", "bash", "missing", "path"
};
Resolution resolve(const QString& program, const QStringList& args, const QProcessEnvironment& env);

QString findGitBash();
QString findExecutable(const QString& name, const QProcessEnvironment& env);

// Kills every lingering job (called at exit).
void shutdown();

} // namespace qmlhost::process
