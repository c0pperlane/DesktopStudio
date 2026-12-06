#include "screens.hpp"

#include <algorithm>

#include <qguiapplication.h>
#include <qscreen.h>
#include <qset.h>

#include "core/dshooks.hpp"

namespace qmlhost {

namespace {
ScreenConfig gConfig;        // NOLINT
ScreenAliasRegistry gRegistry; // NOLINT

QHash<QString, QString> parseEnvOverrides() {
	QHash<QString, QString> map;
	for (const auto& pair: qEnvironmentVariable("QMLHOST_SCREEN_NAMES").split(';', Qt::SkipEmptyParts)) {
		auto i = pair.indexOf('=');
		if (i > 0) map.insert(pair.first(i).trimmed(), pair.sliced(i + 1).trimmed());
	}
	return map;
}
} // namespace

void ScreenAliasRegistry::clear() {
	this->mOverrides.clear();
	this->mAssigned.clear();
}

void ScreenAliasRegistry::resetAssignments() { this->mAssigned.clear(); }

void ScreenAliasRegistry::setOverrides(const QHash<QString, QString>& overrides) { this->mOverrides = overrides; }

void ScreenAliasRegistry::sync(const QList<ScreenDesc>& currentScreens) {
	auto sorted = currentScreens;
	std::ranges::stable_sort(sorted, [](const ScreenDesc& a, const ScreenDesc& b) {
		if (a.geometry.x() != b.geometry.x()) return a.geometry.x() < b.geometry.x();
		if (a.geometry.y() != b.geometry.y()) return a.geometry.y() < b.geometry.y();
		return a.deviceName.compare(b.deviceName, Qt::CaseInsensitive) < 0;
	});
	QSet<QString> used;
	for (const auto& v: this->mOverrides)
		if (!v.isEmpty()) used.insert(v);
	for (const auto& v: this->mAssigned)
		if (!v.isEmpty()) used.insert(v);

	for (const auto& s: sorted) {
		if (s.deviceName.isEmpty()) continue;
		if (this->mOverrides.contains(s.deviceName)) continue;
		if (this->mAssigned.contains(s.deviceName)) continue;
		int n = 1;
		QString cand;
		do {
			cand = QStringLiteral("DP-%1").arg(n++);
		} while (used.contains(cand));
		this->mAssigned.insert(s.deviceName, cand);
		used.insert(cand);
	}
}

QString ScreenAliasRegistry::aliasFor(const QString& deviceName, const QList<ScreenDesc>& currentScreens) {
	if (deviceName.isEmpty()) return QStringLiteral("DP-1");
	if (auto it = this->mOverrides.constFind(deviceName); it != this->mOverrides.constEnd()) return it.value();
	this->sync(currentScreens);
	if (auto it = this->mAssigned.constFind(deviceName); it != this->mAssigned.constEnd()) return it.value();
	this->sync(QList<ScreenDesc> {{deviceName, QRect()}});
	return this->mAssigned.value(deviceName);
}

QString screenAlias(QScreen* screen) {
	if (screen == nullptr) return {};
	if (gConfig.fakeScreen) return gConfig.fakeName;

	QList<ScreenAliasRegistry::ScreenDesc> descs;
	const auto screens = QGuiApplication::screens();
	descs.reserve(screens.size());
	for (auto* s: screens) {
		if (s) descs.append({s->name(), s->geometry()});
	}
	return gRegistry.aliasFor(screen->name(), descs);
}

QString screenAliasForDevice(const QString& deviceName, const QList<ScreenAliasRegistry::ScreenDesc>& currentScreens) {
	if (gConfig.fakeScreen) return gConfig.fakeName;
	return gRegistry.aliasFor(deviceName, currentScreens);
}

void resetScreenAliases() { gRegistry.resetAssignments(); }

void installScreenHooks(const ScreenConfig& config) {
	gConfig = config;
	for (auto [k, v]: parseEnvOverrides().asKeyValueRange()) gConfig.overrides.insert(k, v);
	gRegistry.setOverrides(gConfig.overrides);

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
