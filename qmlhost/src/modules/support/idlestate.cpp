#include "idlestate.hpp"

#include <qquickitem.h>
#include <qquickwindow.h>
#include <qvariant.h>

namespace qmlhost::idle {

namespace {
std::function<bool(const QWindow*)>& provider() {
	static std::function<bool(const QWindow*)> p;
	return p;
}
} // namespace

void setSuppressionProvider(std::function<bool(const QWindow*)> p) { provider() = std::move(p); }

bool windowSuppressed(const QWindow* window) {
	auto& p = provider();
	return window != nullptr && p && p(window);
}

bool itemShown(const QQuickItem* item) {
	if (item == nullptr) return false;
	auto* w = item->window();
	if (w == nullptr) return false;
	if (!w->isVisible() && !w->property("_dsWantVisible").toBool()) return false;
	if (w->windowStates() & Qt::WindowMinimized) return false;
	for (const auto* x = item; x != nullptr; x = x->parentItem()) {
		if (!x->isVisible() || x->opacity() <= 0.0) return false;
	}
	return !windowSuppressed(w);
}

} // namespace qmlhost::idle
