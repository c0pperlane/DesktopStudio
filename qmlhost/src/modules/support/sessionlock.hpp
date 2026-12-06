#pragma once
// WlSessionLock support (DesktopStudio.QmlHost.SessionLockHost), used by
// src/modules/wayland/WlSessionLock.qml.
//
// shell.json "lockMode":
//   "shell" (default): the shell's own lock surfaces ARE the lock UI. Every screen gets a
//     full-screen topmost surface (covering the taskbar) that is excluded from screen capture
//     (WDA_EXCLUDEFROMCAPTURE, so ScreencopyView sees the desktop underneath). While engaged a
//     WH_KEYBOARD_LL hook on its own thread swallows the Win keys, Alt+Tab, Alt+Esc, Alt+F4,
//     Alt+Space, Ctrl+Esc and Ctrl+Shift+Esc, and a 250 ms timer puts a lock surface back in
//     the foreground and on top when something else takes it. The lock ends only when the
//     config sets `locked = false` (after a successful PamContext). LockWorkStation is NOT
//     called. This is not a security boundary: Ctrl+Alt+Del (Task Manager, sign out) cannot be
//     blocked by a user process, and ending QmlHostCore.exe ends the lock.
//   "windows": the surfaces are shown, then LockWorkStation(); `locked` clears once Windows
//     reports the session unlocked (the previous behaviour).
//
// Nothing is hooked, no foreground is taken and Windows is never locked under --render,
// --self-test (QMLHOST_SHIM_DRYRUN=1), QMLHOST_NO_POWER=1 or QMLHOST_NO_LOCK_GUARD=1.

#include <array>
#include <functional>

#include <qimage.h>
#include <qjsonobject.h>
#include <qlist.h>
#include <qobject.h>
#include <qpointer.h>
#include <qqmlintegration.h>
#include <qstring.h>
#include <qtimer.h>

class QWindow;

namespace qmlhost {

// "shell" | "windows" from a shell.json object; unknown or missing values are "shell".
// `warning` (optional) gets a message for an unknown value.
QString parseLockMode(const QJsonObject& manifest, QString* warning = nullptr);

// Process-wide lock state, readable from any thread (other input hooks can consult it).
bool sessionLockEngaged();
// Pauses the foreground re-assert (Windows Hello prompt is up). Counted.
void sessionLockPauseGuard(bool pause);
// Ends the shell's lock without a password (GUI thread): every WlSessionLock sets locked = false.
// Used when Windows locked the session on its own (its sign-in already asked; a second lock after
// it would ask twice). Returns the number of WlSessionLock hosts asked.
int requestSessionUnlock(const QString& why);
// HWND of the first lock surface (0 when not locked); owner window for system prompts.
quintptr sessionLockOwnerWindow();
// When a surface cannot be excluded from capture (Windows before 10 2004), its monitor is
// snapshotted before the surface is shown; ScreencopyView takes it from here while locked.
QImage takeLockSnapshot(quintptr monitor);

// Failsafe (run mode): Ctrl+Alt+Shift+Q, on its own thread, force-releases every shell lock (hook,
// foreground guard, surfaces hidden), every HyprlandFocusGrab, and makes every full-screen window
// of this process click-through. If the GUI thread does not respond within 1 s, those windows are
// hidden from the failsafe thread instead.
void installLockFailsafe();
// GUI-thread handlers run by the failsafe (focus grabs register one). Thread-safe registration.
void registerEmergencyRelease(std::function<void()> handler);
// Runs the GUI-thread part of the failsafe now (also used by the self-test); returns the number
// of full-screen windows made click-through.
int emergencyRelease();

// Pure decision logic of the lock keyboard hook (self-tested with synthetic events).
// feed() returns true when the event must be swallowed. A key is swallowed on key-up only if
// its key-down was swallowed, so keys held before the lock never get stuck.
class LockKeyFilter {
public:
	bool feed(unsigned vk, bool down, bool altFlag);
	void reset();

private:
	std::array<bool, 256> held {};
	std::array<bool, 256> swallowed {};
};

class SessionLockHost: public QObject {
	Q_OBJECT;
	QML_ELEMENT;
	QML_SINGLETON;
	Q_PROPERTY(bool engaged READ engaged NOTIFY engagedChanged);

public:
	explicit SessionLockHost(QObject* parent = nullptr);
	~SessionLockHost() override;
	SessionLockHost(const SessionLockHost&) = delete;
	SessionLockHost& operator=(const SessionLockHost&) = delete;

	// "shell" | "windows": shell.json is re-read on every call (a change applies at the next lock).
	Q_INVOKABLE [[nodiscard]] QString lockMode() const;
	// True when guards (hook, foreground, LockWorkStation) may act (not render/test).
	Q_INVOKABLE [[nodiscard]] bool guardAllowed() const;
	// Before showing a surface: creates the native window and excludes it from capture.
	Q_INVOKABLE void prepareSurface(QObject* surface);
	// After the surfaces are visible (shell mode): keyboard hook + foreground re-assert.
	Q_INVOKABLE void engage(const QList<QObject*>& surfaces);
	// A surface created later (new monitor) joins an engaged lock.
	Q_INVOKABLE void addSurface(QObject* surface);
	Q_INVOKABLE void release();
	// Lock surface windows (from prepareSurface) that still exist and are visible; 0 after a
	// correct unlock. Native failsafe: release() hides any that are left.
	Q_INVOKABLE [[nodiscard]] int visibleSurfaceWindows() const;
	// True while the keyboard hook thread or the foreground timer of this lock is alive.
	[[nodiscard]] bool guardsAlive() const;
	// Self-test: starts and stops the lock keyboard hook thread (no foreground taken); true when the
	// thread is gone afterwards.
	bool selfTestHookCycle(QString* detail);

	[[nodiscard]] bool engaged() const { return this->mEngaged; }

	static QWindow* windowOf(QObject* surface);

signals:
	void engagedChanged();
	// requestSessionUnlock(): WlSessionLock.qml sets `locked = false`.
	void unlockRequested();

private slots:
	void onSurfaceWindowConnected();

private:
	static void applyExclusion(QWindow* w);
	void reassert();
	void startHook();
	void stopHook();

	void hideLeftoverSurfaces(bool log);

	bool mEngaged = false;
	QList<QPointer<QObject>> surfaces;
	QList<QPointer<QObject>> prepared; // every surface ever prepared, until it is gone
	QTimer timer;
	unsigned long hookThread = 0;
	void* hookThreadHandle = nullptr;
};

} // namespace qmlhost
