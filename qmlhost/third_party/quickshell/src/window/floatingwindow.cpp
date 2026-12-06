#include "floatingwindow.hpp"
#include <algorithm>

#include <qcursor.h>
#include <qguiapplication.h>
#include <qnamespace.h>
#include <qobject.h>
#include <qpointer.h>
#include <qqmlengine.h>
#include <qqmlinfo.h>
#include <qscreen.h>
#include <qtimer.h>
#include <qtmetamacros.h>
#include <qtypes.h>
#include <qwindow.h>

#ifdef Q_OS_WIN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

#include "../../../../src/host/gamemode.hpp"
#include "../../../../src/modules/desktop/desktopmodel.hpp"
#endif

#include "proxywindow.hpp"
#include "windowinterface.hpp"

#ifdef Q_OS_WIN
namespace {
void clampFloatingToWorkArea(QQuickWindow* qw) {
	if (!qw || !qw->isVisible()) return;
	if (qw->windowStates() & (Qt::WindowMinimized | Qt::WindowMaximized | Qt::WindowFullScreen)) return;
	auto* hwnd = reinterpret_cast<HWND>(qw->winId());
	if (!hwnd || !IsWindow(hwnd) || IsIconic(hwnd) || IsZoomed(hwnd)) return;

	RECT wr {};
	if (!GetWindowRect(hwnd, &wr)) return;
	const int w = wr.right - wr.left;
	const int h = wr.bottom - wr.top;
	if (w <= 0 || h <= 0) return;

	HMONITOR mon = MonitorFromRect(&wr, MONITOR_DEFAULTTONEAREST);
	MONITORINFO mi {};
	mi.cbSize = sizeof(mi);
	if (!mon || !GetMonitorInfoW(mon, &mi)) return;

	const RECT work = mi.rcWork;
	const int workW = work.right - work.left;
	const int workH = work.bottom - work.top;
	if (workW <= 0 || workH <= 0) return;

	int nw = std::min(w, workW);
	int nh = std::min(h, workH);
	int nx = wr.left;
	int ny = wr.top;
	if (nx + nw > work.right) nx = work.right - nw;
	if (ny + nh > work.bottom) ny = work.bottom - nh;
	if (nx < work.left) nx = work.left;
	if (ny < work.top) ny = work.top;

	if (nx != wr.left || ny != wr.top || nw != w || nh != h) {
		UINT flags = SWP_NOZORDER | SWP_NOACTIVATE;
		if (nw == w && nh == h) flags |= SWP_NOSIZE;
		SetWindowPos(hwnd, nullptr, nx, ny, nw, nh, flags);
	}
}

void placeFloatingWindow(QQuickWindow* qw, QScreen* preferredScreen, ProxyWindowBase* parentProxy) {
	if (!qw) return;

	QScreen* targetScreen = preferredScreen;
	if (!targetScreen && parentProxy && parentProxy->backingWindow()) {
		targetScreen = parentProxy->backingWindow()->screen();
	}
	if (!targetScreen) {
		targetScreen = QGuiApplication::screenAt(QCursor::pos());
	}
	if (!targetScreen) {
		targetScreen = qw->screen();
	}
	if (!targetScreen) {
		targetScreen = QGuiApplication::primaryScreen();
	}
	if (!targetScreen) return;

	const bool placed = qw->property("_dsFloatingPlaced").toBool();
	if (qw->windowStates() & (Qt::WindowMaximized | Qt::WindowFullScreen)) {
		if (!placed && qw->screen() != targetScreen) {
			qw->setScreen(targetScreen);
			qw->setProperty("_dsFloatingPlaced", true);
		}
		return;
	}

	const bool atPrimaryDefault =
	    qw->position() == QPoint(0, 0) && targetScreen != QGuiApplication::primaryScreen();
	if (!placed || atPrimaryDefault) {
		if (qw->screen() != targetScreen) {
			qw->setScreen(targetScreen);
		}
		if (qw->position() == QPoint(0, 0) || !placed) {
			const QRect avail = targetScreen->availableGeometry();
			if (avail.isValid()) {
				const int w = std::max(1, qw->width());
				const int h = std::max(1, qw->height());
				int x = avail.x() + (avail.width() - w) / 2;
				int y = avail.y() + (avail.height() - h) / 2;
				if (x + w > avail.x() + avail.width()) x = avail.x() + avail.width() - w;
				if (y + h > avail.y() + avail.height()) y = avail.y() + avail.height() - h;
				x = std::max(x, avail.x());
				y = std::max(y, avail.y());
				qw->setPosition(x, y);
			}
		}
		qw->setProperty("_dsFloatingPlaced", true);
	}
}

void ensureFloatingTopmost(QQuickWindow* qw, bool moveDesktop) {
	if (!qw) return;
	HWND hwnd = qw->handle() ? reinterpret_cast<HWND>(qw->winId()) : nullptr;
	HMONITOR mon = (hwnd && IsWindow(hwnd)) ? MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST) : nullptr;
	const bool wantTopmost = !mon || !qmlhost::gamemode::isMonitorFullscreen(mon);

	if (qw->flags().testFlag(Qt::WindowStaysOnTopHint) != wantTopmost) {
		qw->setFlag(Qt::WindowStaysOnTopHint, wantTopmost);
	}
	if (!qw->isVisible()) return;
	hwnd = reinterpret_cast<HWND>(qw->winId());
	if (!hwnd || !IsWindow(hwnd)) return;

	if (moveDesktop) {
		qmlhost::desktop::DesktopModel::instance()->moveWindowToCurrentDesktop(
		    reinterpret_cast<quintptr>(hwnd)
		);
	}

	const bool hasTopmost = (GetWindowLongPtrW(hwnd, GWL_EXSTYLE) & WS_EX_TOPMOST) != 0;
	if (wantTopmost) {
		if (moveDesktop || !hasTopmost) {
			SetWindowPos(
			    hwnd,
			    HWND_TOPMOST,
			    0,
			    0,
			    0,
			    0,
			    SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE
			);
		}
	} else if (hasTopmost) {
		SetWindowPos(
		    hwnd,
		    HWND_NOTOPMOST,
		    0,
		    0,
		    0,
		    0,
		    SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE
		);
	}
}
} // namespace
#endif

ProxyFloatingWindow::ProxyFloatingWindow(QObject* parent): ProxyWindowBase(parent) {
	this->bTargetVisible.setBinding([this] {
		if (!this->bWantsVisible) return false;
		auto* parent = this->bParentProxyWindow.value();
		if (!parent) return true;
		return parent->bindableBackerVisibility().value();
	});
}

void ProxyFloatingWindow::targetVisibleChanged() {
	if (this->window && this->bParentProxyWindow) {
		auto* bw = this->bParentProxyWindow.value()->backingWindow();

		if (bw != this->window->transientParent()) {
			this->window->setTransientParent(bw);
		}
	}

#ifdef Q_OS_WIN
	if (this->bTargetVisible.value() && this->window) {
		placeFloatingWindow(this->window, this->mScreen, this->bParentProxyWindow.value());
	}
#endif

	this->ProxyWindowBase::setVisible(this->bTargetVisible);
}

void ProxyFloatingWindow::connectWindow() {
	this->ProxyWindowBase::connectWindow();

	this->window->setTitle(this->bTitle);
	this->window->setMinimumSize(this->bMinimumSize);
	this->window->setMaximumSize(this->bMaximumSize);

#ifdef Q_OS_WIN
	auto* qw = this->window;
	qw->setFlag(Qt::WindowStaysOnTopHint, true);

	QObject::connect(qw, &QWindow::visibleChanged, this, [qw](bool visible) {
		if (!visible) return;
		clampFloatingToWorkArea(qw);
		ensureFloatingTopmost(qw, true);
		QTimer::singleShot(0, qw, [p = QPointer<QQuickWindow>(qw)] {
			clampFloatingToWorkArea(p.data());
			ensureFloatingTopmost(p.data(), true);
		});
	});
	QObject::connect(qw, &QWindow::screenChanged, this, [qw] {
		clampFloatingToWorkArea(qw);
		ensureFloatingTopmost(qw, false);
	});
	QObject::connect(qw, &QWindow::windowStateChanged, this, [qw] {
		ensureFloatingTopmost(qw, false);
	});
	QObject::connect(qw, &ProxiedWindow::exposed, this, [qw] {
		ensureFloatingTopmost(qw, false);
	});
	if (qGuiApp) {
		QObject::connect(qGuiApp, &QGuiApplication::screenRemoved, qw, [p = QPointer<QQuickWindow>(qw)] {
			QTimer::singleShot(0, p.data(), [p] { clampFloatingToWorkArea(p.data()); });
		});
	}
#endif
}

void ProxyFloatingWindow::completeWindow() {
	this->ProxyWindowBase::completeWindow();

	auto* parent = this->bParentProxyWindow.value();
	this->window->setTransientParent(parent ? parent->backingWindow() : nullptr);
#ifdef Q_OS_WIN
	placeFloatingWindow(this->window, this->mScreen, parent);
	this->window->setFlag(Qt::WindowStaysOnTopHint, true);
#endif
}

void ProxyFloatingWindow::postCompleteWindow() {
	this->ProxyWindowBase::setVisible(this->bTargetVisible);
#ifdef Q_OS_WIN
	if (this->window && this->window->isVisible()) {
		clampFloatingToWorkArea(this->window);
		ensureFloatingTopmost(this->window, true);
	}
#endif
}

void ProxyFloatingWindow::onParentDestroyed() {
	this->mParentWindow = nullptr;
	this->bParentProxyWindow = nullptr;
	emit this->parentWindowChanged();
}

void ProxyFloatingWindow::setVisible(bool visible) { this->bWantsVisible = visible; }

void ProxyFloatingWindow::trySetWidth(qint32 implicitWidth) {
	if (!this->window->isVisible()) {
		this->ProxyWindowBase::trySetWidth(implicitWidth);
	}
}

void ProxyFloatingWindow::trySetHeight(qint32 implicitHeight) {
	if (!this->window->isVisible()) {
		this->ProxyWindowBase::trySetHeight(implicitHeight);
	}
}

void ProxyFloatingWindow::onTitleChanged() {
	if (this->window) this->window->setTitle(this->bTitle);
	emit this->titleChanged();
}

void ProxyFloatingWindow::onMinimumSizeChanged() {
	if (this->window) this->window->setMinimumSize(this->bMinimumSize);
	emit this->minimumSizeChanged();
}

void ProxyFloatingWindow::onMaximumSizeChanged() {
	if (this->window) this->window->setMaximumSize(this->bMaximumSize);
	emit this->maximumSizeChanged();
}

QObject* ProxyFloatingWindow::parentWindow() const { return this->mParentWindow; }

void ProxyFloatingWindow::setParentWindow(QObject* window) {
	if (window == this->mParentWindow) return;

	if (this->window && this->window->isVisible()) {
		qmlWarning(this) << "parentWindow cannot be changed after the window is visible.";
		return;
	}

	if (this->bParentProxyWindow) {
		QObject::disconnect(this->bParentProxyWindow, nullptr, this, nullptr);
	}

	if (this->mParentWindow) {
		QObject::disconnect(this->mParentWindow, nullptr, this, nullptr);
	}

	this->mParentWindow = nullptr;
	this->bParentProxyWindow = nullptr;

	if (auto* proxy = ProxyWindowBase::forObject(window)) {
		this->mParentWindow = window;
		this->bParentProxyWindow = proxy;

		QObject::connect(
		    this->mParentWindow,
		    &QObject::destroyed,
		    this,
		    &ProxyFloatingWindow::onParentDestroyed
		);
	}

	emit this->parentWindowChanged();
}

// FloatingWindowInterface

FloatingWindowInterface::FloatingWindowInterface(QObject* parent)
    : WindowInterface(parent)
    , window(new ProxyFloatingWindow(this)) {
	this->connectSignals();

	// clang-format off
	QObject::connect(this->window, &ProxyFloatingWindow::titleChanged, this, &FloatingWindowInterface::titleChanged);
	QObject::connect(this->window, &ProxyFloatingWindow::minimumSizeChanged, this, &FloatingWindowInterface::minimumSizeChanged);
	QObject::connect(this->window, &ProxyFloatingWindow::maximumSizeChanged, this, &FloatingWindowInterface::maximumSizeChanged);
	QObject::connect(this->window, &ProxyFloatingWindow::parentWindowChanged, this, &FloatingWindowInterface::parentWindowChanged);
	QObject::connect(this->window, &ProxyWindowBase::windowConnected, this, &FloatingWindowInterface::onWindowConnected);
	// clang-format on
}

void FloatingWindowInterface::onReload(QObject* oldInstance) {
	QQmlEngine::setContextForObject(this->window, QQmlEngine::contextForObject(this));

	auto* old = qobject_cast<FloatingWindowInterface*>(oldInstance);
	this->window->reload(old != nullptr ? old->window : nullptr);
}

ProxyWindowBase* FloatingWindowInterface::proxyWindow() const { return this->window; }

void FloatingWindowInterface::onWindowConnected() {
	auto* qw = this->window->backingWindow();
	if (qw) {
		QObject::connect(
		    qw,
		    &QWindow::windowStateChanged,
		    this,
		    &FloatingWindowInterface::onWindowStateChanged
		);
		this->setMinimized(this->mMinimized);
		this->setMaximized(this->mMaximized);
		this->setFullscreen(this->mFullscreen);
		this->onWindowStateChanged();
	}
}

void FloatingWindowInterface::onWindowStateChanged() {
	auto* qw = this->window->backingWindow();
	auto states = qw ? qw->windowStates() : Qt::WindowStates();

	auto minimized = states.testFlag(Qt::WindowMinimized);
	auto maximized = states.testFlag(Qt::WindowMaximized);
	auto fullscreen = states.testFlag(Qt::WindowFullScreen);

	if (minimized != this->mWasMinimized) {
		this->mWasMinimized = minimized;
		emit this->minimizedChanged();
	}

	if (maximized != this->mWasMaximized) {
		this->mWasMaximized = maximized;
		emit this->maximizedChanged();
	}

	if (fullscreen != this->mWasFullscreen) {
		this->mWasFullscreen = fullscreen;
		emit this->fullscreenChanged();
	}
}

bool FloatingWindowInterface::isMinimized() const {
	auto* qw = this->window->backingWindow();
	if (!qw) return this->mWasMinimized;
	return qw->windowStates().testFlag(Qt::WindowMinimized);
}

void FloatingWindowInterface::setMinimized(bool minimized) {
	this->mMinimized = minimized;

	if (auto* qw = this->window->backingWindow()) {
		auto states = qw->windowStates();
		states.setFlag(Qt::WindowMinimized, minimized);
		qw->setWindowStates(states);
	}
}

bool FloatingWindowInterface::isMaximized() const {
	auto* qw = this->window->backingWindow();
	if (!qw) return this->mWasMaximized;
	return qw->windowStates().testFlag(Qt::WindowMaximized);
}

void FloatingWindowInterface::setMaximized(bool maximized) {
	this->mMaximized = maximized;

	if (auto* qw = this->window->backingWindow()) {
		auto states = qw->windowStates();
		states.setFlag(Qt::WindowMaximized, maximized);
		qw->setWindowStates(states);
	}
}

bool FloatingWindowInterface::isFullscreen() const {
	auto* qw = this->window->backingWindow();
	if (!qw) return this->mWasFullscreen;
	return qw->windowStates().testFlag(Qt::WindowFullScreen);
}

void FloatingWindowInterface::setFullscreen(bool fullscreen) {
	this->mFullscreen = fullscreen;

	if (auto* qw = this->window->backingWindow()) {
		auto states = qw->windowStates();
		states.setFlag(Qt::WindowFullScreen, fullscreen);
		qw->setWindowStates(states);
	}
}

bool FloatingWindowInterface::startSystemMove() const {
	auto* qw = this->window->backingWindow();
	if (!qw) return false;
	return qw->startSystemMove();
}

bool FloatingWindowInterface::startSystemResize(Qt::Edges edges) const {
	auto* qw = this->window->backingWindow();
	if (!qw) return false;
	return qw->startSystemResize(edges);
}

QObject* FloatingWindowInterface::parentWindow() const { return this->window->parentWindow(); }

void FloatingWindowInterface::setParentWindow(QObject* window) {
	this->window->setParentWindow(window);
}
