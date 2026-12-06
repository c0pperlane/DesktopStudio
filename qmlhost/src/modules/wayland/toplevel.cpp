#include "toplevel.hpp"

#include <qcoreapplication.h>
#include <windows.h>

#include "core/qmlglobal.hpp"
#include "modules/desktop/common.hpp"
#include "modules/desktop/desktopmodel.hpp"

namespace qmlhost::wayland {

using desktop::DesktopModel;

namespace {
ToplevelState* gState = nullptr; // NOLINT

// HyprlandToplevel.wayland resolves through this lookup. It must work even when the shell never
// touches ToplevelManager (caelestia only uses Quickshell.Hyprland): before, the lookup was only
// installed by ToplevelState's constructor, so `Hypr.activeToplevel.wayland` was null and every
// ScreencopyView window preview stayed empty. Installed at static init; the state is created on
// first use (GUI thread, after the application exists).
const bool gLookupInstalled = [] {
	desktop::waylandToplevelLookup() = [](quintptr h) -> QObject* {
		if (h == 0 || QCoreApplication::instance() == nullptr) return nullptr;
		return ToplevelState::instance()->findOrSync(h);
	};
	return true;
}();
} // namespace

// ---- Toplevel -----------------------------------------------------------------------------
void Toplevel::sync() {
	const auto* w = DesktopModel::instance()->window(this->hwnd);
	if (!w) return;
	if (w->appClass != this->mAppId) {
		this->mAppId = w->appClass;
		emit this->appIdChanged();
	}
	if (w->title != this->mTitle) {
		this->mTitle = w->title;
		emit this->titleChanged();
	}
	if (w->maximized != this->mMaximized) {
		this->mMaximized = w->maximized;
		emit this->maximizedChanged();
	}
	if (w->minimized != this->mMinimized) {
		this->mMinimized = w->minimized;
		emit this->minimizedChanged();
	}
	if (w->fullscreen != this->mFullscreen) {
		this->mFullscreen = w->fullscreen;
		emit this->fullscreenChanged();
	}
	if (w->monitorId != this->mMonitorId) {
		this->mMonitorId = w->monitorId;
		emit this->screensChanged();
	}
	Toplevel* nextParent = nullptr;
	if (this->hwnd != 0 && gState != nullptr) {
		if (HWND owner = GetWindow(reinterpret_cast<HWND>(this->hwnd), GW_OWNER)) {
			nextParent = gState->find(reinterpret_cast<quintptr>(owner));
			if (nextParent == this) nextParent = nullptr;
		}
	}
	if (nextParent != this->mParent) {
		this->mParent = nextParent;
		emit this->parentChanged();
	}
}

QList<QObject*> Toplevel::screens() const {
	QList<QObject*> out;
	auto* tracked = QuickshellTracked::instance();
	if (!tracked || tracked->screens.isEmpty()) return out;
	QString monName;
	for (const auto& m: DesktopModel::instance()->monitors()) {
		if (m.id == this->mMonitorId) {
			monName = m.name;
			break;
		}
	}
	for (auto* s: tracked->screens) {
		if (s && !monName.isEmpty() && s->name() == monName) {
			out.append(s);
			return out;
		}
	}
	if (auto* first = tracked->screens.first()) out.append(first);
	return out;
}

void Toplevel::setActivatedState(bool v) {
	if (v == this->mActivated) return;
	this->mActivated = v;
	emit this->activatedChanged();
}

void Toplevel::setMaximized(bool v) { DesktopModel::instance()->setMaximized(this->hwnd, v); }
void Toplevel::setMinimized(bool v) { DesktopModel::instance()->setMinimized(this->hwnd, v); }
void Toplevel::setFullscreen(bool v) { DesktopModel::instance()->setMaximized(this->hwnd, v); }
void Toplevel::activate() { DesktopModel::instance()->focusWindow(this->hwnd); }
void Toplevel::close() { DesktopModel::instance()->closeWindow(this->hwnd); }
void Toplevel::fullscreenOn(QObject* /*screen*/) { DesktopModel::instance()->setMaximized(this->hwnd, true); }
void Toplevel::setRectangle(QObject* /*window*/, QRect /*rect*/) {}
void Toplevel::unsetRectangle() {}

// ---- ToplevelState ------------------------------------------------------------------------
ToplevelState* ToplevelState::instance() {
	if (!gState) gState = new ToplevelState(QCoreApplication::instance());
	return gState;
}

ToplevelState::ToplevelState(QObject* parent): QObject(parent) {
	auto* model = DesktopModel::instance();
	Q_UNUSED(gLookupInstalled);
	QObject::connect(model, &DesktopModel::windowAdded, this, &ToplevelState::sync);
	QObject::connect(model, &DesktopModel::windowRemoved, this, &ToplevelState::sync);
	QObject::connect(model, &DesktopModel::windowChanged, this, [this](quintptr h) {
		if (auto* t = this->find(h)) t->sync();
	});
	QObject::connect(model, &DesktopModel::activeWindowChanged, this, &ToplevelState::syncActive);
	this->sync();
}

Toplevel* ToplevelState::find(quintptr hwnd) const {
	for (auto* t: this->toplevels.valueList())
		if (t->hwnd == hwnd) return t;
	return nullptr;
}

Toplevel* ToplevelState::findOrSync(quintptr hwnd) {
	if (auto* t = this->find(hwnd)) return t;
	// A window the desktop model knows but whose windowAdded this state has not seen yet (the
	// Hyprland state is connected first and QML may ask in between).
	if (DesktopModel::instance()->window(hwnd) == nullptr) return nullptr;
	this->sync();
	return this->find(hwnd);
}

void ToplevelState::sync() {
	auto* model = DesktopModel::instance();
	QList<Toplevel*> next;
	for (auto h: model->windowOrder()) {
		auto* t = this->find(h);
		if (!t) t = new Toplevel(h, this);
		t->sync();
		next.append(t);
	}
	auto old = this->toplevels.valueList();
	this->toplevels.diffUpdate(next);
	for (auto* t: old) {
		if (next.contains(t)) continue;
		emit t->closed();
		t->deleteLater();
	}
	this->syncActive();
}

void ToplevelState::syncActive() {
	auto* active = this->find(DesktopModel::instance()->activeWindow());
	for (auto* t: this->toplevels.valueList()) t->setActivatedState(t == active);
	if (active != this->mActive) {
		this->mActive = active;
		emit this->activeToplevelChanged();
	}
}

// ---- ToplevelManager singleton ------------------------------------------------------------
ToplevelManagerQml::ToplevelManagerQml(QObject* parent): QObject(parent) {
	QObject::connect(ToplevelState::instance(), &ToplevelState::activeToplevelChanged, this, &ToplevelManagerQml::activeToplevelChanged);
}

} // namespace qmlhost::wayland
