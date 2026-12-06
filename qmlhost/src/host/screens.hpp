#pragma once
// Screen name aliasing. Linux configs expect output names like "DP-1"/"eDP-1", Windows reports
// "\\.\DISPLAY1". ShellScreen.name gets a stable alias (screens ordered left-to-right, then
// top-to-bottom: DP-1, DP-2, ...), ShellScreen.model keeps the real platform name.
// Overrides: QMLHOST_SCREEN_NAMES="\\.\DISPLAY1=eDP-1;\\.\DISPLAY2=HDMI-A-1" or the
// shell.json "screenNames" object (same mapping).

#include <qhash.h>
#include <qrect.h>
#include <qstring.h>

class QScreen;

namespace qmlhost {

struct ScreenConfig {
	QHash<QString, QString> overrides; // real name -> alias
	// Render mode: expose only the primary screen, with this name and geometry.
	bool fakeScreen = false;
	QString fakeName = "DP-1";
	QRect fakeGeometry = QRect(0, 0, 1920, 1080);
};

void installScreenHooks(const ScreenConfig& config);
QString screenAlias(QScreen* screen);

} // namespace qmlhost
