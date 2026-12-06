#pragma once
// Quickshell.Wayland IdleMonitor / IdleInhibitor on Windows.
//
//   IdleMonitor:   isIdle from GetLastInputInfo. Each enabled monitor checks again when its
//                  timeout could next expire (at most every 5 s, at least 250 ms apart), and
//                  every 250 ms while idle so activity is noticed quickly. respectInhibitors
//                  honours this process's enabled IdleInhibitors.
//   IdleInhibitor: while enabled with a non-null window (upstream rule), the GUI thread holds
//                  SetThreadExecutionState(ES_CONTINUOUS | ES_SYSTEM_REQUIRED |
//                  ES_DISPLAY_REQUIRED); released when the last inhibitor goes away.
// --render: monitors never report idle and inhibitors do not touch the execution state, so
// renders stay deterministic.

#include <qobject.h>
#include <qpointer.h>
#include <qqmlintegration.h>
#include <qtimer.h>

namespace qmlhost::wayland {

class IdleInhibitor: public QObject {
	Q_OBJECT;
	QML_ELEMENT;
	Q_PROPERTY(bool enabled READ enabled WRITE setEnabled NOTIFY enabledChanged);
	Q_PROPERTY(QObject* window READ window WRITE setWindow NOTIFY windowChanged);

public:
	explicit IdleInhibitor(QObject* parent = nullptr): QObject(parent) {}
	~IdleInhibitor() override;
	IdleInhibitor(const IdleInhibitor&) = delete;
	IdleInhibitor& operator=(const IdleInhibitor&) = delete;

	[[nodiscard]] bool enabled() const { return this->mEnabled; }
	void setEnabled(bool enabled);
	[[nodiscard]] QObject* window() const { return this->mWindow; }
	void setWindow(QObject* window);

	// Number of active inhibitors in this process.
	static int activeCount();

signals:
	void enabledChanged();
	void windowChanged();

private:
	void update();

	bool mEnabled = false;
	QPointer<QObject> mWindow;
	bool mActive = false;
};

class IdleMonitor: public QObject {
	Q_OBJECT;
	QML_ELEMENT;
	Q_PROPERTY(bool enabled READ enabled WRITE setEnabled NOTIFY enabledChanged);
	Q_PROPERTY(qreal timeout READ timeout WRITE setTimeout NOTIFY timeoutChanged);
	Q_PROPERTY(bool respectInhibitors READ respectInhibitors WRITE setRespectInhibitors NOTIFY respectInhibitorsChanged);
	Q_PROPERTY(bool isIdle READ isIdle NOTIFY isIdleChanged);

public:
	explicit IdleMonitor(QObject* parent = nullptr);

	[[nodiscard]] bool enabled() const { return this->mEnabled; }
	void setEnabled(bool enabled);
	[[nodiscard]] qreal timeout() const { return this->mTimeout; }
	void setTimeout(qreal timeout);
	[[nodiscard]] bool respectInhibitors() const { return this->mRespectInhibitors; }
	void setRespectInhibitors(bool respect);
	[[nodiscard]] bool isIdle() const { return this->mIdle; }

	// Milliseconds since the last user input (session-wide).
	static quint64 idleMs();

signals:
	void enabledChanged();
	void timeoutChanged();
	void respectInhibitorsChanged();
	void isIdleChanged();

private:
	void check();

	bool mEnabled = true;
	qreal mTimeout = 0;
	bool mRespectInhibitors = true;
	bool mIdle = false;
	QTimer mTimer;
};

} // namespace qmlhost::wayland
