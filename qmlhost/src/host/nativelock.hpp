#pragma once
// Native-lock takeover (run mode): while the running shell's lock screen is the lock
// (shell.json "lockMode": "shell") and "lockTakeover" is not false, Windows' own lock is turned off
// (src/win/locksettings.hpp lists the settings and how they are restored) and the shell's lock is
// shown instead on:
//   - Win+L (caught by the keyboard hook; Windows ignores it while DisableLockWorkstation is 1),
//   - sleep / hibernate (PBT_APMSUSPEND: locked before the machine sleeps, so it is up on resume),
//   - display off on Modern Standby machines (that is when such machines go to standby),
//   - console / remote disconnect and reconnect (user switching, Remote Desktop),
//   - the shell's own idle config (IdleMonitor, e.g. caelestia's 180 s "lock" timeout).
// The lock is requested like `loginctl lock-session` (the shell's SessionManager handler or
// `qs ipc call lock lock`). Windows' real sign-in is never bypassed: if a machine policy still
// locks Windows (see policyWarnings()), Windows' lock screen appears as before.
//
// Nothing happens under --render, in the self-test (QMLHOST_SHIM_DRYRUN), with QMLHOST_NO_POWER=1
// or QMLHOST_NO_LOCK_TAKEOVER=1.

#include <qjsonobject.h>
#include <qstring.h>
#include <qstringlist.h>

namespace qmlhost::nativelock {

// shell.json: lockMode "shell" (default) and "lockTakeover" not false (default true).
bool takeoverWanted(const QJsonObject& manifest);

enum class Event { WinL, Suspend, Resume, DisplayOff, DisplayOn, ConsoleConnect, ConsoleDisconnect, RemoteConnect, RemoteDisconnect, SessionLock, SessionUnlock };
// Events that show the shell's lock while the takeover is active.
bool locksOn(Event e, bool modernStandby);

// Read-only: machine policies that make Windows lock anyway (shown in the log).
QStringList policyWarnings();

// False under --render / self-test / QMLHOST_NO_POWER / QMLHOST_NO_LOCK_TAKEOVER.
bool allowedHere();

// Run mode: restores stale settings of a crashed host, then follows shell.json.
void start(const QString& shellDir);

} // namespace qmlhost::nativelock
