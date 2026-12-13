#include "panelwindow.hpp"

#include <algorithm>
#include <cmath>

#include <qcoreapplication.h>
#include <qcursor.h>
#include <qdatetime.h>
#include <qguiapplication.h>
#include <qloggingcategory.h>
#include <qqmlengine.h>
#include <qquickitem.h>
#include <qtimer.h>
#include <QtGui/qscreen_platform.h>

#include <windows.h>
#include <dwmapi.h>
#include <shellapi.h>

#include "appbar.hpp"
#include "panellogic.hpp"
#include "core/dshooks.hpp"
#include "core/qmlscreen.hpp"
#include "host/gamemode.hpp"
#include "modules/desktop/desktopmodel.hpp"
#include "modules/support/sessionlock.hpp"
#include "modules/support/stubhost.hpp"

Q_LOGGING_CATEGORY(logPanel, "qmlhost.panel", QtInfoMsg);

namespace qmlhost::win {

namespace {

bool renderMode() { return qmlhost::stubConfig().renderMode; }

// Game mode (GUI thread): monitor of the full-screen app in front, and that window.
quintptr gFullscreenMonitor = 0; // NOLINT
quintptr gFullscreenWindow = 0;  // NOLINT
qint64 gLastOwnAppBarCommitMs = 0; // NOLINT

bool regionMaskMode() {
	static const bool region = qEnvironmentVariable("QMLHOST_MASK_MODE") == "region";
	return region;
}

// All live panels in connect order (used for render-mode exclusive zones and re-layout).
QList<QPointer<WinPanelWindow>>& panels() {
	static QList<QPointer<WinPanelWindow>> list; // NOLINT
	return list;
}

void relayoutOthers(WinPanelWindow* except) {
	for (const auto& p: panels()) {
		if (p && p != except) QMetaObject::invokeMethod(p, "updateDimensionsSlot", Qt::QueuedConnection);
	}
}

bool ownWindow(HWND w) {
	DWORD pid = 0;
	return w && GetWindowThreadProcessId(w, &pid) && pid == GetCurrentProcessId();
}

// A shortcut fired or one of our windows was clicked in the last 2 s.
bool intentRecent() {
	auto* app = QCoreApplication::instance();
	if (!app) return false;
	auto at = app->property("_dsInputIntent").toLongLong();
	return at > 0 && QDateTime::currentMSecsSinceEpoch() - at < 2000;
}

void markIntent() {
	if (auto* app = QCoreApplication::instance()) app->setProperty("_dsInputIntent", QDateTime::currentMSecsSinceEpoch());
}

// Brings `h` to the foreground. We usually just received the input that asked for it (a hotkey,
// the keyboard hook, a click), which lets SetForegroundWindow succeed; otherwise join the
// foreground thread's input state, and as a last resort inject a lone Alt release (no press, so no
// menu opens), which counts as our input and lifts the foreground lock.
bool forceForeground(HWND h) {
	if (!h || !IsWindow(h)) return false;
	if (GetForegroundWindow() == h) return true;
	AllowSetForegroundWindow(GetCurrentProcessId());
	if (SetForegroundWindow(h) && GetForegroundWindow() == h) return true;
	HWND fg = GetForegroundWindow();
	DWORD fgThread = fg ? GetWindowThreadProcessId(fg, nullptr) : 0;
	DWORD self = GetCurrentThreadId();
	bool attached = fgThread && fgThread != self && AttachThreadInput(fgThread, self, TRUE);
	BringWindowToTop(h);
	SetForegroundWindow(h);
	if (attached) {
		SetFocus(h);
		AttachThreadInput(fgThread, self, FALSE);
	}
	if (GetForegroundWindow() == h) return true;
	INPUT in {};
	in.type = INPUT_KEYBOARD;
	in.ki.wVk = VK_MENU;
	in.ki.dwFlags = KEYEVENTF_KEYUP;
	in.ki.dwExtraInfo = 0x51484B44; // desktop/winkeys.hpp kInjectTag: ignored by our keyboard hook
	SendInput(1, &in, sizeof(in));
	SetForegroundWindow(h);
	auto ok = GetForegroundWindow() == h;
	qCInfo(logPanel) << "foreground handoff" << (ok ? "succeeded" : "refused by Windows") << "after fallbacks";
	return ok;
}

UINT abEdge(Qt::Edge edge) {
	switch (edge) {
	case Qt::TopEdge: return ABE_TOP;
	case Qt::BottomEdge: return ABE_BOTTOM;
	case Qt::LeftEdge: return ABE_LEFT;
	case Qt::RightEdge: return ABE_RIGHT;
	}
	return ABE_TOP;
}

bool resolveTargetMonitor(QScreen* trackedScreen, HWND hwnd, HMONITOR* outMonitor, MONITORINFO* outInfo) {
	HMONITOR mon = nullptr;
	if (trackedScreen) {
		if (auto* ws = trackedScreen->nativeInterface<QNativeInterface::QWindowsScreen>()) {
			mon = ws->handle();
		}
	}
	if (mon == nullptr && hwnd != nullptr) {
		mon = MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST);
	}
	if (mon == nullptr) return false;
	MONITORINFO mi {};
	mi.cbSize = sizeof(mi);
	if (!GetMonitorInfoW(mon, &mi)) {
		HMONITOR fallback = hwnd ? MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST) : nullptr;
		if (fallback == nullptr || fallback == mon) return false;
		mi.cbSize = sizeof(mi);
		if (!GetMonitorInfoW(fallback, &mi)) return false;
		mon = fallback;
	}
	*outMonitor = mon;
	*outInfo = mi;
	return true;
}

} // namespace

// ---------------------------------------------------------------------------- native window

bool WinProxiedWindow::nativeEvent(const QByteArray& eventType, void* message, qintptr* result) {
	auto* msg = static_cast<MSG*>(message);
	auto* panel = qobject_cast<WinPanelWindow*>(this->proxy());
	if (panel != nullptr) {
		if (msg->message == appbar::callbackMessage()) {
			// STATECHANGE: the taskbar's auto-hide changed (Desktop Studio switches it on while a QML
			// shell replaces it), so its reservation came or went: negotiate again.
			if (msg->wParam == ABN_POSCHANGED || msg->wParam == ABN_STATECHANGE) panel->onAppBarPosChanged();
			*result = 0;
			return true;
		}
		if (msg->message == WM_SHOWWINDOW && msg->wParam == TRUE) {
			// Reserve the AppBar once the native window is really shown (visibleChanged can
			// arrive before the HWND is visible on the first generation).
			QMetaObject::invokeMethod(panel, "updateDimensionsSlot", Qt::QueuedConnection);
		}
		if (msg->message == WM_WINDOWPOSCHANGING) {
			panel->onWindowPosChanging(reinterpret_cast<void*>(msg->lParam));
		}
		if (msg->message == WM_MOUSEMOVE || msg->message == WM_NCHITTEST) {
			panel->syncInputMask();
		}
		if (msg->message == WM_LBUTTONDOWN || msg->message == WM_RBUTTONDOWN || msg->message == WM_MBUTTONDOWN ||
		    msg->message == WM_POINTERDOWN || msg->message == WM_MOUSEACTIVATE) {
			markIntent();
		}
		if (msg->message == WM_MOUSEACTIVATE && !panel->effectiveFocusable()) {
			*result = MA_NOACTIVATE;
			return true;
		}
	}
	return this->ProxiedWindow::nativeEvent(eventType, message, result);
}

// ---------------------------------------------------------------------------- panel window

WinPanelWindow::WinPanelWindow(QObject* parent): ProxyWindowBase(parent) {
	this->bcExclusiveZone.setBinding([this]() -> qint32 {
		switch (this->bExclusionMode.value()) {
		case ExclusionMode::Ignore: return 0;
		case ExclusionMode::Normal: return this->bExclusiveZone;
		case ExclusionMode::Auto: {
			auto edge = this->bcExclusionEdge.value();
			auto margins = this->bMargins.value();
			if (edge == Qt::TopEdge || edge == Qt::BottomEdge) {
				return this->bImplicitHeight + margins.top + margins.bottom;
			} else if (edge == Qt::LeftEdge || edge == Qt::RightEdge) {
				return this->bImplicitWidth + margins.left + margins.right;
			}
			return 0;
		}
		}
		return 0;
	});
	this->bcExclusionEdge.setBinding([this] { return this->bAnchors.value().exclusionEdge(); });

	this->maskTimer.setInterval(16);
	QObject::connect(&this->maskTimer, &QTimer::timeout, this, &WinPanelWindow::pollMask);

	this->mAppBarDebounceTimer.setSingleShot(true);
	this->mAppBarDebounceTimer.setInterval(150);
	QObject::connect(&this->mAppBarDebounceTimer, &QTimer::timeout, this, &WinPanelWindow::flushDebouncedAppBar);

	this->mAppBarPosChangedTimer.setSingleShot(true);
	this->mAppBarPosChangedTimer.setInterval(150);
	QObject::connect(&this->mAppBarPosChangedTimer, &QTimer::timeout, this, &WinPanelWindow::onAppBarPosChangedDebounced);

	// One extra recovery after Windows' ~280 ms desktop-switch animation settles.
	this->mDesktopSettleTimer.setSingleShot(true);
	this->mDesktopSettleTimer.setInterval(360);
	QObject::connect(&this->mDesktopSettleTimer, &QTimer::timeout, this, &WinPanelWindow::recoverAfterDesktopSwitch);
}

WinPanelWindow::~WinPanelWindow() {
	this->mAppBarDebounceTimer.stop();
	this->mAppBarPosChangedTimer.stop();
	// Only release the AppBar if we still own the native window (a reload hands it over).
	this->releaseAppBar();
	panels().removeAll(QPointer<WinPanelWindow>(this));
	panels().removeAll(QPointer<WinPanelWindow>());
	relayoutOthers(this);
}

ProxiedWindow* WinPanelWindow::createQQuickWindow() {
	this->mNativeMaskCleared = false;
	this->mTransparentForInput = false;
	this->mPinnedHwnd = nullptr;
	this->mLastZOrderInsert = nullptr;
	return new WinProxiedWindow(this);
}

void* WinPanelWindow::hwnd() const {
	if (this->window == nullptr || renderMode() || this->window->handle() == nullptr) return nullptr;
	return reinterpret_cast<void*>(this->window->winId());
}

bool WinPanelWindow::effectiveAbove() const {
	return this->bAboveWindows.value() && this->bLayer.value() >= LayerTop;
}

bool WinPanelWindow::effectiveFocusable() const {
	return this->bFocusable.value() || this->bKeyboardFocus.value() != FocusNone;
}

int WinPanelWindow::effectiveLayer() const {
	if (!this->bAboveWindows.value()) return qMin(this->bLayer.value(), int(LayerBottom));
	return this->bLayer.value();
}

void WinPanelWindow::connectWindow() {
	this->ProxyWindowBase::connectWindow();

	this->mNativeMaskCleared = false;
	this->mTransparentForInput = this->window->flags().testFlag(Qt::WindowTransparentForInput);
	this->mPinnedHwnd = nullptr;
	this->mLastZOrderInsert = nullptr;
	if (!renderMode() && this->window->handle() != nullptr && static_cast<WinProxiedWindow*>(this->window)->appbar.active) {
		this->mAppBarHwnd = reinterpret_cast<HWND>(this->window->winId());
	} else {
		this->mAppBarHwnd = nullptr;
	}

	if (!panels().contains(QPointer<WinPanelWindow>(this))) panels().append(this);

	QObject::connect(this->window, &QWindow::visibleChanged, this, &WinPanelWindow::onBackingVisibleChanged);
	QObject::connect(this->window, &QWindow::screenChanged, this, [this](QScreen*) {
		this->updateScreen();
	});
	QObject::connect(this, &ProxyWindowBase::windowDestroyed, this, &WinPanelWindow::releaseAppBar, Qt::UniqueConnection);
	QObject::connect(this->window, &QObject::destroyed, this, [this] {
		this->mDestroyingWindow = true;
		this->releaseAppBar();
		this->mDestroyingWindow = false;
		this->mNativeMaskCleared = false;
		this->mTransparentForInput = false;
		this->mPinnedHwnd = nullptr;
		this->mLastZOrderInsert = nullptr;
		this->mAppBarDebounceTimer.stop();
		this->mPendingAppBarEdge = -1;
		this->mPendingAppBarThickness = -1;
	});
	if (!renderMode()) {
		QObject::connect(
		    desktop::DesktopModel::instance(),
		    &desktop::DesktopModel::explorerRestarted,
		    this,
		    &WinPanelWindow::onExplorerRestarted,
		    Qt::UniqueConnection
		);
		// Win+1 -> Win+2 -> Win+1: Windows can hide/cloak shell surfaces for the duration of the
		// native switch. QML's `visible` is unchanged, so re-assert the native side here.
		QObject::connect(
		    desktop::DesktopModel::instance(),
		    &desktop::DesktopModel::currentWorkspaceChanged,
		    this,
		    &WinPanelWindow::onDesktopChanged,
		    Qt::UniqueConnection
		);
	}
	this->window->setProperty("_dsRenderLayer", this->effectiveLayer());

	this->updateFlags();
	this->updateScreen();
}

void WinPanelWindow::onExplorerRestarted() {
	this->mPinnedHwnd = nullptr;
	this->mLastZOrderInsert = nullptr;
	if (this->window == nullptr || renderMode() || !this->window->isVisible()) return;
	this->applyNativeStyle(true);
	auto mode = this->bExclusionMode.value();
	auto zone = this->bcExclusiveZone.value();
	auto edge = this->bcExclusionEdge.value();
	if (mode != ExclusionMode::Ignore && zone > 0 && edge != 0) {
		this->releaseAppBar();
		this->updateDimensions();
	}
}

void WinPanelWindow::onDesktopChanged() {
	if (this->window == nullptr || renderMode()) return;
	this->recoverAfterDesktopSwitch();
	this->mDesktopSettleTimer.start();
}

void WinPanelWindow::recoverAfterDesktopSwitch() {
	if (this->window == nullptr || renderMode() || !this->window->isVisible()) return;
	auto* h = static_cast<HWND>(this->hwnd());
	bool nativeVisible = h != nullptr && IsWindowVisible(h);
	DWORD cloaked = 0;
	if (h != nullptr) DwmGetWindowAttribute(h, DWMWA_CLOAKED, &cloaked, sizeof(cloaked));
	const auto fix = panelSurfaceFix(true, nativeVisible, cloaked != 0, true);
	if (fix == PanelSurfaceFix::None) return;

	if (h != nullptr && fix == PanelSurfaceFix::ShowRepinAndRepaint) {
		// Do not activate: the foreground belongs to the app on the desktop we just entered.
		ShowWindowAsync(h, SW_SHOWNOACTIVATE);
	}
	if (h != nullptr) {
		auto* model = desktop::DesktopModel::instance();
		if (model->pinWindow(reinterpret_cast<quintptr>(h))) {
			this->mPinnedHwnd = h;
		} else if (!nativeVisible) {
			// Pinning can fail right after Explorer/virtual-desktop COM changes. At least bring
			// this shell surface to the desktop the user is looking at instead of leaving it lost.
			model->moveWindowToCurrentDesktop(reinterpret_cast<quintptr>(h));
		}
	}
	this->applyNativeStyle(true);
	if (this->window->contentItem() != nullptr) this->window->contentItem()->update();
	this->window->requestUpdate();
}

void WinPanelWindow::updateFlags() {
	if (this->window == nullptr) return;
	this->window->setProperty("_dsRenderLayer", this->effectiveLayer());

	auto flags = this->window->flags();
	auto wanted = flags | Qt::FramelessWindowHint | Qt::Tool | Qt::NoDropShadowWindowHint;
	wanted.setFlag(Qt::WindowStaysOnTopHint, this->effectiveAbove());
	wanted.setFlag(Qt::WindowStaysOnBottomHint, !this->effectiveAbove());
	wanted.setFlag(Qt::WindowDoesNotAcceptFocus, !this->effectiveFocusable());
	const bool flagsChanged = wanted != flags;
	if (flagsChanged) this->window->setFlags(wanted);
	this->applyNativeStyle(flagsChanged);

	// keyboardFocus None -> Exclusive/OnDemand (or focusable) on a shown panel: caelestia's drawers
	// window switches to OnDemand when the launcher opens; typing must go to it right away.
	auto wants = this->effectiveFocusable();
	if (wants != this->focusWanted) {
		this->focusWanted = wants;
		if (this->window->isVisible() && !renderMode()) {
			if (wants) QTimer::singleShot(0, this, &WinPanelWindow::takeKeyboardFocus);
			else this->restoreForeground();
		}
	}
}

void WinPanelWindow::takeKeyboardFocus() {
	auto* h = static_cast<HWND>(this->hwnd());
	if (h == nullptr || !this->window->isVisible() || !this->effectiveFocusable()) return;

	// Ensure the panel HWND is pinned across all virtual desktops (or moved to the current desktop)
	// BEFORE activating it; otherwise activating a panel created on Desktop 1 yanks Windows back to Desktop 1!
	auto* model = desktop::DesktopModel::instance();
	const auto qhwnd = reinterpret_cast<quintptr>(h);
	const int wsBefore = model->liveCurrentWorkspace();
	if (!model->pinWindow(qhwnd)) {
		model->moveWindowToCurrentDesktop(qhwnd);
	} else {
		this->mPinnedHwnd = h;
		const int pws = model->workspaceOf(qhwnd);
		if (pws > 0 && wsBefore > 0 && pws != wsBefore) model->moveWindowToCurrentDesktop(qhwnd);
	}

	auto* fg = GetForegroundWindow();
	if (fg != nullptr && fg != h && !ownWindow(fg) && IsWindowVisible(fg) && !IsIconic(fg)) {
		DWORD cloaked = 0;
		DwmGetWindowAttribute(fg, DWMWA_CLOAKED, &cloaked, sizeof(cloaked));
		const int fgWs = model->workspaceOf(reinterpret_cast<quintptr>(fg));
		if (cloaked == 0 && (fgWs <= 0 || wsBefore <= 0 || fgWs == wsBefore)) {
			this->prevForeground = reinterpret_cast<quintptr>(fg);
		} else {
			this->prevForeground = 0;
		}
	}
	forceForeground(h);
	this->window->requestActivate();
	QTimer::singleShot(150, this, [this] {
		// Only when nothing in the window holds focus (never steal it from a focused field).
		if (this->window && this->window->isActive() && this->window->activeFocusItem() == nullptr && this->window->contentItem())
			this->window->contentItem()->forceActiveFocus(Qt::ActiveWindowFocusReason);
	});
}

void WinPanelWindow::restoreForeground() {
	auto* h = static_cast<HWND>(this->hwnd());
	auto prev = reinterpret_cast<HWND>(this->prevForeground);
	this->prevForeground = 0;
	// Give the keyboard back to the window that had it, ONLY if it is still uncloaked, not minimized,
	// and on the current virtual desktop (never yank Windows back to Desktop 1 when closing Overview on an empty Desktop 3!).
	if (h == nullptr || prev == nullptr || !IsWindow(prev) || !IsWindowVisible(prev) || IsIconic(prev) || GetForegroundWindow() != h) return;
	DWORD cloaked = 0;
	if (SUCCEEDED(DwmGetWindowAttribute(prev, DWMWA_CLOAKED, &cloaked, sizeof(cloaked))) && cloaked != 0) return;
	auto* model = desktop::DesktopModel::instance();
	const int curWs = model->liveCurrentWorkspace();
	const int prevWs = model->workspaceOf(reinterpret_cast<quintptr>(prev));
	if (prevWs > 0 && curWs > 0 && prevWs != curWs) return;
	SetForegroundWindow(prev);
}

void WinPanelWindow::applyNativeStyle(bool forceZOrder) {
	auto* h = static_cast<HWND>(this->hwnd());
	if (h == nullptr) return;
	auto ex = GetWindowLongPtrW(h, GWL_EXSTYLE);
	auto wanted = ex | WS_EX_TOOLWINDOW;
	wanted &= ~static_cast<LONG_PTR>(WS_EX_APPWINDOW);
	if (this->effectiveFocusable()) wanted &= ~static_cast<LONG_PTR>(WS_EX_NOACTIVATE);
	else wanted |= WS_EX_NOACTIVATE;
	if (this->maskTransparent || this->mTransparentForInput) wanted |= WS_EX_TRANSPARENT | WS_EX_LAYERED;
	else wanted &= ~static_cast<LONG_PTR>(WS_EX_TRANSPARENT);
	const bool styleChanged = wanted != ex;
	if (styleChanged) SetWindowLongPtrW(h, GWL_EXSTYLE, wanted);

	if (this->window->isVisible()) {
		if (this->mPinnedHwnd != h) {
			if (desktop::DesktopModel::instance()->pinWindow(reinterpret_cast<quintptr>(h))) {
				this->mPinnedHwnd = h;
			}
		}
		// Game mode: below everything (HWND_BOTTOM also clears topmost), so the game is alone on top.
		auto above = this->effectiveAbove() && !this->demotedForFullscreen();
		auto insertAfter = above ? HWND_TOPMOST : HWND_BOTTOM;
		if (forceZOrder || styleChanged || this->mLastZOrderInsert != insertAfter) {
			if (!above && (GetWindowLongPtrW(h, GWL_EXSTYLE) & WS_EX_TOPMOST)) {
				SetWindowPos(h, HWND_NOTOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
			}
			SetWindowPos(h, insertAfter, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_NOOWNERZORDER);
			this->mLastZOrderInsert = insertAfter;
		}
	}
}

void WinPanelWindow::onWindowPosChanging(void* windowPos) {
	// Keep bottom-layer panels (and, in game mode, lowered ones: Qt re-asserts topmost on show) at
	// the bottom of the z-order.
	if (this->effectiveAbove() && !this->demotedForFullscreen()) return;
	auto* pos = static_cast<WINDOWPOS*>(windowPos);
	if (!(pos->flags & SWP_NOZORDER)) pos->hwndInsertAfter = HWND_BOTTOM;
}

void WinPanelWindow::onBackingVisibleChanged() {
	if (this->window == nullptr) return;
	if (this->window->isVisible()) {
		// Position on the tracked monitor BEFORE applyNativeStyle() so demotedForFullscreen()
		// inspects the panel's real HMONITOR rather than primary (0,0).
		this->updateDimensions();
		this->applyNativeStyle(true);
		if (this->inputMaskActive) this->pollMask();
		QMetaObject::invokeMethod(this, "updateDimensionsSlot", Qt::QueuedConnection);
		this->focusWanted = this->effectiveFocusable();
		if (this->focusWanted && (this->bKeyboardFocus.value() == FocusExclusive || intentRecent()))
			QTimer::singleShot(0, this, &WinPanelWindow::takeKeyboardFocus);
	} else {
		this->mLastZOrderInsert = nullptr;
		this->restoreForeground();
		this->releaseAppBar();
		relayoutOthers(this);
	}
}

void WinPanelWindow::trySetWidth(qint32 /*implicitWidth*/) {
	if (!this->bAnchors.value().horizontalConstraint()) {
		this->updateDimensions();
	}
}

void WinPanelWindow::trySetHeight(qint32 /*implicitHeight*/) {
	if (!this->bAnchors.value().verticalConstraint()) {
		this->updateDimensions();
	}
}

void WinPanelWindow::setScreen(QuickshellScreenInfo* screen) {
	this->ProxyWindowBase::setScreen(screen);
	this->updateScreen();
}

void WinPanelWindow::updateScreen() {
	auto* screen = this->mScreen ? this->mScreen : (this->window ? this->window->screen() : nullptr);
	if (screen == nullptr) screen = QGuiApplication::primaryScreen();
	if (screen == this->mTrackedScreen) {
		this->updateDimensions();
		return;
	}
	if (this->mTrackedScreen) QObject::disconnect(this->mTrackedScreen, nullptr, this, nullptr);
	this->mTrackedScreen = screen;
	if (screen) {
		QObject::connect(screen, &QScreen::geometryChanged, this, &WinPanelWindow::updateDimensionsSlot);
		QObject::connect(screen, &QScreen::availableGeometryChanged, this, &WinPanelWindow::updateDimensionsSlot);
		QObject::connect(screen, &QObject::destroyed, this, &WinPanelWindow::onTrackedScreenDestroyed);
	}
	this->releaseAppBar(); // monitor changed
	this->updateDimensions();
}

void WinPanelWindow::onTrackedScreenDestroyed(QObject* screen) {
	this->releaseAppBar();
	if (this->mTrackedScreen == screen) this->mTrackedScreen = nullptr;
	if (this->mScreen == screen) this->mScreen = nullptr;
	if (this->window && this->window->screen() && this->window->screen() != screen) {
		this->updateScreen();
	}
}

int WinPanelWindow::commitAppBar(Qt::Edge edge, int thickness, const RECT& monitorRc, const QRect& monitorRect, double scale) {
	auto* h = static_cast<HWND>(this->hwnd());
	auto* win = static_cast<WinProxiedWindow*>(this->window);
	if (h == nullptr || win == nullptr) return 0;

	auto& st = win->appbar;
	RECT granted {};
	gLastOwnAppBarCommitMs = QDateTime::currentMSecsSinceEpoch();
	auto ok = appbar::reserve(h, abEdge(edge), monitorRc, thickness, &granted);
	gLastOwnAppBarCommitMs = QDateTime::currentMSecsSinceEpoch();
	qCInfo(logPanel) << "AppBar reserve edge" << int(edge) << "thickness" << thickness << "ok" << ok
	                 << "granted" << granted.left << granted.top << granted.right << granted.bottom;
	if (!ok || !appbar::rectIntersectsMonitor(granted, monitorRc)) {
		if (ok) appbar::remove(h);
		st = {};
		this->mAppBarHwnd = nullptr;
		return 0;
	}

	this->mAppBarHwnd = h;
	auto check = appbar::checkGrantedLive(abEdge(edge), monitorRc, granted);
	if (check.explained())
		qCWarning(logPanel).noquote()
		    << QString("AppBar edge %1 granted %2 px inside the monitor edge: that space is Windows' taskbar, "
		               "hidden by Desktop Studio but still holding its app bar (not auto-hide). The runtime "
		               "switches it to auto-hide in exclusive mode; until then this bar stacks above it.")
		           .arg(int(edge))
		           .arg(check.gap);
	else if (check.gap > 0)
		qCInfo(logPanel) << "AppBar edge" << int(edge) << "offset" << check.gap << "px by other app bars"
		                 << "(hidden Desktop Studio taskbar:" << check.hiddenTaskbar << "px)";
	st.active = true;
	st.edge = int(edge);
	st.thickness = thickness;
	st.monitor = monitorRect;
	st.granted = granted;
	int rawOffset = 0;
	int monitorExtent = 0;
	switch (edge) {
	case Qt::TopEdge:
		rawOffset = granted.top - monitorRc.top;
		monitorExtent = monitorRc.bottom - monitorRc.top;
		break;
	case Qt::BottomEdge:
		rawOffset = monitorRc.bottom - granted.bottom;
		monitorExtent = monitorRc.bottom - monitorRc.top;
		break;
	case Qt::LeftEdge:
		rawOffset = granted.left - monitorRc.left;
		monitorExtent = monitorRc.right - monitorRc.left;
		break;
	case Qt::RightEdge:
		rawOffset = monitorRc.right - granted.right;
		monitorExtent = monitorRc.right - monitorRc.left;
		break;
	}
	const int maxOffset = std::max(0, monitorExtent - thickness);
	st.offsetPx = std::clamp(rawOffset, 0, maxOffset);
	// The work area moved with this bar: have this process's tiler re-read rcWork now
	// rather than wait for Explorer's SPI_SETWORKAREA broadcast (wm/manager.cpp).
	HWND tiler = nullptr;
	while ((tiler = FindWindowExW(nullptr, tiler, L"DesktopStudio.QmlHost.Tiling", nullptr)) != nullptr) {
		DWORD pid = 0;
		GetWindowThreadProcessId(tiler, &pid);
		if (pid == GetCurrentProcessId()) PostMessageW(tiler, WM_SETTINGCHANGE, SPI_SETWORKAREA, 0);
	}
	return static_cast<int>(std::lround(st.offsetPx / scale));
}

int WinPanelWindow::reserveAppBar(Qt::Edge edge, int zone, const QRect& screenGeo) {
	if (renderMode()) {
		// Emulate stacking: earlier exclusive panels on the same edge push this one inward.
		int offset = 0;
		for (const auto& p: panels()) {
			if (!p || p == this) break;
			if (p->trackedScreen() != this->trackedScreen() || p->bExclusionMode == ExclusionMode::Ignore) continue;
			if (p->computedExclusionEdge() == edge && p->computedExclusiveZone() > 0) offset += p->computedExclusiveZone();
		}
		return offset;
	}

	auto* h = static_cast<HWND>(this->hwnd());
	auto* win = static_cast<WinProxiedWindow*>(this->window);
	if (h == nullptr || win == nullptr || !this->window->isVisible()) {
		qCDebug(logPanel) << "AppBar reservation deferred (window not shown yet)";
		return 0;
	}

	HMONITOR monitor = nullptr;
	MONITORINFO mi {};
	if (!resolveTargetMonitor(this->mTrackedScreen, h, &monitor, &mi)) return 0;
	auto monitorRect = QRect(QPoint(mi.rcMonitor.left, mi.rcMonitor.top), QPoint(mi.rcMonitor.right - 1, mi.rcMonitor.bottom - 1));

	// Physical thickness: logical zone * the monitor's scale (logical screen vs physical monitor).
	auto scale = screenGeo.width() > 0 ? double(monitorRect.width()) / screenGeo.width() : 1.0;
	if (scale <= 0.0) scale = 1.0;
	auto thickness = static_cast<int>(std::lround(zone * scale));
	if (thickness <= 0) {
		this->releaseAppBar();
		return 0;
	}

	auto& st = win->appbar;
	if (st.active && st.edge == int(edge) && st.thickness == thickness && st.monitor == monitorRect) {
		this->mAppBarDebounceTimer.stop();
		this->mPendingAppBarEdge = -1;
		this->mPendingAppBarThickness = -1;
		return static_cast<int>(std::lround(st.offsetPx / scale));
	}
	if (!st.active || st.edge != int(edge) || st.monitor != monitorRect) {
		this->mAppBarDebounceTimer.stop();
		this->mPendingAppBarEdge = -1;
		this->mPendingAppBarThickness = -1;
		return this->commitAppBar(edge, thickness, mi.rcMonitor, monitorRect, scale);
	}
	// Already registered on the same edge/monitor: only thickness changed (e.g. bar animation).
	this->mPendingAppBarEdge = int(edge);
	this->mPendingAppBarThickness = thickness;
	this->mAppBarDebounceTimer.start();
	return static_cast<int>(std::lround(st.offsetPx / scale));
}

void WinPanelWindow::flushDebouncedAppBar() {
	if (this->window == nullptr || renderMode() || !this->window->isVisible()) return;
	if (this->mPendingAppBarEdge < 0 || this->mPendingAppBarThickness <= 0) return;
	auto* h = static_cast<HWND>(this->hwnd());
	auto* win = static_cast<WinProxiedWindow*>(this->window);
	if (h == nullptr || win == nullptr || !win->appbar.active) return;
	if (this->bExclusionMode.value() == ExclusionMode::Ignore || this->bcExclusiveZone.value() <= 0) return;

	const auto edge = static_cast<Qt::Edge>(this->mPendingAppBarEdge);
	const int thickness = this->mPendingAppBarThickness;
	this->mPendingAppBarEdge = -1;
	this->mPendingAppBarThickness = -1;

	HMONITOR monitor = nullptr;
	MONITORINFO mi {};
	if (!resolveTargetMonitor(this->mTrackedScreen, h, &monitor, &mi)) return;
	auto monitorRect = QRect(QPoint(mi.rcMonitor.left, mi.rcMonitor.top), QPoint(mi.rcMonitor.right - 1, mi.rcMonitor.bottom - 1));
	double scale = 1.0;
	if (this->mTrackedScreen) {
		auto screenGeo = qs::ds::screenGeometry(this->mTrackedScreen);
		if (screenGeo.width() > 0) scale = double(monitorRect.width()) / screenGeo.width();
	}
	if (scale <= 0.0) scale = 1.0;

	const int prevOffsetPx = win->appbar.offsetPx;
	this->commitAppBar(edge, thickness, mi.rcMonitor, monitorRect, scale);
	if (win->appbar.offsetPx != prevOffsetPx) {
		this->updateDimensions();
	}
	relayoutOthers(this);
}

void WinPanelWindow::releaseAppBar() {
	this->mAppBarDebounceTimer.stop();
	this->mAppBarPosChangedTimer.stop();
	this->mPendingAppBarEdge = -1;
	this->mPendingAppBarThickness = -1;
	if (this->window == nullptr || renderMode()) return;
	HWND removeHwnd = this->mAppBarHwnd;
	this->mAppBarHwnd = nullptr;
	if (!this->mDestroyingWindow) {
		auto* win = static_cast<WinProxiedWindow*>(this->window);
		if (this->window->handle() != nullptr) {
			removeHwnd = reinterpret_cast<HWND>(this->window->winId());
		}
		win->appbar = {};
	}
	if (removeHwnd != nullptr) appbar::remove(removeHwnd);
}

bool WinPanelWindow::demotedForFullscreen() const {
	if (qmlhost::sessionLockEngaged()) return false;
	if (!this->effectiveAbove()) return false;
	auto* h = static_cast<HWND>(this->hwnd());
	if (h == nullptr) return false;
	// The bar's own monitor (physical coordinates, like the full-screen window's HMONITOR).
	auto* barMonitor = MonitorFromWindow(h, MONITOR_DEFAULTTONEAREST);
	if (!gamemode::isMonitorFullscreen(barMonitor)) return false;
	return reinterpret_cast<HWND>(gFullscreenWindow) != h;
}

void WinPanelWindow::applyFullscreenState() {
	if (this->window == nullptr || renderMode()) return;
	this->applyNativeStyle();
}

int setFullscreenMonitor(quintptr monitor, quintptr window) {
	gFullscreenMonitor = monitor;
	gFullscreenWindow = window;
	int lowered = 0;
	for (const auto& p: panels()) {
		if (!p) continue;
		p->applyFullscreenState();
		if (p->demotedForFullscreen() && p->backingWindowVisibleWanted()) lowered++;
	}
	return lowered;
}

void WinPanelWindow::onAppBarPosChanged() {
	if (this->window == nullptr) return;
	this->mAppBarPosChangedTimer.start();
}

void WinPanelWindow::onAppBarPosChangedDebounced() {
	if (this->window == nullptr || renderMode() || !this->window->isVisible()) return;
	auto* win = static_cast<WinProxiedWindow*>(this->window);
	if (!win->appbar.active) return;
	auto* h = static_cast<HWND>(this->hwnd());
	HMONITOR monitor = nullptr;
	MONITORINFO mi {};
	if (!resolveTargetMonitor(this->mTrackedScreen, h, &monitor, &mi)) return;
	const auto edge = static_cast<Qt::Edge>(win->appbar.edge);
	RECT queried {};
	// Read-only ABM_QUERYPOS never broadcasts ABN_POSCHANGED back to sibling panels across monitors.
	if (appbar::queryPos(abEdge(edge), mi.rcMonitor, win->appbar.thickness, &queried) &&
	    EqualRect(&queried, &win->appbar.granted)) {
		return;
	}
	const qint64 now = QDateTime::currentMSecsSinceEpoch();
	if (now - gLastOwnAppBarCommitMs < 250 && EqualRect(&queried, &win->appbar.granted)) return;
	win->appbar.monitor = QRect(); // granted position changed; renegotiate ABM_SETPOS once
	this->updateDimensions();
}

void WinPanelWindow::updateDimensions() {
	if (this->window == nullptr || this->mTrackedScreen == nullptr || this->inUpdate) return;
	this->inUpdate = true;

	auto screenGeo = qs::ds::screenGeometry(this->mTrackedScreen);
	auto mode = this->bExclusionMode.value();
	auto zone = this->bcExclusiveZone.value();
	auto edge = this->bcExclusionEdge.value();
	auto exclusive = mode != ExclusionMode::Ignore && zone > 0 && edge != 0;

	// Area left by other reservations (Wayland "Normal": respect other layers' zones).
	QRect avail;
	if (renderMode()) {
		avail = screenGeo;
		for (const auto& p: panels()) {
			if (!p || p == this || p->trackedScreen() != this->trackedScreen()) continue;
			if (p->bExclusionMode == ExclusionMode::Ignore || !p->backingWindowVisibleWanted()) continue;
			auto pz = p->computedExclusiveZone();
			if (pz <= 0) continue;
			switch (p->computedExclusionEdge()) {
			case Qt::TopEdge: avail.setTop(qMax(avail.top(), screenGeo.top() + pz)); break;
			case Qt::BottomEdge: avail.setBottom(qMin(avail.bottom(), screenGeo.bottom() - pz)); break;
			case Qt::LeftEdge: avail.setLeft(qMax(avail.left(), screenGeo.left() + pz)); break;
			case Qt::RightEdge: avail.setRight(qMin(avail.right(), screenGeo.right() - pz)); break;
			default: break;
			}
		}
	} else {
		avail = this->mTrackedScreen->availableGeometry();
	}

	auto base = mode == ExclusionMode::Ignore ? screenGeo : avail;
	if (exclusive) {
		auto offset = this->reserveAppBar(edge, zone, screenGeo);
		switch (edge) {
		case Qt::TopEdge: base.setTop(screenGeo.top() + offset); break;
		case Qt::BottomEdge: base.setBottom(screenGeo.bottom() - offset); break;
		case Qt::LeftEdge: base.setLeft(screenGeo.left() + offset); break;
		case Qt::RightEdge: base.setRight(screenGeo.right() - offset); break;
		default: break;
		}
	} else {
		this->releaseAppBar();
	}

	auto anchors = this->bAnchors.value();
	auto margins = this->bMargins.value();
	QRect geometry;

	if (anchors.horizontalConstraint()) {
		geometry.setX(base.x() + margins.left);
		geometry.setWidth(base.width() - margins.left - margins.right);
	} else {
		if (anchors.mLeft) geometry.setX(base.x() + margins.left);
		else if (anchors.mRight) geometry.setX(base.x() + base.width() - this->implicitWidth() - margins.right);
		else geometry.setX(base.x() + base.width() / 2 - this->implicitWidth() / 2);
		geometry.setWidth(this->implicitWidth());
	}

	if (anchors.verticalConstraint()) {
		geometry.setY(base.y() + margins.top);
		geometry.setHeight(base.height() - margins.top - margins.bottom);
	} else {
		if (anchors.mTop) geometry.setY(base.y() + margins.top);
		else if (anchors.mBottom) geometry.setY(base.y() + base.height() - this->implicitHeight() - margins.bottom);
		else geometry.setY(base.y() + base.height() / 2 - this->implicitHeight() / 2);
		geometry.setHeight(this->implicitHeight());
	}

	if (geometry.width() < 1) geometry.setWidth(1);
	if (geometry.height() < 1) geometry.setHeight(1);

	auto changed = this->window->geometry() != geometry;
	if (changed) this->window->setGeometry(geometry);
	this->inUpdate = false;
	if (changed) this->applyFullscreenState();

	// Only tell other panels when this panel's reservation actually changed (or it moved while
	// reserving); unconditional relayouts ping-pong between exclusive panels and starve the loop.
	qint64 exclusionKey = exclusive ? (qint64(edge) << 32) | qint64(zone) : 0;
	auto exclusionChanged = exclusionKey != this->lastExclusionKey;
	this->lastExclusionKey = exclusionKey;
	if (exclusionChanged || (exclusive && changed)) relayoutOthers(this);
}

bool WinPanelWindow::backingWindowVisibleWanted() const {
	if (this->window == nullptr) return false;
	if (renderMode()) return this->window->property("_dsWantVisible").toBool();
	return this->window->isVisible();
}

// ---------------------------------------------------------------------------- mask

void WinPanelWindow::applyMask(const QRegion& mask, bool hasMask) {
	if (regionMaskMode() || renderMode()) {
		if (!renderMode()) this->ProxyWindowBase::applyMask(mask, hasMask);
		return;
	}

	// Input-only mask: drawing is never clipped; clicks outside the region pass through.
	if (!this->mNativeMaskCleared) {
		this->window->setMask(QRegion());
		this->mNativeMaskCleared = true;
	}
	this->inputMask = mask;
	this->inputMaskActive = hasMask && !mask.isEmpty();
	// HyprlandFocusGrab hit-tests presses against the input region.
	this->window->setProperty("_dsInputMask", this->inputMaskActive ? QVariant::fromValue(mask) : QVariant());

	bool flagChanged = false;
	bool styleDirty = false;
	const bool want = hasMask && mask.isEmpty();
	if (want != this->mTransparentForInput) {
		this->mTransparentForInput = want;
		this->window->setFlag(Qt::WindowTransparentForInput, want);
		flagChanged = true;
		styleDirty = true;
	}

	if (this->inputMaskActive) {
		if (!this->maskTimer.isActive()) this->maskTimer.start();
		this->pollMask();
	} else {
		this->maskTimer.stop();
		if (this->maskTransparent) {
			this->maskTransparent = false;
			styleDirty = true;
		}
	}
	// setFlag() recreates the native style; restore ours only when flags or maskTransparent changed.
	if (styleDirty) this->applyNativeStyle(flagChanged);
}

void WinPanelWindow::pollMask() {
	if (this->window == nullptr || !this->inputMaskActive) return;
	if (!this->window->isVisible() && !this->backingWindowVisibleWanted()) return;
	// Don't flip while a button is held (drag in progress).
	if ((GetAsyncKeyState(VK_LBUTTON) | GetAsyncKeyState(VK_RBUTTON) | GetAsyncKeyState(VK_MBUTTON)) & 0x8000) return;

	auto* h = static_cast<HWND>(this->hwnd());
	QPoint local;
	POINT pt {};
	if (h != nullptr && GetCursorPos(&pt) && ScreenToClient(h, &pt)) {
		local = clientPixelToLogical(pt.x, pt.y, this->window->devicePixelRatio());
	} else {
		local = this->window->mapFromGlobal(QCursor::pos());
	}
	auto inside = this->inputMask.contains(local);
	auto transparent = !inside;
	if (transparent != this->maskTransparent) {
		this->maskTransparent = transparent;
		if (h != nullptr) {
			auto ex = GetWindowLongPtrW(h, GWL_EXSTYLE);
			if (transparent) ex |= WS_EX_TRANSPARENT | WS_EX_LAYERED;
			else ex &= ~static_cast<LONG_PTR>(WS_EX_TRANSPARENT);
			SetWindowLongPtrW(h, GWL_EXSTYLE, ex);
		}
	}
}

// ---------------------------------------------------------------------------- interface

WinPanelInterface::WinPanelInterface(QObject* parent)
    : PanelWindowInterface(parent)
    , panel(new WinPanelWindow(this)) {
	this->connectSignals();
	// clang-format off
	QObject::connect(this->panel, &WinPanelWindow::anchorsChanged, this, &WinPanelInterface::anchorsChanged);
	QObject::connect(this->panel, &WinPanelWindow::marginsChanged, this, &WinPanelInterface::marginsChanged);
	QObject::connect(this->panel, &WinPanelWindow::exclusiveZoneChanged, this, &WinPanelInterface::exclusiveZoneChanged);
	QObject::connect(this->panel, &WinPanelWindow::exclusionModeChanged, this, &WinPanelInterface::exclusionModeChanged);
	QObject::connect(this->panel, &WinPanelWindow::aboveWindowsChanged, this, &WinPanelInterface::aboveWindowsChanged);
	QObject::connect(this->panel, &WinPanelWindow::focusableChanged, this, &WinPanelInterface::focusableChanged);
	QObject::connect(this->panel, &WinPanelWindow::layerChanged, this, &WinPanelInterface::dsLayerChanged);
	QObject::connect(this->panel, &WinPanelWindow::keyboardFocusChanged, this, &WinPanelInterface::dsKeyboardFocusChanged);
	// clang-format on
}

void WinPanelInterface::onReload(QObject* oldInstance) {
	QQmlEngine::setContextForObject(this->panel, QQmlEngine::contextForObject(this));
	auto* old = qobject_cast<WinPanelInterface*>(oldInstance);
	this->panel->reload(old != nullptr ? old->panel : nullptr);
}

ProxyWindowBase* WinPanelInterface::proxyWindow() const { return this->panel; }

// NOLINTBEGIN
#define proxyPair(type, get, set)                                                                  \
	type WinPanelInterface::get() const { return this->panel->get(); }                               \
	void WinPanelInterface::set(type value) { this->panel->set(value); }

proxyPair(Anchors, anchors, setAnchors);
proxyPair(Margins, margins, setMargins);
proxyPair(qint32, exclusiveZone, setExclusiveZone);
proxyPair(ExclusionMode::Enum, exclusionMode, setExclusionMode);
proxyPair(bool, focusable, setFocusable);
proxyPair(bool, aboveWindows, setAboveWindows);
#undef proxyPair
// NOLINTEND

int WinPanelInterface::dsLayer() const { return this->panel->layer(); }
void WinPanelInterface::setDsLayer(int layer) { this->panel->setLayer(layer); }
int WinPanelInterface::dsKeyboardFocus() const { return this->panel->keyboardFocus(); }
void WinPanelInterface::setDsKeyboardFocus(int focus) { this->panel->setKeyboardFocus(focus); }
QString WinPanelInterface::dsNamespace() const { return this->panel->ns; }
void WinPanelInterface::setDsNamespace(const QString& ns) {
	if (ns == this->panel->ns) return;
	this->panel->ns = ns;
	emit this->dsNamespaceChanged();
}

int renderLayerOf(QWindow* window) {
	auto v = window->property("_dsRenderLayer");
	// Non-panel windows (FloatingWindow, popups) sit between Bottom and Top.
	return v.isValid() ? v.toInt() * 2 : 3;
}

} // namespace qmlhost::win
