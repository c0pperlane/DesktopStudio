#pragma once
// Quickshell.Hyprland on Windows (C++ replacement of the former QML stubs).
//
//   Hyprland (singleton)  -> HyprlandIpcQml, per engine, backed by the process-wide HyprState
//   HyprlandWorkspace     -> a Windows virtual desktop (id = 1-based index, name = desktop name or id)
//   HyprlandMonitor       -> a screen, named with the ShellScreen alias scheme (DP-1, DP-2, ...)
//   HyprlandToplevel      -> a taskbar-style top-level window (address = HWND in hex, no 0x)
//   HyprlandEvent         -> synthesized socket2 events (see desktop/desktopmodel.hpp)
//   GlobalShortcut        -> RegisterHotKey via home\.config\qmlhost\shortcuts.json (globalshortcut.hpp)
//   HyprlandFocusGrab     -> mouse hook + foreground events (focusgrab.hpp)
//
// lastIpcObject mirrors `hyprctl -j` field names (clients/workspaces/monitors) with Windows values.
// Every workspace reports the focused monitor (virtual desktops span all monitors).

#include <qlist.h>
#include <qobject.h>
#include <qpointer.h>
#include <qqmlintegration.h>
#include <qstring.h>
#include <qvariant.h>

#include "core/model.hpp"

namespace qmlhost::hyprland {

class HyprlandWorkspace;
class HyprlandToplevel;

// Getter + change-checked setter + member (signals and Q_PROPERTY are written out for moc).
#define QMLHOST_PROP(Type, name, setter)                                                         \
public:                                                                                          \
	[[nodiscard]] Type name() const { return this->m_##name; }                                     \
	void setter(const Type& value) {                                                             \
		if (this->m_##name == value) return;                                                       \
		this->m_##name = value;                                                                    \
		emit this->name##Changed();                                                                \
	}                                                                                            \
                                                                                                 \
private:                                                                                         \
	Type m_##name {};

class HyprlandIpcEvent: public QObject {
	Q_OBJECT;
	QML_NAMED_ELEMENT(HyprlandEvent);
	QML_UNCREATABLE("HyprlandEvents cannot be created.");
	Q_PROPERTY(QString name READ name CONSTANT);
	Q_PROPERTY(QString data READ data CONSTANT);

public:
	HyprlandIpcEvent(QString name, QString data, QObject* parent = nullptr)
	    : QObject(parent), mName(std::move(name)), mData(std::move(data)) {}
	[[nodiscard]] QString name() const { return this->mName; }
	[[nodiscard]] QString data() const { return this->mData; }
	Q_INVOKABLE [[nodiscard]] QVector<QString> parse(qint32 argumentCount) const;

private:
	QString mName;
	QString mData;
};

class HyprlandMonitor: public QObject {
	Q_OBJECT;
	QML_ELEMENT;
	QML_UNCREATABLE("HyprlandMonitors must be retrieved from the HyprlandIpc object.");
	Q_PROPERTY(qint32 id READ id NOTIFY idChanged);
	Q_PROPERTY(QString name READ name NOTIFY nameChanged);
	Q_PROPERTY(QString description READ description NOTIFY descriptionChanged);
	Q_PROPERTY(qint32 x READ x NOTIFY xChanged);
	Q_PROPERTY(qint32 y READ y NOTIFY yChanged);
	Q_PROPERTY(qint32 width READ width NOTIFY widthChanged);
	Q_PROPERTY(qint32 height READ height NOTIFY heightChanged);
	Q_PROPERTY(qreal scale READ scale NOTIFY scaleChanged);
	Q_PROPERTY(QVariantMap lastIpcObject READ lastIpcObject NOTIFY lastIpcObjectChanged);
	Q_PROPERTY(qmlhost::hyprland::HyprlandWorkspace* activeWorkspace READ activeWorkspace NOTIFY activeWorkspaceChanged);
	Q_PROPERTY(bool focused READ focused NOTIFY focusedChanged);
	QMLHOST_PROP(qint32, id, setId);
	QMLHOST_PROP(QString, name, setName);
	QMLHOST_PROP(QString, description, setDescription);
	QMLHOST_PROP(qint32, x, setX);
	QMLHOST_PROP(qint32, y, setY);
	QMLHOST_PROP(qint32, width, setWidth);
	QMLHOST_PROP(qint32, height, setHeight);
	QMLHOST_PROP(qreal, scale, setScale);
	QMLHOST_PROP(QVariantMap, lastIpcObject, setLastIpcObject);
	QMLHOST_PROP(bool, focused, setFocused);

public:
	explicit HyprlandMonitor(QObject* parent = nullptr): QObject(parent) {}
	[[nodiscard]] HyprlandWorkspace* activeWorkspace() const { return this->mActiveWorkspace; }
	void setActiveWorkspace(HyprlandWorkspace* ws);

signals:
	void idChanged();
	void nameChanged();
	void descriptionChanged();
	void xChanged();
	void yChanged();
	void widthChanged();
	void heightChanged();
	void scaleChanged();
	void lastIpcObjectChanged();
	void activeWorkspaceChanged();
	void focusedChanged();

private:
	QPointer<HyprlandWorkspace> mActiveWorkspace;
};

class HyprlandWorkspace: public QObject {
	Q_OBJECT;
	QML_ELEMENT;
	QML_UNCREATABLE("HyprlandWorkspaces must be retrieved from the HyprlandIpc object.");
	Q_PROPERTY(QString address READ address NOTIFY addressChanged);
	Q_PROPERTY(qint32 id READ id NOTIFY idChanged);
	Q_PROPERTY(QString name READ name NOTIFY nameChanged);
	Q_PROPERTY(bool active READ active NOTIFY activeChanged);
	Q_PROPERTY(bool focused READ focused NOTIFY focusedChanged);
	Q_PROPERTY(bool urgent READ urgent NOTIFY urgentChanged);
	Q_PROPERTY(bool hasFullscreen READ hasFullscreen NOTIFY hasFullscreenChanged);
	Q_PROPERTY(QVariantMap lastIpcObject READ lastIpcObject NOTIFY lastIpcObjectChanged);
	Q_PROPERTY(qmlhost::hyprland::HyprlandMonitor* monitor READ monitor NOTIFY monitorChanged);
	Q_PROPERTY(UntypedObjectModel* toplevels READ toplevels CONSTANT);
	QMLHOST_PROP(QString, address, setAddress);
	QMLHOST_PROP(qint32, id, setId);
	QMLHOST_PROP(QString, name, setName);
	QMLHOST_PROP(bool, active, setActive);
	QMLHOST_PROP(bool, focused, setFocused);
	QMLHOST_PROP(bool, urgent, setUrgent);
	QMLHOST_PROP(bool, hasFullscreen, setHasFullscreen);
	QMLHOST_PROP(QVariantMap, lastIpcObject, setLastIpcObject);

public:
	explicit HyprlandWorkspace(QObject* parent = nullptr): QObject(parent), mToplevels(this) {}
	[[nodiscard]] HyprlandMonitor* monitor() const { return this->mMonitor; }
	void setMonitor(HyprlandMonitor* monitor);
	[[nodiscard]] UntypedObjectModel* toplevels() { return &this->mToplevels; }
	ObjectModel<HyprlandToplevel>& toplevelModel() { return this->mToplevels; }

	/// Activate the workspace (same as `Hyprland.dispatch("workspace <id>")`).
	Q_INVOKABLE void activate();

signals:
	void addressChanged();
	void idChanged();
	void nameChanged();
	void activeChanged();
	void focusedChanged();
	void urgentChanged();
	void hasFullscreenChanged();
	void lastIpcObjectChanged();
	void monitorChanged();
	void typeChanged();

private:
	QPointer<HyprlandMonitor> mMonitor;
	ObjectModel<HyprlandToplevel> mToplevels;
};

class HyprlandToplevel: public QObject {
	Q_OBJECT;
	QML_ELEMENT;
	QML_UNCREATABLE("HyprlandToplevels must be retrieved from the HyprlandIpc object.");
	QML_ATTACHED(qmlhost::hyprland::HyprlandToplevel);
	Q_PROPERTY(QString address READ address NOTIFY addressChanged);
	Q_PROPERTY(qmlhost::hyprland::HyprlandToplevel* handle READ handle NOTIFY handleChanged);
	Q_PROPERTY(QObject* wayland READ wayland NOTIFY waylandChanged);
	Q_PROPERTY(QObject* waylandHandle READ wayland NOTIFY waylandHandleChanged);
	Q_PROPERTY(QString title READ title NOTIFY titleChanged);
	Q_PROPERTY(bool activated READ activated NOTIFY activatedChanged);
	Q_PROPERTY(bool urgent READ urgent NOTIFY urgentChanged);
	Q_PROPERTY(QVariantMap lastIpcObject READ lastIpcObject NOTIFY lastIpcObjectChanged);
	Q_PROPERTY(qmlhost::hyprland::HyprlandWorkspace* workspace READ workspace NOTIFY workspaceChanged);
	Q_PROPERTY(qmlhost::hyprland::HyprlandMonitor* monitor READ monitor NOTIFY monitorChanged);
	QMLHOST_PROP(QString, address, setAddress);
	QMLHOST_PROP(QString, title, setTitle);
	QMLHOST_PROP(bool, activated, setActivated);
	QMLHOST_PROP(bool, urgent, setUrgent);
	QMLHOST_PROP(QVariantMap, lastIpcObject, setLastIpcObject);

public:
	explicit HyprlandToplevel(QObject* parent = nullptr): QObject(parent) {}
	[[nodiscard]] HyprlandToplevel* handle() { return this->m_address.isEmpty() ? nullptr : this; }
	[[nodiscard]] QObject* wayland() const;
	[[nodiscard]] HyprlandWorkspace* workspace() const { return this->mWorkspace; }
	void setWorkspace(HyprlandWorkspace* ws);
	[[nodiscard]] HyprlandMonitor* monitor() const { return this->mMonitor; }
	void setMonitor(HyprlandMonitor* monitor);

	quintptr hwnd = 0;

	static HyprlandToplevel* qmlAttachedProperties(QObject* object);

signals:
	void addressChanged();
	void handleChanged();
	void hyprlandHandleChanged();
	void waylandChanged();
	void waylandHandleChanged();
	void titleChanged();
	void activatedChanged();
	void urgentChanged();
	void lastIpcObjectChanged();
	void workspaceChanged();
	void monitorChanged();

private:
	QPointer<HyprlandWorkspace> mWorkspace;
	QPointer<HyprlandMonitor> mMonitor;
};

// HyprlandWindow attached object (opacity, opaque, visible, mask, window).
class HyprlandWindow: public QObject {
	Q_OBJECT;
	QML_ELEMENT;
	QML_UNCREATABLE("HyprlandWindow is an attached object.");
	QML_ATTACHED(qmlhost::hyprland::HyprlandWindow);
	Q_PROPERTY(QObject* window READ window CONSTANT);
	Q_PROPERTY(qreal opacity READ opacity WRITE setOpacity NOTIFY opacityChanged);
	Q_PROPERTY(bool opaque READ opaque WRITE setOpaque NOTIFY opaqueChanged);
	Q_PROPERTY(bool visible READ visible WRITE setVisible NOTIFY visibleChanged);
	Q_PROPERTY(QObject* mask READ mask WRITE setMask NOTIFY maskChanged);

public:
	explicit HyprlandWindow(QObject* parent = nullptr): QObject(parent), mWindow(parent) {}
	[[nodiscard]] QObject* window() const { return this->mWindow; }
	[[nodiscard]] qreal opacity() const { return this->mOpacity; }
	void setOpacity(qreal v);
	[[nodiscard]] bool opaque() const { return this->mOpaque; }
	void setOpaque(bool v);
	[[nodiscard]] bool visible() const { return this->mVisible; }
	void setVisible(bool v);
	[[nodiscard]] QObject* mask() const { return this->mMask; }
	void setMask(QObject* mask);

	static HyprlandWindow* qmlAttachedProperties(QObject* object);

signals:
	void opacityChanged();
	void opaqueChanged();
	void visibleChanged();
	void maskChanged();

private:
	QPointer<QObject> mWindow;
	qreal mOpacity = 1.0;
	bool mOpaque = false;
	bool mVisible = true;
	QPointer<QObject> mMask;
};

// Process-wide Hyprland state built from desktop::DesktopModel (GUI thread).
class HyprState: public QObject {
	Q_OBJECT;

public:
	static HyprState* instance();

	ObjectModel<HyprlandMonitor> monitors {this};
	ObjectModel<HyprlandWorkspace> workspaces {this};
	ObjectModel<HyprlandToplevel> toplevels {this};
	[[nodiscard]] HyprlandMonitor* focusedMonitor() const { return this->mFocusedMonitor; }
	[[nodiscard]] HyprlandWorkspace* focusedWorkspace() const { return this->mFocusedWorkspace; }
	[[nodiscard]] HyprlandToplevel* activeToplevel() const { return this->mActiveToplevel; }
	[[nodiscard]] HyprlandToplevel* toplevel(quintptr hwnd) const;
	[[nodiscard]] HyprlandWorkspace* workspace(int id) const;

	void syncAll();

	// A virtual desktop spans every monitor, a Hyprland workspace is on one. Each monitor's
	// activeWorkspace is therefore a per-monitor view of the current desktop `ws` (same id, name and
	// state; toplevels / hasFullscreen / lastIpcObject windows+hasfullscreen only for the windows on
	// that monitor), so a full-screen window on one monitor hides only that monitor's bar (caelestia:
	// `monitor.activeWorkspace.toplevels.some(t => t.lastIpcObject.fullscreen > 1)`). Pure (no model).
	static void syncMonitorView(HyprlandMonitor* monitor, HyprlandWorkspace* ws);

signals:
	void focusedMonitorChanged();
	void focusedWorkspaceChanged();
	void activeToplevelChanged();
	void rawEvent(const QString& name, const QString& data);

private:
	explicit HyprState(QObject* parent = nullptr);
	void syncMonitors();
	void syncWorkspaces();
	void syncToplevels();
	void syncToplevel(quintptr hwnd);
	void syncFocus();
	void updateWorkspaceToplevels();
	void flushEvents();

	QPointer<HyprlandMonitor> mFocusedMonitor;
	QPointer<HyprlandWorkspace> mFocusedWorkspace;
	QPointer<HyprlandToplevel> mActiveToplevel;
	QList<QPair<QString, QString>> pendingEvents;
	bool flushQueued = false;
};

class HyprlandIpcQml: public QObject {
	Q_OBJECT;
	QML_NAMED_ELEMENT(Hyprland);
	QML_SINGLETON;
	Q_PROPERTY(bool usingLua READ usingLua NOTIFY usingLuaChanged);
	Q_PROPERTY(QString requestSocketPath READ requestSocketPath CONSTANT);
	Q_PROPERTY(QString eventSocketPath READ eventSocketPath CONSTANT);
	Q_PROPERTY(qmlhost::hyprland::HyprlandMonitor* focusedMonitor READ focusedMonitor NOTIFY focusedMonitorChanged);
	Q_PROPERTY(qmlhost::hyprland::HyprlandWorkspace* focusedWorkspace READ focusedWorkspace NOTIFY focusedWorkspaceChanged);
	Q_PROPERTY(qmlhost::hyprland::HyprlandToplevel* activeToplevel READ activeToplevel NOTIFY activeToplevelChanged);
	Q_PROPERTY(UntypedObjectModel* monitors READ monitors CONSTANT);
	Q_PROPERTY(UntypedObjectModel* workspaces READ workspaces CONSTANT);
	Q_PROPERTY(UntypedObjectModel* toplevels READ toplevels CONSTANT);
	// Desktop Studio extras (not upstream): which backend provides the workspaces.
	Q_PROPERTY(QString backend READ backend CONSTANT);
	Q_PROPERTY(QString backendStatus READ backendStatus CONSTANT);

public:
	explicit HyprlandIpcQml(QObject* parent = nullptr);

	[[nodiscard]] bool usingLua() const { return false; }
	[[nodiscard]] QString requestSocketPath() const { return {}; }
	[[nodiscard]] QString eventSocketPath() const { return {}; }
	[[nodiscard]] HyprlandMonitor* focusedMonitor() const { return HyprState::instance()->focusedMonitor(); }
	[[nodiscard]] HyprlandWorkspace* focusedWorkspace() const { return HyprState::instance()->focusedWorkspace(); }
	[[nodiscard]] HyprlandToplevel* activeToplevel() const { return HyprState::instance()->activeToplevel(); }
	[[nodiscard]] UntypedObjectModel* monitors() const { return &HyprState::instance()->monitors; }
	[[nodiscard]] UntypedObjectModel* workspaces() const { return &HyprState::instance()->workspaces; }
	[[nodiscard]] UntypedObjectModel* toplevels() const { return &HyprState::instance()->toplevels; }
	[[nodiscard]] QString backend() const;
	[[nodiscard]] QString backendStatus() const;

	/// Execute a Hyprland dispatcher (classic `workspace 2` or Lua `hl.dsp.focus({workspace = 2})`).
	Q_INVOKABLE static void dispatch(const QString& request);
	Q_INVOKABLE static qmlhost::hyprland::HyprlandMonitor* monitorFor(QObject* screen);
	Q_INVOKABLE static void refreshMonitors();
	Q_INVOKABLE static void refreshWorkspaces();
	Q_INVOKABLE static void refreshToplevels();

signals:
	void rawEvent(qmlhost::hyprland::HyprlandIpcEvent* event);
	void usingLuaChanged();
	void focusedMonitorChanged();
	void focusedWorkspaceChanged();
	void activeToplevelChanged();
};

// dispatch.cpp: returns false (and logs once) for unsupported requests.
bool dispatchRequest(const QString& request);

} // namespace qmlhost::hyprland
