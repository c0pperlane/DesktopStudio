#pragma once
// Directional desktop / Hyprland workspace switch transition (Enable Desktop Switch Animation).
//
// When DesktopModel::switchWorkspace(id) switches between virtual desktops:
//  - checks Desktop Studio's live sidecar (%LOCALAPPDATA%\DesktopStudio\desktop-switch-animation.json),
//    optional shell.json "desktopSwitchAnimation", and Hyprland's parsed `workspaces` animation config;
//  - delegates the transition natively to Windows via IVirtualDesktopManagerInternal::SwitchDesktopWithAnimation
//    (or SwitchDesktop when disabled) and tracks the ~280ms non-blocking in-flight window for WM layout.

#include <array>
#include <functional>

#include <qelapsedtimer.h>
#include <qobject.h>
#include <qpoint.h>
#include <qrect.h>
#include <qsize.h>
#include <qstring.h>
#include <qtimer.h>

#include <windows.h>

namespace qmlhost::desktop {

class WorkspaceBackend;

struct SwitchAnimParams {
	bool dotfilesEnabled = true;
	int durationMs = 240;
	QString style = QStringLiteral("slide"); // "slide" | "slidevert" | "slidefade" | "fade"
	std::array<double, 4> bezier {0.05, 0.9, 0.1, 1.0};
	int gapLogicalPx = 20;
};

struct SwitchFramePlan {
	QPoint fromPos;
	QPoint toPos;
	int fromAlpha = 255;
	int toAlpha = 255;
	QRect gapRect;
};

// Pure cubic-bezier evaluation (x1, y1, x2, y2) for x in [0, 1].
double evalSwitchBezier(const std::array<double, 4>& b, double x);

// Pure per-frame geometry for unit tests and the live compositor.
SwitchFramePlan computeSwitchFrame(const QSize& size, int dir, double progress, const SwitchAnimParams& params, double dpiScale = 1.0);

// Resolves whether desktop switch animation is currently enabled from env, optional shell manifest,
// and Desktop Studio's live desktop-switch-animation.json sidecar.
bool isDesktopSwitchAnimationEnabled(const SwitchAnimParams& params, const QString& shellDir = {}, const QString& sidecarOverride = {});

// Self-test helper: exercises real Win32 DibSurface + non-activating click-through popup composition
// offscreen without touching the user's live desktop or stealing foreground focus.
bool selfTestTransitionSurface(QString* detailOut = nullptr);

class DesktopSwitchAnimator: public QObject {
public:
	static DesktopSwitchAnimator& instance();

	void setParams(const SwitchAnimParams& params, const QString& shellDir = {});
	[[nodiscard]] const SwitchAnimParams& params() const { return this->mParams; }
	[[nodiscard]] bool shouldAnimate() const;
	[[nodiscard]] bool isInFlight() const { return this->mInFlight; }

	// Performs `backend->switchTo(toId, animate)` using native Windows desktop animation when enabled.
	// `afterSwitch` runs synchronously right after `backend->switchTo` succeeds so DesktopModel
	// updates optimistically and the tiling manager lays out incoming windows immediately.
	bool switchWithAnimation(int fromId, int toId, WorkspaceBackend* backend, const std::function<void()>& afterSwitch);

	void shutdown();

private:
	explicit DesktopSwitchAnimator(QObject* parent = nullptr);
	~DesktopSwitchAnimator() override;

	void finish();

	SwitchAnimParams mParams;
	QString mShellDir;
	QTimer mInFlightTimer;
	QElapsedTimer mClock;
	bool mInFlight = false;
};

} // namespace qmlhost::desktop
