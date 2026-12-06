#include "screens.hpp"

#include <algorithm>

#include <qguiapplication.h>
#include <qscreen.h>

#include "core/dshooks.hpp"

namespace qmlhost {

namespace {
ScreenConfig gConfig; // NOLINT

QHash<QString, QString> parseEnvOverrides() {
	QHash<QString, QString> map;
	for (const auto& pair: qEnvironmentVariable("QMLHOST_SCREEN_NAMES").split(';', Qt::SkipEmptyParts)) {
		auto i = pair.indexOf('=');
		if (i > 0) map.insert(pair.first(i).trimmed(), pair.sliced(i + 1).trimmed());
	}
	return map;
}
} // namespace

QString screenAlias(QScreen* screen) {
	if (screen == nullptr) return {};
	if (gConfig.fakeScreen) return gConfig.fakeName;
	if (auto it = gConfig.overrides.constFind(screen->name()); it != gConfig.overrides.constEnd())
		return it.value();

	auto screens = QGuiApplication::screens();
	std::ranges::stable_sort(screens, [](QScreen* a, QScreen* b) {
		auto ga = a->geometry();
		auto gb = b->geometry();
		if (ga.x() != gb.x()) return ga.x() < gb.x();
		return ga.y() < gb.y();
	});
	auto index = screens.indexOf(screen);
	return QStringLiteral("DP-%1").arg(index < 0 ? 1 : index + 1);
}

void installScreenHooks(const ScreenConfig& config) {
	gConfig = config;
	for (auto [k, v]: parseEnvOverrides().asKeyValueRange()) gConfig.overrides.insert(k, v);

	auto& hooks = qs::ds::hooks();
	hooks.screenName = [](QScreen* screen) { return screenAlias(screen); };
	hooks.screenModel = [](QScreen* screen) { return screen->name(); };

	if (gConfig.fakeScreen) {
		hooks.filterScreens = [](const QList<QScreen*>& screens) {
			auto* primary = QGuiApplication::primaryScreen();
			if (primary == nullptr && !screens.isEmpty()) primary = screens.first();
			return primary ? QList<QScreen*> {primary} : QList<QScreen*> {};
		};
		hooks.screenGeometry = [](QScreen*, QRect* rect) {
			*rect = gConfig.fakeGeometry;
			return true;
		};
	}
}

} // namespace qmlhost
