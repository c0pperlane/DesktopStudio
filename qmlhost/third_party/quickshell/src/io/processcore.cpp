#include "processcore.hpp"

#include <qcontainerfwd.h>
#include <qhash.h>
#include <qprocess.h>
#include <qvariant.h>

#include "../core/common.hpp"

namespace qs::io::process {

void setupProcessEnvironment(
    QProcess* process,
    bool clear,
    const QHash<QString, QVariant>& envChanges
) {
	const auto& sysenv = qs::Common::INITIAL_ENVIRONMENT;
	auto env = clear ? QProcessEnvironment() : sysenv;

	for (auto& name: envChanges.keys()) {
		auto value = envChanges.value(name);
		if (!value.isValid()) continue;

		if (clear) {
			if (value.isNull()) {
				if (sysenv.contains(name)) env.insert(name, sysenv.value(name));
			} else env.insert(name, value.toString());
		} else {
			if (value.isNull()) env.remove(name);
			else env.insert(name, value.toString());
		}
	}

	process->setProcessEnvironment(env);
}

// DS-PATCH: platform process layer (see processcore.hpp).
PlatformHooks& platformHooks() {
	static PlatformHooks hooks; // NOLINT
	return hooks;
}

void platformPrepare(QProcess* process, QString& program, QList<QString>& arguments, bool detached) {
	if (platformHooks().prepare) platformHooks().prepare(process, program, arguments, detached);
}

void platformTerminate(QProcess* process) {
	if (platformHooks().terminate) platformHooks().terminate(process);
	else process->terminate();
}

void platformKill(QProcess* process) {
	if (platformHooks().kill) platformHooks().kill(process);
	else process->kill();
}

void platformUnparsedStderr(QProcess* process, const QList<QString>& command) {
	if (platformHooks().unparsedStderr) platformHooks().unparsedStderr(process, command);
	else process->closeReadChannel(QProcess::StandardError);
}

void platformSignal(QProcess* process, int signal) {
	if (platformHooks().signal) platformHooks().signal(process, signal);
	else if (signal == 9) process->kill();
	else process->terminate();
}

} // namespace qs::io::process
