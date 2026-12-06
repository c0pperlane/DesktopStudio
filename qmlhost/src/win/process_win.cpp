#include "process_win.hpp"

#include <memory>
#include <vector>

#include <qcoreapplication.h>
#include <qdir.h>
#include <qfileinfo.h>
#include <qloggingcategory.h>
#include <qmutex.h>
#include <qpointer.h>
#include <qset.h>
#include <qtimer.h>

#include <windows.h>

#include "host/qmllog.hpp"
#include "io/processcore.hpp"

Q_LOGGING_CATEGORY(logProc, "qmlhost.process", QtInfoMsg);

namespace qmlhost::process {

namespace {

CommandResolver gResolver; // NOLINT
QMutex gJobMutex;          // NOLINT
QList<HANDLE> gLingeringJobs; // NOLINT
QSet<QString> gWarnedCommands; // NOLINT

constexpr const char* kJobProperty = "_qmlhostJob";

void warnOnce(const QString& key, const QString& message) {
	{
		QMutexLocker lock(&gJobMutex);
		if (gWarnedCommands.contains(key)) return;
		gWarnedCommands.insert(key);
	}
	qCWarning(logProc).noquote() << message;
}

int graceMs() {
	bool ok = false;
	auto v = qEnvironmentVariableIntValue("QMLHOST_TERM_GRACE_MS", &ok);
	return ok && v >= 0 ? v : 800;
}

HANDLE jobOf(QProcess* process) {
	return reinterpret_cast<HANDLE>(process->property(kJobProperty).value<quintptr>());
}

void killJob(QProcess* process) {
	if (auto job = jobOf(process)) TerminateJobObject(job, 1);
	else process->kill();
}

// The job outlives the main process if grandchildren are still running; those die with the
// host (KILL_ON_JOB_CLOSE when the lingering handle is closed in shutdown()).
void releaseJob(HANDLE job) {
	JOBOBJECT_BASIC_ACCOUNTING_INFORMATION info {};
	if (QueryInformationJobObject(job, JobObjectBasicAccountingInformation, &info, sizeof(info), nullptr)
	    && info.ActiveProcesses > 0)
	{
		QMutexLocker lock(&gJobMutex);
		gLingeringJobs.append(job);
		return;
	}
	CloseHandle(job);
}

struct ExtStartup {
	STARTUPINFOEXW info {};
	std::vector<char> attrs;
	HANDLE job = nullptr;
	~ExtStartup() {
		if (!this->attrs.empty()) DeleteProcThreadAttributeList(this->info.lpAttributeList);
	}
};

QString shimDir(const QProcessEnvironment& env) {
	auto dir = env.value("QMLHOST_SHIM_DIR");
	if (dir.isEmpty() && env.contains("HOME")) dir = env.value("HOME") + "/bin";
	return dir;
}

void prepare(QProcess* process, QString& program, QList<QString>& arguments, bool detached) {
	auto env = process->processEnvironment();
	if (env.isEmpty()) env = QProcessEnvironment::systemEnvironment();

	// Shim dir first on PATH so `hyprctl`, `nmcli`... reach ds-shim when present.
	auto shims = shimDir(env);
	if (!shims.isEmpty() && QFileInfo(shims).isDir()) {
		auto native = QDir::toNativeSeparators(shims);
		auto path = env.value("PATH");
		if (!path.startsWith(native + ';', Qt::CaseInsensitive)) env.insert("PATH", native + ';' + path);
	}

	auto handled = false;
	if (gResolver) handled = gResolver(program, arguments, env);
	if (!handled) {
		auto r = resolve(program, arguments, env);
		if (r.kind == "missing") {
			warnOnce("missing:" + program, QStringLiteral("command not found on Windows: %1 (Process %2)")
			                                   .arg(program, QStringList(arguments).join(' ').left(120)));
		} else {
			program = r.program;
			arguments = r.args;
		}
	}
	process->setProcessEnvironment(env);

	if (detached) {
		process->setCreateProcessArgumentsModifier([](QProcess::CreateProcessArguments* args) {
			args->flags &= ~static_cast<DWORD>(CREATE_NEW_CONSOLE);
			args->flags |= CREATE_NO_WINDOW | CREATE_NEW_PROCESS_GROUP;
		});
		return;
	}

	auto* job = CreateJobObjectW(nullptr, nullptr);
	if (job != nullptr) {
		JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits {};
		limits.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
		SetInformationJobObject(job, JobObjectExtendedLimitInformation, &limits, sizeof(limits));
		process->setProperty(kJobProperty, QVariant::fromValue(reinterpret_cast<quintptr>(job)));
		QObject::connect(process, &QObject::destroyed, [job] { releaseJob(job); });
	}

	auto ext = std::make_shared<ExtStartup>();
	ext->job = job;
	process->setCreateProcessArgumentsModifier([ext](QProcess::CreateProcessArguments* args) {
		args->flags |= CREATE_NO_WINDOW | CREATE_NEW_PROCESS_GROUP;
		if (ext->job == nullptr) return;

		SIZE_T size = 0;
		InitializeProcThreadAttributeList(nullptr, 1, 0, &size);
		ext->attrs.resize(size);
		auto* list = reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(ext->attrs.data());
		if (!InitializeProcThreadAttributeList(list, 1, 0, &size)) {
			ext->attrs.clear();
			return;
		}
		if (!UpdateProcThreadAttribute(list, 0, PROC_THREAD_ATTRIBUTE_JOB_LIST, &ext->job, sizeof(HANDLE), nullptr, nullptr)) {
			DeleteProcThreadAttributeList(list);
			ext->attrs.clear();
			return;
		}

		ext->info.StartupInfo = *args->startupInfo;
		ext->info.StartupInfo.cb = sizeof(STARTUPINFOEXW);
		ext->info.lpAttributeList = list;
		args->startupInfo = &ext->info.StartupInfo;
		args->flags |= EXTENDED_STARTUPINFO_PRESENT;
	});

	// Fallback when the attribute could not be applied: assign right after start.
	QObject::connect(process, &QProcess::started, process, [process, ext] {
		if (ext->job == nullptr || !ext->attrs.empty()) return;
		auto* handle = OpenProcess(PROCESS_SET_QUOTA | PROCESS_TERMINATE, FALSE, static_cast<DWORD>(process->processId()));
		if (handle) {
			AssignProcessToJobObject(ext->job, handle);
			CloseHandle(handle);
		}
	});
}

void terminate(QProcess* process) {
	process->closeWriteChannel();
	process->terminate(); // WM_CLOSE: lets GUI programs exit cleanly
	QTimer::singleShot(graceMs(), process, [guard = QPointer<QProcess>(process)] {
		if (guard && guard->state() != QProcess::NotRunning) killJob(guard);
	});
}

void kill(QProcess* process) { killJob(process); }

void signal(QProcess* process, int sig) {
	switch (sig) {
	case 9: killJob(process); break;
	case 1:
	case 2:
	case 3:
	case 15: terminate(process); break;
	default:
		warnOnce(QStringLiteral("signal:%1").arg(sig),
		         QStringLiteral("Process.signal(%1) is not supported on Windows; ignored").arg(sig));
		break;
	}
}

void unparsedStderr(QProcess* process, const QList<QString>& command) {
	auto name = command.isEmpty() ? QString("process") : QFileInfo(command.first()).fileName();
	auto lines = std::make_shared<int>(0);
	QObject::connect(process, &QProcess::readyReadStandardError, process, [process, name, lines] {
		auto data = QString::fromUtf8(process->readAllStandardError());
		for (const auto& line: data.split('\n', Qt::SkipEmptyParts)) {
			if (++*lines > 200) return; // cap noisy processes
			QmlLog::instance().write(QtInfoMsg, "process", name + " stderr: " + line.trimmed());
		}
	});
}

} // namespace

QString findExecutable(const QString& name, const QProcessEnvironment& env) {
	auto exts = env.value("PATHEXT", ".COM;.EXE;.BAT;.CMD").split(';', Qt::SkipEmptyParts);
	auto hasExt = !QFileInfo(name).suffix().isEmpty();
	auto tryFile = [&](const QString& base) -> QString {
		if (hasExt && QFileInfo(base).isFile()) return QDir::fromNativeSeparators(base);
		for (const auto& ext: exts) {
			auto candidate = base + ext.toLower();
			if (QFileInfo(candidate).isFile()) return QDir::fromNativeSeparators(candidate);
		}
		return {};
	};

	if (name.contains('/') || name.contains('\\')) return tryFile(name);
	for (const auto& dir: env.value("PATH").split(';', Qt::SkipEmptyParts)) {
		auto found = tryFile(QDir(dir).filePath(name));
		if (!found.isEmpty()) return found;
	}
	return {};
}

QString findGitBash() {
	static const QString cached = [] {
		auto env = QProcessEnvironment::systemEnvironment();
		if (auto v = env.value("QMLHOST_BASH"); !v.isEmpty() && QFileInfo(v).isFile()) return v;
		QStringList candidates;
		for (auto var: {"ProgramFiles", "ProgramW6432", "ProgramFiles(x86)", "LOCALAPPDATA"}) {
			auto base = env.value(var);
			if (base.isEmpty()) continue;
			candidates << base + "/Git/bin/bash.exe" << base + "/Programs/Git/bin/bash.exe";
		}
		// git.exe on PATH -> <git>/../bin/bash.exe (or ../../bin for mingw64/bin)
		auto git = findExecutable("git", env);
		if (!git.isEmpty()) {
			auto dir = QFileInfo(git).absoluteDir();
			candidates << dir.filePath("../bin/bash.exe") << dir.filePath("bash.exe")
			           << dir.filePath("../../bin/bash.exe");
		}
		for (const auto& c: candidates) {
			if (QFileInfo(c).isFile()) return QDir::cleanPath(QDir::fromNativeSeparators(c));
		}
		return QString();
	}();
	return cached;
}

Resolution resolve(const QString& program, const QStringList& args, const QProcessEnvironment& env) {
	Resolution r {program, args, "path"};
	auto name = program;

	// /usr/bin/env foo ... -> foo ...
	if ((name == "/usr/bin/env" || name == "env") && !r.args.isEmpty()) {
		name = r.args.takeFirst();
	}
	// Absolute POSIX paths (/usr/bin/foo, /bin/sh) -> basename
	if (name.startsWith('/') && !QFileInfo(name).exists()) name = QFileInfo(name).fileName();

	auto base = QFileInfo(name).fileName().toLower();
	static const QStringList shells = {"bash", "sh", "zsh", "fish", "dash", "ksh"};
	if (shells.contains(base)) {
		auto bash = findGitBash();
		if (bash.isEmpty()) {
			r.kind = "missing";
			r.program = name;
			return r;
		}
		r.program = bash;
		r.kind = "bash";
		return r;
	}

	if (QFileInfo(name).isAbsolute() && QFileInfo(name).isFile()) {
		r.program = name;
		r.kind = "exe";
	} else {
		auto found = findExecutable(name, env);
		if (found.isEmpty()) {
			r.program = name;
			r.kind = "missing";
			return r;
		}
		r.program = found;
		r.kind = "exe";
	}

	auto suffix = QFileInfo(r.program).suffix().toLower();
	if (suffix == "cmd" || suffix == "bat") {
		r.args.prepend(QDir::toNativeSeparators(r.program));
		r.args.prepend("/c");
		r.args.prepend("/d");
		r.program = env.value("ComSpec", "C:/Windows/System32/cmd.exe");
		r.kind = "cmd";
	}
	return r;
}

void setCommandResolver(CommandResolver resolver) { gResolver = std::move(resolver); }

void install() {
	auto& hooks = qs::io::process::platformHooks();
	hooks.prepare = &prepare;
	hooks.terminate = &terminate;
	hooks.kill = &kill;
	hooks.signal = &signal;
	hooks.unparsedStderr = &unparsedStderr;
}

void shutdown() {
	QList<HANDLE> jobs;
	{
		QMutexLocker lock(&gJobMutex);
		jobs.swap(gLingeringJobs);
	}
	for (auto job: jobs) CloseHandle(job); // KILL_ON_JOB_CLOSE
}

} // namespace qmlhost::process
