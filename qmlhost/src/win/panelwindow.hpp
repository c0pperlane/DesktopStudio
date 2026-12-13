#pragma once
// Windows PanelWindow backend (registered as Quickshell._WindowsOverlay.PanelWindow, which
// shadows the uncreatable Quickshell._Window.PanelWindow, like upstream's X11 backend).
//
// Frameless, transparent, tool window (no taskbar button), topmost unless the panel is below
// windows (aboveWindows = false or WlrLayershell.layer Bottom/Background -> bottom z-order).
// anchors/margins/implicit size place it on its screen; exclusiveZone reserves an AppBar edge.
// focusable (or WlrLayershell.keyboardFocus != None) toggles WS_EX_NOACTIVATE; turning it on while
// shown (or showing an Exclusive panel, or a focusable one right after a shortcut or click) takes
// the foreground and Qt focus, and turning it off hands the keyboard back to the previous window.
// The input mask is published as the QWindow property `_dsInputMask` (HyprlandFocusGrab). mask is an
// input-only region (cursor polling + WS_EX_TRANSPARENT); QMLHOST_MASK_MODE=region switches to
// upstream SetWindowRgn behaviour (which also clips drawing).
// In --render mode no native window is ever created: geometry is computed on the fake screen.

#include <qobject.h>
#include <qpointer.h>
#include <qproperty.h>
#include <qquickwindow.h>
#include <qregion.h>
#include <qscreen.h>
#include <qtimer.h>

#include <windows.h>

#include "core/util.hpp"
#include "window/panelinterface.hpp"
#include "window/proxywindow.hpp"

namespace qmlhost::win {

// Layer values mirror Quickshell.Wayland WlrLayer.
enum Layer : int { LayerBackground = 0, LayerBottom = 1, LayerTop = 2, LayerOverlay = 3 };
// Keyboard focus values mirror WlrKeyboardFocus.
enum KeyboardFocus : int { FocusNone = 0, FocusExclusive = 1, FocusOnDemand = 2 };

class WinPanelWindow;

class WinProxiedWindow: public ProxiedWindow {
	Q_OBJECT;

public:
	explicit WinProxiedWindow(ProxyWindowBase* proxy): ProxiedWindow(proxy) {}

	// AppBar cache lives with the native window (it survives reloads with it).
	struct AppBarState {
		bool active = false;
		int edge = -1;
		int thickness = 0;
		QRect monitor;
		RECT granted {};
		int offsetPx = 0; // granted offset from the monitor edge, physical px
	} appbar;

protected:
	bool nativeEvent(const QByteArray& eventType, void* message, qintptr* result) override;
};

class WinPanelWindow: public ProxyWindowBase {
	Q_OBJECT;

public:
	explicit WinPanelWindow(QObject* parent = nullptr);
	~WinPanelWindow() override;
	Q_DISABLE_COPY_MOVE(WinPanelWindow);

	ProxiedWindow* createQQuickWindow() override;
	void connectWindow() override;
	void trySetWidth(qint32 implicitWidth) override;
	void trySetHeight(qint32 implicitHeight) override;
	void setScreen(QuickshellScreenInfo* screen) override;
	void applyMask(const QRegion& mask, bool hasMask) override;

	[[nodiscard]] bool aboveWindows() const { return this->bAboveWindows; }
	void setAboveWindows(bool v) { this->bAboveWindows = v; }
	[[nodiscard]] Anchors anchors() const { return this->bAnchors; }
	void setAnchors(Anchors v) { this->bAnchors = v; }
	[[nodiscard]] qint32 exclusiveZone() const { return this->bExclusiveZone; }
	void setExclusiveZone(qint32 v) {
		Qt::beginPropertyUpdateGroup();
		this->bExclusiveZone = v;
		this->bExclusionMode = ExclusionMode::Normal;
		Qt::endPropertyUpdateGroup();
	}
	[[nodiscard]] ExclusionMode::Enum exclusionMode() const { return this->bExclusionMode; }
	void setExclusionMode(ExclusionMode::Enum v) { this->bExclusionMode = v; }
	[[nodiscard]] Margins margins() const { return this->bMargins; }
	void setMargins(Margins v) { this->bMargins = v; }
	[[nodiscard]] bool focusable() const { return this->bFocusable; }
	void setFocusable(bool v) { this->bFocusable = v; }

	[[nodiscard]] int layer() const { return this->bLayer; }
	void setLayer(int v) { this->bLayer = v; }
	[[nodiscard]] int keyboardFocus() const { return this->bKeyboardFocus; }
	void setKeyboardFocus(int v) { this->bKeyboardFocus = v; }
	QString ns;

	// Effective values.
	[[nodiscard]] bool effectiveAbove() const;
	[[nodiscard]] bool effectiveFocusable() const;
	[[nodiscard]] int effectiveLayer() const;
	[[nodiscard]] qint32 computedExclusiveZone() const { return this->bcExclusiveZone; }
	[[nodiscard]] Qt::Edge computedExclusionEdge() const { return this->bcExclusionEdge; }

	[[nodiscard]] bool backingWindowVisibleWanted() const;
	// Game mode (host/gamemode.hpp): a topmost panel on the monitor of the full-screen app drops to
	// the bottom of the z-order; its AppBar stays reserved (no work-area change).
	[[nodiscard]] bool demotedForFullscreen() const;
	void applyFullscreenState();
	void onAppBarPosChanged();
	void onWindowPosChanging(void* windowPos);
	void syncInputMask() { this->pollMask(); }

signals:
	void anchorsChanged();
	void exclusiveZoneChanged();
	void exclusionModeChanged();
	void marginsChanged();
	void aboveWindowsChanged();
	void focusableChanged();
	void layerChanged();
	void keyboardFocusChanged();

private slots:
	void updateDimensionsSlot() { this->updateDimensions(); }
	// Foreground + Qt activation when the panel starts wanting the keyboard (see updateFlags).
	void takeKeyboardFocus();
	void onBackingVisibleChanged();
	void pollMask();
	void flushDebouncedAppBar();
	void onAppBarPosChangedDebounced();
	void onExplorerRestarted();
	void onTrackedScreenDestroyed(QObject* screen);
	void onDesktopChanged();
	void recoverAfterDesktopSwitch();

private:
	void updateScreen();
	void updateDimensions();
	void updateFlags();
	void applyNativeStyle(bool forceZOrder = false);
	int reserveAppBar(Qt::Edge edge, int zone, const QRect& screenGeo); // logical offset
	int commitAppBar(Qt::Edge edge, int thickness, const RECT& monitorRc, const QRect& monitorRect, double scale);
	void releaseAppBar();
	void restoreForeground();
	[[nodiscard]] QScreen* trackedScreen() const { return this->mTrackedScreen; }
	[[nodiscard]] void* hwnd() const;

	void updateDimensionsCb() { this->updateDimensions(); }
	void updateFlagsCb() { this->updateFlags(); }

	QPointer<QScreen> mTrackedScreen;
	bool inUpdate = false;
	// Last (edge, zone) this panel reserved; others are relaid out only when it changes, so two
	// exclusive panels do not queue relayouts of each other forever.
	qint64 lastExclusionKey = -1;
	QRegion inputMask;
	bool inputMaskActive = false;
	bool maskTransparent = false;
	bool mNativeMaskCleared = false;
	bool mTransparentForInput = false;
	HWND mPinnedHwnd = nullptr;
	HWND mLastZOrderInsert = nullptr;
	HWND mAppBarHwnd = nullptr;
	bool mDestroyingWindow = false;
	QTimer maskTimer;
	QTimer mAppBarDebounceTimer;
	QTimer mAppBarPosChangedTimer;
	QTimer mDesktopSettleTimer;
	int mPendingAppBarEdge = -1;
	int mPendingAppBarThickness = -1;
	bool focusWanted = false;
	quintptr prevForeground = 0; // foreign window that had the keyboard before we took it

	// clang-format off
	Q_OBJECT_BINDABLE_PROPERTY_WITH_ARGS(WinPanelWindow, bool, bAboveWindows, true, &WinPanelWindow::aboveWindowsChanged);
	Q_OBJECT_BINDABLE_PROPERTY(WinPanelWindow, bool, bFocusable, &WinPanelWindow::focusableChanged);
	Q_OBJECT_BINDABLE_PROPERTY(WinPanelWindow, Anchors, bAnchors, &WinPanelWindow::anchorsChanged);
	Q_OBJECT_BINDABLE_PROPERTY(WinPanelWindow, Margins, bMargins, &WinPanelWindow::marginsChanged);
	Q_OBJECT_BINDABLE_PROPERTY(WinPanelWindow, qint32, bExclusiveZone, &WinPanelWindow::exclusiveZoneChanged);
	Q_OBJECT_BINDABLE_PROPERTY_WITH_ARGS(WinPanelWindow, ExclusionMode::Enum, bExclusionMode, ExclusionMode::Auto, &WinPanelWindow::exclusionModeChanged);
	Q_OBJECT_BINDABLE_PROPERTY_WITH_ARGS(WinPanelWindow, int, bLayer, LayerTop, &WinPanelWindow::layerChanged);
	Q_OBJECT_BINDABLE_PROPERTY_WITH_ARGS(WinPanelWindow, int, bKeyboardFocus, FocusNone, &WinPanelWindow::keyboardFocusChanged);
	Q_OBJECT_BINDABLE_PROPERTY(WinPanelWindow, qint32, bcExclusiveZone);
	Q_OBJECT_BINDABLE_PROPERTY(WinPanelWindow, Qt::Edge, bcExclusionEdge);

	QS_BINDING_SUBSCRIBE_METHOD(WinPanelWindow, bAboveWindows, updateFlagsCb, onValueChanged);
	QS_BINDING_SUBSCRIBE_METHOD(WinPanelWindow, bFocusable, updateFlagsCb, onValueChanged);
	QS_BINDING_SUBSCRIBE_METHOD(WinPanelWindow, bLayer, updateFlagsCb, onValueChanged);
	QS_BINDING_SUBSCRIBE_METHOD(WinPanelWindow, bKeyboardFocus, updateFlagsCb, onValueChanged);
	QS_BINDING_SUBSCRIBE_METHOD(WinPanelWindow, bAnchors, updateDimensionsCb, onValueChanged);
	QS_BINDING_SUBSCRIBE_METHOD(WinPanelWindow, bMargins, updateDimensionsCb, onValueChanged);
	QS_BINDING_SUBSCRIBE_METHOD(WinPanelWindow, bcExclusiveZone, updateDimensionsCb, onValueChanged);
	QS_BINDING_SUBSCRIBE_METHOD(WinPanelWindow, bcExclusionEdge, updateDimensionsCb, onValueChanged);
	// clang-format on
};

class WinPanelInterface: public PanelWindowInterface {
	Q_OBJECT;
	// Set by the Quickshell.Wayland WlrLayershell attached object (see src/modules/wayland).
	Q_PROPERTY(int _dsLayer READ dsLayer WRITE setDsLayer NOTIFY dsLayerChanged);
	Q_PROPERTY(int _dsKeyboardFocus READ dsKeyboardFocus WRITE setDsKeyboardFocus NOTIFY dsKeyboardFocusChanged);
	Q_PROPERTY(QString _dsNamespace READ dsNamespace WRITE setDsNamespace NOTIFY dsNamespaceChanged);

public:
	explicit WinPanelInterface(QObject* parent = nullptr);

	void onReload(QObject* oldInstance) override;
	[[nodiscard]] ProxyWindowBase* proxyWindow() const override;

	// NOLINTBEGIN
	[[nodiscard]] Anchors anchors() const override;
	void setAnchors(Anchors anchors) override;
	[[nodiscard]] Margins margins() const override;
	void setMargins(Margins margins) override;
	[[nodiscard]] qint32 exclusiveZone() const override;
	void setExclusiveZone(qint32 exclusiveZone) override;
	[[nodiscard]] ExclusionMode::Enum exclusionMode() const override;
	void setExclusionMode(ExclusionMode::Enum exclusionMode) override;
	[[nodiscard]] bool aboveWindows() const override;
	void setAboveWindows(bool aboveWindows) override;
	[[nodiscard]] bool focusable() const override;
	void setFocusable(bool focusable) override;
	// NOLINTEND

	[[nodiscard]] int dsLayer() const;
	void setDsLayer(int layer);
	[[nodiscard]] int dsKeyboardFocus() const;
	void setDsKeyboardFocus(int focus);
	[[nodiscard]] QString dsNamespace() const;
	void setDsNamespace(const QString& ns);

signals:
	void dsLayerChanged();
	void dsKeyboardFocusChanged();
	void dsNamespaceChanged();

private:
	WinPanelWindow* panel;
};

// Game mode: the HMONITOR whose full-screen app is in front (0: none). Re-applies every panel's
// z-order; returns the number of shown panels now below the game.
int setFullscreenMonitor(quintptr monitor, quintptr window);

// Render-mode layer order for compositing (Background < Bottom < normal < Top < Overlay).
int renderLayerOf(QWindow* window);

} // namespace qmlhost::win
