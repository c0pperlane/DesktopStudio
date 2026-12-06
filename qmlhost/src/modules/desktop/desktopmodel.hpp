#pragma once
// DesktopModel: the process-wide view of workspaces, top-level windows and focus that backs
// Quickshell.Hyprland and Quickshell.Wayland's ToplevelManager on Windows.
//
//  - workspaces: WorkspaceBackend (virtual desktops, or a single workspace);
//  - windows: EnumWindows filtered like the taskbar (visible, root, owner-less or WS_EX_APPWINDOW,
//    not a tool window, not cloaked except by the shell for windows on another desktop),
//    kept current by SetWinEventHook (create/destroy/show/hide/name/cloak/foreground/minimize)
//    on the GUI thread (WINEVENT_OUTOFCONTEXT, so callbacks arrive through the message loop);
//  - rawEvent(name, data): synthesized Hyprland socket2 lines (workspace>>, workspacev2>>,
//    activewindow>>, activewindowv2>>, openwindow>>, closewindow>>, movewindow>>, windowtitle>>,
//    focusedmon>>, createworkspace>>, destroyworkspace>>, ...).
//
// Under --fake-data the model holds fixed sample data and never touches the system. Under --render
// (without fake data) it reads live state but refuses every action that changes it.

#include <memory>

#include <qelapsedtimer.h>
#include <qhash.h>
#include <qlist.h>
#include <qobject.h>
#include <qrect.h>
#include <qstring.h>
#include <qtimer.h>

#include "workspaces.hpp"

class QScreen;

namespace qmlhost::desktop {

struct WindowInfo {
	quintptr hwnd = 0;
	QString title;
	QString appClass;   // lowercase exe base name ("firefox"), the Hyprland "class"
	QString winClass;   // Win32 window class
	QString exePath;
	quint32 pid = 0;
	QRect rect;         // DWM frame bounds (physical pixels)
	bool minimized = false;
	bool maximized = false;
	bool fullscreen = false;
	int workspace = 0;  // workspace id; -1 = on every workspace
	QString monitor;    // monitor alias ("DP-1")
	int monitorId = 0;
	bool urgent = false;

	bool operator==(const WindowInfo& o) const = default;
};

struct MonitorInfo {
	int id = 0;
	QString name;        // alias, same scheme as ShellScreen.name
	QString description; // real device name (\\.\DISPLAY1)
	QRect geometry;
	qreal scale = 1;
	QRect physicalGeometry;
	qreal refreshRate = 60.0;
	bool operator==(const MonitorInfo& o) const = default;
};

class DesktopModel: public QObject {
	Q_OBJECT;

public:
	// Created on first use; lives on the GUI thread until exit.
	static DesktopModel* instance();

	[[nodiscard]] const QList<WorkspaceInfo>& workspaces() const { return this->mWorkspaces; }
	[[nodiscard]] int currentWorkspace() const { return this->mCurrent; }
	[[nodiscard]] const QList<quintptr>& windowOrder() const { return this->mOrder; }
	[[nodiscard]] const WindowInfo* window(quintptr hwnd) const;
	[[nodiscard]] quintptr activeWindow() const { return this->mActive; }
	[[nodiscard]] const QList<MonitorInfo>& monitors() const { return this->mMonitors; }
	[[nodiscard]] int focusedMonitor() const { return this->mFocusedMonitor; } // monitor id
	void setFocusedMonitor(int id);
	[[nodiscard]] QString backendKind() const;
	[[nodiscard]] QString backendStatus() const { return this->mStatus; }
	[[nodiscard]] bool isFake() const { return this->mFake; }
	[[nodiscard]] bool isSwitchRecent(qint64 windowMs = 350) const;

	// Actions (refused under --render without fake data). Return false when not done.
	bool switchWorkspace(int id);
	// Workspace `id` exists afterwards (virtual desktops are appended on demand, up to 10).
	bool ensureWorkspace(int id);
	bool moveWindow(quintptr hwnd, int id);
	// Any top-level window, tracked or not (hidden tray windows): LaunchFollow. Same refusals.
	bool moveAnyWindow(quintptr hwnd, int id);
	bool pinWindow(quintptr hwnd);
	bool moveWindowToCurrentDesktop(quintptr hwnd);
	// Backend query (not the cached model state): workspace of any top-level window, see
	// WorkspaceBackend::windowWorkspace; the current workspace right now.
	int workspaceOf(quintptr hwnd);
	int liveCurrentWorkspace();
	bool focusWindow(quintptr hwnd);
	bool closeWindow(quintptr hwnd);
	bool setMinimized(quintptr hwnd, bool minimized);
	bool setMaximized(quintptr hwnd, bool maximized);

	void refreshWorkspaces();
	void refreshWindows();
	void refreshMonitors();

signals:
	void workspacesChanged();
	void currentWorkspaceChanged();
	void windowAdded(quintptr hwnd);
	void windowRemoved(quintptr hwnd);
	void windowChanged(quintptr hwnd);
	void activeWindowChanged();
	void monitorsChanged();
	void focusedMonitorChanged();
	void explorerRestarted();
	void rawEvent(const QString& name, const QString& data);

private:
	explicit DesktopModel(QObject* parent = nullptr);
	void initFake();
	void initLive();
	void scheduleWindows(int ms = 30);
	void onTaskbarCreated();
	void handleExplorerRestarted();
	void onWinEvent(unsigned long event, quintptr hwnd);
	bool readWindow(quintptr hwnd, WindowInfo& out);
	void updateActive(quintptr hwnd);
	void updateFocusedMonitor();
	void watchScreen(QScreen* s);
	void onScreenChanged();
	[[nodiscard]] bool actionsAllowed(const char* what) const;
	[[nodiscard]] QString workspaceName(int id) const;
	int monitorIdFor(quintptr hwnd, QString* alias) const;

	bool mFake = false;
	std::unique_ptr<WorkspaceBackend> backend;
	QString mStatus;
	QList<WorkspaceInfo> mWorkspaces;
	int mCurrent = 1;
	QList<quintptr> mOrder;
	QHash<quintptr, WindowInfo> mWindows;
	quintptr mActive = 0;
	QList<MonitorInfo> mMonitors;
	int mFocusedMonitor = 0;
	QTimer windowsTimer;
	QTimer wsFallbackTimer;
	QTimer explorerReconnectTimer;
	QElapsedTimer mLastSwitchTimer;
	void* mEventHwnd = nullptr;
	QList<void*> hooks;
	QHash<quint32, QString> exeCache;

public:
	// WinEvent hook / broadcast window entries (GUI thread).
	void handleWinEvent(unsigned long event, quintptr hwnd) { this->onWinEvent(event, hwnd); }
	void handleTaskbarCreated() { this->onTaskbarCreated(); }
	void handleDisplayChange() { this->onScreenChanged(); }
};

} // namespace qmlhost::desktop
