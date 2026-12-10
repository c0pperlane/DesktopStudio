#include "focusgrab.hpp"

#include <functional>

#include <qdatetime.h>
#include <qquickitem.h>
#include <qquickwindow.h>
#include <qtimer.h>
#include <qwindow.h>

#include <windows.h>

#include "modules/desktop/common.hpp"
#include "modules/desktop/desktopmodel.hpp"
#include "modules/desktop/focusgrablogic.hpp"
#include "modules/desktop/hotkeys.hpp"
#include "modules/desktop/startguard.hpp"
#include "window/proxywindow.hpp"
#include "window/windowinterface.hpp"

namespace qmlhost {
void registerEmergencyRelease(std::function<void()> handler); // modules/support/sessionlock.hpp
} // namespace qmlhost

namespace qmlhost::hyprland {

namespace {

QList<HyprlandFocusGrab*>& activeGrabs() {
	static QList<HyprlandFocusGrab*> list; // NOLINT
	return list;
}

HWINEVENTHOOK gForegroundHook = nullptr; // NOLINT
QMetaObject::Connection gMouseConn;      // NOLINT

void CALLBACK foregroundProc(HWINEVENTHOOK, DWORD event, HWND hwnd, LONG idObject, LONG, DWORD, DWORD) {
	if (event != EVENT_SYSTEM_FOREGROUND || idObject != OBJID_WINDOW) return;
	// Start flashing up / Windows handing the foreground back right after a shortcut: the Start
	// guard undoes it, so the grab (caelestia's launcher) stays.
	if (desktop::StartGuard::transientForeground(reinterpret_cast<quintptr>(hwnd))) return;
	auto grabs = activeGrabs();
	for (auto* g: grabs)
		if (activeGrabs().contains(g)) g->onForeground(reinterpret_cast<quintptr>(hwnd));
}

void updateWatchers() {
	auto* hk = desktop::HotkeyManager::instance();
	auto any = !activeGrabs().isEmpty();
	hk->watchMouse(&activeGrabs(), any);
	if (any && !gMouseConn) {
		gMouseConn = QObject::connect(hk, &desktop::HotkeyManager::mousePressed, hk, [](QPoint pos, int) {
			auto grabs = activeGrabs();
			for (auto* g: grabs)
				if (activeGrabs().contains(g)) g->onPress(pos);
		});
	} else if (!any && gMouseConn) {
		QObject::disconnect(gMouseConn);
		gMouseConn = {};
	}
	if (any && !gForegroundHook) {
		gForegroundHook = SetWinEventHook(EVENT_SYSTEM_FOREGROUND, EVENT_SYSTEM_FOREGROUND, nullptr, foregroundProc, 0, 0, WINEVENT_OUTOFCONTEXT);
	} else if (!any && gForegroundHook) {
		UnhookWinEvent(gForegroundHook);
		gForegroundHook = nullptr;
	}
}

QWindow* backingWindow(QObject* o) {
	if (!o) return nullptr;
	if (auto* w = qobject_cast<QWindow*>(o)) return w;
	if (auto* wi = qobject_cast<WindowInterface*>(o)) return wi->proxyWindow() ? wi->proxyWindow()->backingWindow() : nullptr;
	if (auto* pw = qobject_cast<ProxyWindowBase*>(o)) return pw->backingWindow();
	if (auto* item = qobject_cast<QQuickItem*>(o)) return item->window();
	return nullptr;
}

desktop::focusgrab::WindowShape shapeOf(QWindow* w) {
	desktop::focusgrab::WindowShape s;
	if (!w || !w->handle()) {
		s.visible = false;
		return s;
	}
	auto* h = reinterpret_cast<HWND>(w->winId());
	s.hwnd = reinterpret_cast<quintptr>(h);
	RECT r {};
	GetWindowRect(h, &r);
	s.physical = QRect(QPoint(r.left, r.top), QPoint(r.right - 1, r.bottom - 1));
	s.dpr = w->devicePixelRatio();
	s.visible = w->isVisible() && IsWindowVisible(h);
	s.inputTransparent = w->flags().testFlag(Qt::WindowTransparentForInput);
	auto mask = w->property("_dsInputMask");
	if (mask.isValid()) s.logicalMask = mask.value<QRegion>();
	else if (!w->mask().isEmpty()) s.logicalMask = w->mask();
	return s;
}

} // namespace

HyprlandFocusGrab::~HyprlandFocusGrab() { this->stop(); }

QObjectList HyprlandFocusGrab::windows() const {
	QObjectList out;
	for (const auto& w: this->mWindows)
		if (w) out << w.data();
	return out;
}

void HyprlandFocusGrab::setWindows(const QObjectList& windows) {
	this->mWindows.clear();
	for (auto* w: windows) this->mWindows << QPointer<QObject>(w);
	emit this->windowsChanged();
}

void HyprlandFocusGrab::setActive(bool active) {
	if (active == this->mActive) return;
	this->mActive = active;
	if (active) this->start();
	else this->stop();
	emit this->activeChanged();
}

void HyprlandFocusGrab::clearAll() {
	auto grabs = activeGrabs();
	for (auto* g: grabs)
		if (activeGrabs().contains(g)) g->clear();
}

void HyprlandFocusGrab::start() {
	if (desktop::renderMode()) return;
	static const bool failsafe = (qmlhost::registerEmergencyRelease([] { HyprlandFocusGrab::clearAll(); }), true);
	(void) failsafe;
	this->fgAtStart = reinterpret_cast<quintptr>(GetForegroundWindow());
	this->startedAt = QDateTime::currentMSecsSinceEpoch();
	if (!activeGrabs().contains(this)) activeGrabs().append(this);
	updateWatchers();
}

void HyprlandFocusGrab::stop() {
	if (!activeGrabs().removeAll(this)) return;
	updateWatchers();
}

void HyprlandFocusGrab::clear() {
	if (this->clearing || !this->mActive) return;
	this->clearing = true;
	// Deferred: the hook message is being dispatched; the config's handler may destroy us.
	QTimer::singleShot(0, this, [this] {
		this->clearing = false;
		if (!this->mActive) return;
		this->setActive(false);
		emit this->cleared();
	});
}

void HyprlandFocusGrab::onPress(QPoint physicalPos) {
	QList<desktop::focusgrab::WindowShape> shapes;
	for (const auto& w: this->mWindows) shapes << shapeOf(backingWindow(w));
	if (desktop::focusgrab::clearOnPress(shapes, physicalPos)) this->clear();
}

void HyprlandFocusGrab::onForeground(quintptr hwnd) {
	QList<quintptr> listed;
	for (const auto& w: this->mWindows) {
		auto* win = backingWindow(w);
		if (win && win->handle()) listed << static_cast<quintptr>(win->winId());
	}
	auto since = QDateTime::currentMSecsSinceEpoch() - this->startedAt;
	const bool switching = desktop::DesktopModel::instance()->isSwitchRecent(500);
	if (desktop::focusgrab::clearOnForeground(hwnd, listed, this->fgAtStart, since, switching)) this->clear();
}

} // namespace qmlhost::hyprland
