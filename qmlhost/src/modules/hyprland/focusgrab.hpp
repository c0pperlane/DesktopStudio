#pragma once
// Quickshell.Hyprland.HyprlandFocusGrab on Windows.
//
//   HyprlandFocusGrab { active: drawerOpen; windows: [ panel ]; onCleared: drawerOpen = false }
//
// While active, a mouse button pressed outside every listed window (WH_MOUSE_LL; the panel's input
// mask counts, so click-through areas are outside) or the foreground moving to a window that is not
// listed (EVENT_SYSTEM_FOREGROUND) clears the grab: `active` becomes false and cleared() is emitted.
// Keyboard focus itself comes from the panel (WlrLayershell.keyboardFocus, src/win/panelwindow.cpp).
// Under --render the grab keeps its value and never clears. Decisions: desktop/focusgrablogic.hpp.

#include <qlist.h>
#include <qobject.h>
#include <qpointer.h>
#include <qqmlintegration.h>

namespace qmlhost::hyprland {

class HyprlandFocusGrab: public QObject {
	Q_OBJECT;
	QML_ELEMENT;
	/// If the grab is active. Set to false (and cleared() emitted) when the grab is broken.
	Q_PROPERTY(bool active READ isActive WRITE setActive NOTIFY activeChanged);
	/// The windows (PanelWindow, FloatingWindow, PopupWindow, QsWindow.window) that keep the grab.
	Q_PROPERTY(QObjectList windows READ windows WRITE setWindows NOTIFY windowsChanged);

public:
	explicit HyprlandFocusGrab(QObject* parent = nullptr): QObject(parent) {}
	~HyprlandFocusGrab() override;
	Q_DISABLE_COPY_MOVE(HyprlandFocusGrab);

	[[nodiscard]] bool isActive() const { return this->mActive; }
	void setActive(bool active);
	[[nodiscard]] QObjectList windows() const;
	void setWindows(const QObjectList& windows);

	// From the process-wide watchers (GUI thread).
	void onPress(QPoint physicalPos);
	void onForeground(quintptr hwnd);
	// Failsafe (Ctrl+Alt+Shift+Q, support/sessionlock.hpp): clears every active grab.
	static void clearAll();

signals:
	void activeChanged();
	void windowsChanged();
	void cleared();

private:
	void start();
	void stop();
	void clear();

	bool mActive = false;
	QList<QPointer<QObject>> mWindows;
	quintptr fgAtStart = 0;
	qint64 startedAt = 0;
	bool clearing = false;
};

} // namespace qmlhost::hyprland
