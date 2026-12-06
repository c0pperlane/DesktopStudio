// DS-PATCH: new file (not upstream). See dshooks.hpp.
#include "dshooks.hpp"

#include <qscreen.h>

namespace qs::ds {

Hooks& hooks() {
	static Hooks instance; // NOLINT
	return instance;
}

QRect screenGeometry(QScreen* screen) {
	if (screen == nullptr) return {};
	QRect rect;
	if (hooks().screenGeometry && hooks().screenGeometry(screen, &rect)) return rect;
	return screen->geometry();
}

QDateTime currentDateTime() {
	if (hooks().now) return hooks().now();
	return QDateTime::currentDateTime();
}

} // namespace qs::ds
