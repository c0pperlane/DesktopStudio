#pragma once

// DS-PATCH: new file (not upstream). Integration hooks used by Desktop Studio's QmlHost.
// Every hook is optional; when unset the vendored code behaves exactly like upstream.
// Implemented by qmlhost/src/host/*. Keep this header free of host types.

#include <functional>

#include <qbytearray.h>
#include <qdatetime.h>
#include <qlist.h>
#include <qrect.h>
#include <qstring.h>

class QImage;
class QScreen;
class QWindow;
class EngineGeneration;

namespace qs::ds {

struct LoadError {
	QString file; // as reported: config-relative ("@modules/bar/Bar.qml" style is NOT used), url or path
	int line = 0;
	int column = 0;
	QString message;
};

struct Hooks {
	// Screens (core/qmlscreen.cpp, core/qmlglobal.cpp)
	std::function<QList<QScreen*>(const QList<QScreen*>&)> filterScreens;
	std::function<QString(QScreen*)> screenName;
	std::function<QString(QScreen*)> screenModel;
	// Return true and fill the rect to override the screen's logical geometry.
	std::function<bool(QScreen*, QRect*)> screenGeometry;

	// Windows (window/proxywindow.cpp). Return true when the request was handled
	// (render mode keeps windows hidden but remembers that they want to be visible).
	std::function<bool(QWindow*, bool)> setWindowVisible;

	// Reload (core/rootwrapper.cpp)
	std::function<void(EngineGeneration*, bool isReload)> generationLoaded;
	std::function<void(const QList<LoadError>&, bool oldGenerationRunning)> loadFailed;
	bool exitOnInitialFailure = true;
	bool showReloadPopup = true;

	// Time source for SystemClock (core/clock.cpp)
	std::function<QDateTime()> now;

	// Synthesized Linux pseudo-files for FileView (io/fileview.cpp): /proc/meminfo, /etc/os-release...
	// Called from FileView's reader threads; return true and fill `data` to serve the path.
	std::function<bool(const QString& path, QByteArray* data)> pseudoFile;

	// Icons (core/iconimageprovider.cpp, core/qmlglobal.cpp): names the icon theme does not know
	// (Windows apps by id/exe name, file paths). Return true and fill `image` (size w x h).
	std::function<bool(const QString& name, int w, int h, QImage* image)> iconImage;
	std::function<bool(const QString& name)> iconExists;
};

Hooks& hooks();

// Helpers that apply the hooks (fall back to upstream behaviour).
QRect screenGeometry(QScreen* screen);
QDateTime currentDateTime();

} // namespace qs::ds
