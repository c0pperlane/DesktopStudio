// Windows SessionManager (see sessionmanager.hpp). Upstream maps the same keywords to logind.
#include "sessionmanager.hpp"

#include <functional>

#include <qhash.h>
#include <qpointer.h>
#include <qloggingcategory.h>
#include <qtenvironmentvariables.h>

#include <windows.h>
// windows.h first
#include <powrprof.h>

namespace qmlhost::commands {
void setSessionLockHandler(std::function<bool()> handler); // src/commands (loginctl lock-session)
}

namespace {

Q_LOGGING_CATEGORY(lcSessionManager, "caelestia.services.sessionmanager", QtInfoMsg)

// Tests and renders must never log out or power off the machine.
bool powerActionsBlocked(const char* what) {
	if (qEnvironmentVariableIntValue("QMLHOST_RENDER") != 0 || qEnvironmentVariableIntValue("QMLHOST_NO_POWER") != 0) {
		qCInfo(lcSessionManager) << "Refusing power action" << what << "(render/test mode)";
		return true;
	}
	return false;
}

bool enableShutdownPrivilege() {
	HANDLE token = nullptr;
	if (!OpenProcessToken(GetCurrentProcess(), TOKEN_ADJUST_PRIVILEGES | TOKEN_QUERY, &token)) return false;
	TOKEN_PRIVILEGES tp {};
	tp.PrivilegeCount = 1;
	tp.Privileges[0].Attributes = SE_PRIVILEGE_ENABLED;
	auto ok = LookupPrivilegeValueW(nullptr, SE_SHUTDOWN_NAME, &tp.Privileges[0].Luid) &&
	          AdjustTokenPrivileges(token, FALSE, &tp, 0, nullptr, nullptr) && GetLastError() == ERROR_SUCCESS;
	CloseHandle(token);
	return ok;
}

// ---- the only functions that touch the session/power state --------------------------------
void winLogOff() { ExitWindowsEx(EWX_LOGOFF, SHTDN_REASON_FLAG_PLANNED); }
void winSleep(bool hibernate) {
	enableShutdownPrivilege();
	SetSuspendState(hibernate ? TRUE : FALSE, FALSE, FALSE);
}
void winShutdown(bool restart) {
	enableShutdownPrivilege();
	InitiateShutdownW(nullptr, nullptr, 0, restart ? SHUTDOWN_RESTART : SHUTDOWN_POWEROFF,
	    SHTDN_REASON_MAJOR_OTHER | SHTDN_REASON_FLAG_PLANNED);
}

} // namespace

namespace caelestia::shell::services {

using Qt::StringLiterals::operator""_s;

SessionManager::SessionManager(QObject* parent)
    : QObject(parent) {
	// `loginctl lock-session` from the shell (launcher "Lock", idle actions) -> lockRequested,
	// like logind's Lock signal on Linux.
	QPointer<SessionManager> self(this);
	qmlhost::commands::setSessionLockHandler([self]() {
		if (!self) return false;
		QMetaObject::invokeMethod(self.data(), &SessionManager::lockRequested, Qt::QueuedConnection);
		return true;
	});
}

void SessionManager::logout() {
	if (!powerActionsBlocked("logout")) winLogOff();
}

void SessionManager::suspend() {
	if (powerActionsBlocked("suspend")) return;
	emit aboutToSleep();
	winSleep(false);
	emit resumed();
}

void SessionManager::suspendThenHibernate() {
	// No direct equivalent; Windows' own hibernate-after timeout applies to a normal sleep.
	suspend();
}

void SessionManager::hibernate() {
	if (powerActionsBlocked("hibernate")) return;
	emit aboutToSleep();
	winSleep(true);
	emit resumed();
}

void SessionManager::poweroff() {
	if (!powerActionsBlocked("poweroff")) winShutdown(false);
}

void SessionManager::reboot() {
	if (!powerActionsBlocked("reboot")) winShutdown(true);
}

bool SessionManager::exec(const QStringList& command) {
	if (command.isEmpty()) return false;

	static const QHash<QString, void (SessionManager::*)()> k_cmds = {
	    {u"logout"_s, &SessionManager::logout},
	    {u"suspend"_s, &SessionManager::suspend},
	    {u"suspendthenhibernate"_s, &SessionManager::suspendThenHibernate},
	    {u"hibernate"_s, &SessionManager::hibernate},
	    {u"poweroff"_s, &SessionManager::poweroff},
	    {u"reboot"_s, &SessionManager::reboot},
	};

	auto cmd = command.first();
	if ((cmd == u"systemctl"_s || cmd == u"loginctl"_s) && command.size() == 2) cmd = command.at(1);
	if (cmd == u"loginctl"_s && command.size() == 3 && command.at(1) == u"terminate-user"_s && command.at(2).isEmpty())
		cmd = u"logout"_s;
	cmd = cmd.remove(u'-').remove(u'_').toLower();

	const auto methodPtr = k_cmds.value(cmd, nullptr);
	if (!methodPtr) return false;
	(this->*methodPtr)();
	return true;
}

} // namespace caelestia::shell::services
