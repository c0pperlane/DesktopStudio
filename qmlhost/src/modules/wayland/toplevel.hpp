#pragma once
// Quickshell.Wayland ToplevelManager / Toplevel on Windows: the same taskbar-style windows as
// Quickshell.Hyprland's toplevels (desktop/desktopmodel.hpp). appId is the lowercase exe base name.
// activate() brings the window to the foreground (switching virtual desktop like Windows does),
// close() posts WM_CLOSE, maximized/minimized setters use ShowWindow, fullscreen maps to maximize.
// `HyprlandToplevel` attached to a Toplevel resolves to the matching Hyprland toplevel.

#include <qlist.h>
#include <qobject.h>
#include <qpointer.h>
#include <qqmlintegration.h>
#include <qrect.h>
#include <qstring.h>

#include "core/model.hpp"

namespace qmlhost::wayland {

class Toplevel: public QObject {
	Q_OBJECT;
	QML_ELEMENT;
	QML_UNCREATABLE("Toplevels must be acquired from the ToplevelManager.");
	Q_PROPERTY(QString appId READ appId NOTIFY appIdChanged);
	Q_PROPERTY(QString title READ title NOTIFY titleChanged);
	Q_PROPERTY(qmlhost::wayland::Toplevel* parent READ parentToplevel NOTIFY parentChanged);
	Q_PROPERTY(bool activated READ activated NOTIFY activatedChanged);
	Q_PROPERTY(QList<QObject*> screens READ screens NOTIFY screensChanged);
	Q_PROPERTY(bool maximized READ maximized WRITE setMaximized NOTIFY maximizedChanged);
	Q_PROPERTY(bool minimized READ minimized WRITE setMinimized NOTIFY minimizedChanged);
	Q_PROPERTY(bool fullscreen READ fullscreen WRITE setFullscreen NOTIFY fullscreenChanged);
	// Desktop Studio extra: the HWND (used by the HyprlandToplevel attached object).
	Q_PROPERTY(qulonglong _dsHwnd READ dsHwnd CONSTANT);

public:
	explicit Toplevel(quintptr hwnd, QObject* parent = nullptr): QObject(parent), hwnd(hwnd) {}

	[[nodiscard]] QString appId() const { return this->mAppId; }
	[[nodiscard]] QString title() const { return this->mTitle; }
	[[nodiscard]] Toplevel* parentToplevel() const { return this->mParent; }
	[[nodiscard]] bool activated() const { return this->mActivated; }
	[[nodiscard]] QList<QObject*> screens() const;
	[[nodiscard]] bool maximized() const { return this->mMaximized; }
	void setMaximized(bool v);
	[[nodiscard]] bool minimized() const { return this->mMinimized; }
	void setMinimized(bool v);
	[[nodiscard]] bool fullscreen() const { return this->mFullscreen; }
	void setFullscreen(bool v);
	[[nodiscard]] qulonglong dsHwnd() const { return this->hwnd; }

	Q_INVOKABLE void activate();
	Q_INVOKABLE void close();
	Q_INVOKABLE void fullscreenOn(QObject* screen);
	Q_INVOKABLE void setRectangle(QObject* window, QRect rect);
	Q_INVOKABLE void unsetRectangle();

	void sync(); // from the desktop model
	quintptr hwnd = 0;
	void setActivatedState(bool v);

signals:
	void closed();
	void appIdChanged();
	void titleChanged();
	void parentChanged();
	void activatedChanged();
	void screensChanged();
	void maximizedChanged();
	void minimizedChanged();
	void fullscreenChanged();

private:
	QString mAppId;
	QString mTitle;
	QPointer<Toplevel> mParent;
	int mMonitorId = -1;
	bool mActivated = false;
	bool mMaximized = false;
	bool mMinimized = false;
	bool mFullscreen = false;
};

// Process-wide toplevel list (GUI thread).
class ToplevelState: public QObject {
	Q_OBJECT;

public:
	static ToplevelState* instance();
	ObjectModel<Toplevel> toplevels {this};
	[[nodiscard]] Toplevel* activeToplevel() const { return this->mActive; }
	[[nodiscard]] Toplevel* find(quintptr hwnd) const;
	// find(), syncing first when the desktop model already has the window.
	Toplevel* findOrSync(quintptr hwnd);

signals:
	void activeToplevelChanged();

private:
	explicit ToplevelState(QObject* parent = nullptr);
	void sync();
	void syncActive();
	QPointer<Toplevel> mActive;
};

class ToplevelManagerQml: public QObject {
	Q_OBJECT;
	QML_NAMED_ELEMENT(ToplevelManager);
	QML_SINGLETON;
	Q_PROPERTY(UntypedObjectModel* toplevels READ toplevels CONSTANT);
	Q_PROPERTY(qmlhost::wayland::Toplevel* activeToplevel READ activeToplevel NOTIFY activeToplevelChanged);

public:
	explicit ToplevelManagerQml(QObject* parent = nullptr);
	[[nodiscard]] UntypedObjectModel* toplevels() const { return &ToplevelState::instance()->toplevels; }
	[[nodiscard]] Toplevel* activeToplevel() const { return ToplevelState::instance()->activeToplevel(); }

signals:
	void activeToplevelChanged();
};

} // namespace qmlhost::wayland
