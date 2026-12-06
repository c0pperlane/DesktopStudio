#pragma once
// Windows replacement for caelestia's SessionManager (upstream: logind over the system D-Bus).
// Same QML API. Power actions go through the clearly named functions in sessionmanager.cpp
// (ExitWindowsEx / SetSuspendState / InitiateShutdownW) and are refused while QmlHost renders
// or self-tests (QMLHOST_RENDER=1, QMLHOST_NO_POWER=1), so tests can never trigger them.

#include <qobject.h>
#include <qqmlintegration.h>
#include <qstring.h>
#include <qstringlist.h>
#include <qvariant.h>

namespace caelestia::shell::services {

class SessionManager : public QObject {
    Q_OBJECT
    QML_ELEMENT
    QML_SINGLETON

public:
    explicit SessionManager(QObject* parent = nullptr);

    Q_INVOKABLE void logout();
    Q_INVOKABLE void suspend();
    Q_INVOKABLE void suspendThenHibernate();
    Q_INVOKABLE void hibernate();
    Q_INVOKABLE void poweroff();
    Q_INVOKABLE void reboot();

    Q_INVOKABLE bool exec(const QStringList& command);

signals:
    void aboutToSleep();
    void resumed();
    void lockRequested();
    void unlockRequested();
};

} // namespace caelestia::shell::services
