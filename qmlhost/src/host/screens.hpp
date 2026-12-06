#pragma once
// Screen name aliasing. Linux configs expect output names like "DP-1"/"eDP-1", Windows reports
// "\\.\DISPLAY1". ShellScreen.name gets a stable alias (initial screens ordered left-to-right,
// then top-to-bottom: DP-1, DP-2, ...; hot-plugged screens take the next unused DP-N without
// renumbering existing monitors), ShellScreen.model keeps the real platform name.
// Overrides: QMLHOST_SCREEN_NAMES="\\.\DISPLAY1=eDP-1;\\.\DISPLAY2=HDMI-A-1" or the
// shell.json "screenNames" object (same mapping).

#include <qhash.h>
#include <qlist.h>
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

// Pure, session-persistent deviceName -> alias registry (unit-tested in selftest_wm).
class ScreenAliasRegistry {
public:
	struct ScreenDesc {
		QString deviceName;
		QRect geometry;
	};

	void clear();
	void resetAssignments();
	void setOverrides(const QHash<QString, QString>& overrides);
	void sync(const QList<ScreenDesc>& currentScreens);
	QString aliasFor(const QString& deviceName, const QList<ScreenDesc>& currentScreens);
	[[nodiscard]] const QHash<QString, QString>& assignments() const { return this->mAssigned; }

private:
	QHash<QString, QString> mOverrides;
	QHash<QString, QString> mAssigned;
};

void installScreenHooks(const ScreenConfig& config);
QString screenAlias(QScreen* screen);
QString screenAliasForDevice(const QString& deviceName, const QList<ScreenAliasRegistry::ScreenDesc>& currentScreens);
void resetScreenAliases();

} // namespace qmlhost
