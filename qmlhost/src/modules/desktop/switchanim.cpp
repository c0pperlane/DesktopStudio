#include "switchanim.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>

#include <qcoreapplication.h>
#include <qdir.h>
#include <qfile.h>
#include <qfileinfo.h>
#include <qguiapplication.h>
#include <qjsondocument.h>
#include <qjsonobject.h>
#include <qpointer.h>
#include <qstandardpaths.h>
#include <qwindow.h>

#include <dwmapi.h>
#include <shellscalingapi.h>

#include "common.hpp"
#include "workspaces.hpp"

namespace qmlhost::desktop {

namespace {

#ifndef WDA_EXCLUDEFROMCAPTURE
#define WDA_EXCLUDEFROMCAPTURE 0x00000011
#endif

constexpr wchar_t kSlideWndClass[] = L"DesktopStudio.QmlHost.WorkspaceSlide";

bool batterySaverActive() {
	SYSTEM_POWER_STATUS ps {};
	return GetSystemPowerStatus(&ps) && (ps.SystemStatusFlag & 1) != 0;
}

bool gameModeActive() {
	auto* app = QCoreApplication::instance();
	return app && app->property("_dsGameMode").toBool();
}

QString defaultSidecarPath() {
	auto envPath = qEnvironmentVariable("QMLHOST_DESKTOP_SWITCH_FILE").trimmed();
	if (!envPath.isEmpty()) return QDir::fromNativeSeparators(envPath);
	auto localAppData = qEnvironmentVariable("LOCALAPPDATA").trimmed();
	if (localAppData.isEmpty()) localAppData = QStandardPaths::writableLocation(QStandardPaths::GenericDataLocation);
	return QDir::fromNativeSeparators(localAppData) + "/DesktopStudio/desktop-switch-animation.json";
}

QJsonObject readJsonObject(const QString& path) {
	QFile f(path);
	if (!f.exists() || !f.open(QFile::ReadOnly)) return {};
	return QJsonDocument::fromJson(f.read(65536)).object();
}

LRESULT CALLBACK slideWndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
	switch (msg) {
	case WM_ERASEBKGND: return 1;
	case WM_MOUSEACTIVATE: return MA_NOACTIVATE;
	case WM_NCHITTEST: return HTTRANSPARENT;
	default: return DefWindowProcW(hwnd, msg, wp, lp);
	}
}

ATOM ensureSlideClass() {
	static ATOM atom = 0;
	if (atom) return atom;
	WNDCLASSEXW wc {};
	wc.cbSize = sizeof(wc);
	wc.style = CS_NOCLOSE;
	wc.lpfnWndProc = slideWndProc;
	wc.hInstance = GetModuleHandleW(nullptr);
	wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
	wc.lpszClassName = kSlideWndClass;
	atom = RegisterClassExW(&wc);
	return atom;
}

void fillRect32(quint32* bits, const QSize& bufSize, const QRect& r, quint32 argb) {
	QRect clipped = r.intersected(QRect(QPoint(0, 0), bufSize));
	if (clipped.isEmpty() || !bits) return;
	for (int y = clipped.top(); y <= clipped.bottom(); ++y) {
		quint32* row = bits + static_cast<size_t>(y) * bufSize.width() + clipped.left();
		std::fill(row, row + clipped.width(), argb);
	}
}

void blitDib(HDC dstDc, const QSize& dstSize, const QPoint& dstPos, HDC srcDc, const QSize& srcSize, int alpha) {
	if (!dstDc || !srcDc || srcSize.isEmpty() || alpha <= 0) return;
	QRect target(dstPos, srcSize);
	QRect clipped = target.intersected(QRect(QPoint(0, 0), dstSize));
	if (clipped.isEmpty()) return;
	int sx = clipped.x() - dstPos.x();
	int sy = clipped.y() - dstPos.y();
	if (alpha >= 255) {
		BitBlt(dstDc, clipped.x(), clipped.y(), clipped.width(), clipped.height(), srcDc, sx, sy, SRCCOPY);
	} else {
		BLENDFUNCTION bf {};
		bf.BlendOp = AC_SRC_OVER;
		bf.SourceConstantAlpha = static_cast<BYTE>(std::clamp(alpha, 0, 255));
		bf.AlphaFormat = 0; // opaque source pixels scaled by SourceConstantAlpha
		AlphaBlend(dstDc, clipped.x(), clipped.y(), clipped.width(), clipped.height(), srcDc, sx, sy, clipped.width(), clipped.height(), bf);
	}
}

} // namespace

double evalSwitchBezier(const std::array<double, 4>& b, double x) {
	x = std::clamp(x, 0.0, 1.0);
	if (x <= 0.0) return 0.0;
	if (x >= 1.0) return 1.0;
	const double x1 = std::clamp(b[0], 0.0, 1.0);
	const double y1 = b[1];
	const double x2 = std::clamp(b[2], 0.0, 1.0);
	const double y2 = b[3];
	auto bx = [&](double t) { return 3.0 * (1.0 - t) * (1.0 - t) * t * x1 + 3.0 * (1.0 - t) * t * t * x2 + t * t * t; };
	auto by = [&](double t) { return 3.0 * (1.0 - t) * (1.0 - t) * t * y1 + 3.0 * (1.0 - t) * t * t * y2 + t * t * t; };
	double lo = 0.0, hi = 1.0, t = x;
	for (int i = 0; i < 24; ++i) {
		t = 0.5 * (lo + hi);
		if (bx(t) < x) lo = t;
		else hi = t;
	}
	return std::clamp(by(t), 0.0, 1.0);
}

SwitchFramePlan computeSwitchFrame(const QSize& size, int dir, double progress, const SwitchAnimParams& params, double dpiScale) {
	SwitchFramePlan out;
	const int sign = dir >= 0 ? 1 : -1;
	const double e = evalSwitchBezier(params.bezier, progress);
	const int gap = std::max(0, static_cast<int>(std::lround(params.gapLogicalPx * std::max(0.5, dpiScale))));
	const auto st = params.style.trimmed().toLower();

	if (st == "fade") {
		out.fromPos = QPoint(0, 0);
		out.toPos = QPoint(0, 0);
		out.fromAlpha = std::clamp(static_cast<int>(std::lround(255.0 * (1.0 - e))), 0, 255);
		out.toAlpha = 255;
		return out;
	}
	if (st.startsWith("slidefade") && !st.startsWith("slidefadevert")) {
		const int shift = std::max(1, static_cast<int>(std::lround(size.width() * 0.28)));
		out.fromPos = QPoint(static_cast<int>(std::lround(-sign * shift * e)), 0);
		out.toPos = QPoint(static_cast<int>(std::lround(sign * shift * (1.0 - e))), 0);
		out.fromAlpha = std::clamp(static_cast<int>(std::lround(255.0 * (1.0 - e))), 0, 255);
		out.toAlpha = std::clamp(static_cast<int>(std::lround(255.0 * e)), 0, 255);
		return out;
	}
	if (st.startsWith("slidevert") || st.startsWith("slidefadevert")) {
		const int travel = size.height() + gap;
		const int fy = static_cast<int>(std::lround(-sign * travel * e));
		const int ty = fy + sign * travel;
		out.fromPos = QPoint(0, fy);
		out.toPos = QPoint(0, ty);
		out.gapRect = sign > 0 ? QRect(0, fy + size.height(), size.width(), gap) : QRect(0, ty + size.height(), size.width(), gap);
		if (st.startsWith("slidefadevert")) {
			out.fromAlpha = std::clamp(static_cast<int>(std::lround(255.0 * (1.0 - e))), 0, 255);
		}
		return out;
	}

	// Default Hyprland "slide" (horizontal)
	const int travel = size.width() + gap;
	const int fx = static_cast<int>(std::lround(-sign * travel * e));
	const int tx = fx + sign * travel;
	out.fromPos = QPoint(fx, 0);
	out.toPos = QPoint(tx, 0);
	out.gapRect = sign > 0 ? QRect(fx + size.width(), 0, gap, size.height()) : QRect(tx + size.width(), 0, gap, size.height());
	return out;
}

bool isDesktopSwitchAnimationEnabled(const SwitchAnimParams& params, const QString& shellDir, const QString& sidecarOverride) {
	const auto env = qEnvironmentVariable("QMLHOST_DESKTOP_SWITCH_ANIM").trimmed().toLower();
	if (env == "0" || env == "false" || env == "off") return false;
	if (env == "1" || env == "true" || env == "on") return true;

	if (!shellDir.isEmpty()) {
		const auto manifest = readJsonObject(QDir::fromNativeSeparators(shellDir) + "/shell.json");
		if (manifest.contains("desktopSwitchAnimation") && manifest.value("desktopSwitchAnimation").isBool()) {
			return manifest.value("desktopSwitchAnimation").toBool(true);
		}
	}

	const QString sidecar = sidecarOverride.isEmpty() ? defaultSidecarPath() : sidecarOverride;
	if (QFileInfo::exists(sidecar)) {
		const auto obj = readJsonObject(sidecar);
		if (obj.contains("desktopSwitchAnimation") && obj.value("desktopSwitchAnimation").isBool()) {
			return obj.value("desktopSwitchAnimation").toBool(true);
		}
	}

	return params.dotfilesEnabled;
}

bool DesktopSwitchAnimator::DibBuf::ensure(const QSize& want) {
	if (want.width() <= 0 || want.height() <= 0) return false;
	if (this->dc && this->bmp && this->bits && this->size == want) return true;
	this->destroy();

	HDC screen = GetDC(nullptr);
	this->dc = CreateCompatibleDC(screen);
	ReleaseDC(nullptr, screen);
	if (!this->dc) return false;

	BITMAPINFO bmi {};
	bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
	bmi.bmiHeader.biWidth = want.width();
	bmi.bmiHeader.biHeight = -want.height(); // top-down
	bmi.bmiHeader.biPlanes = 1;
	bmi.bmiHeader.biBitCount = 32;
	bmi.bmiHeader.biCompression = BI_RGB;

	void* rawBits = nullptr;
	this->bmp = CreateDIBSection(this->dc, &bmi, DIB_RGB_COLORS, &rawBits, nullptr, 0);
	if (!this->bmp || !rawBits) {
		DeleteDC(this->dc);
		this->dc = nullptr;
		this->bmp = nullptr;
		return false;
	}
	this->oldObj = SelectObject(this->dc, this->bmp);
	this->bits = static_cast<quint32*>(rawBits);
	this->size = want;
	return true;
}

void DesktopSwitchAnimator::DibBuf::destroy() {
	if (this->dc) {
		if (this->oldObj) SelectObject(this->dc, this->oldObj);
		this->oldObj = nullptr;
	}
	if (this->bmp) {
		DeleteObject(this->bmp);
		this->bmp = nullptr;
	}
	if (this->dc) {
		DeleteDC(this->dc);
		this->dc = nullptr;
	}
	this->bits = nullptr;
	this->size = {};
}

DesktopSwitchAnimator& DesktopSwitchAnimator::instance() {
	static QPointer<DesktopSwitchAnimator> anim;
	if (!anim) {
		anim = new DesktopSwitchAnimator(QCoreApplication::instance());
	}
	return *anim;
}

DesktopSwitchAnimator::DesktopSwitchAnimator(QObject* parent): QObject(parent) {
	this->mAnimTimer.setTimerType(Qt::PreciseTimer);
	QObject::connect(&this->mAnimTimer, &QTimer::timeout, this, &DesktopSwitchAnimator::tick);
	this->mCaptureTimer.setSingleShot(true);
	QObject::connect(&this->mCaptureTimer, &QTimer::timeout, this, &DesktopSwitchAnimator::captureDestination);
	if (QCoreApplication::instance()) {
		onShutdown(this, [this] { this->shutdown(); });
	}
}

DesktopSwitchAnimator::~DesktopSwitchAnimator() { this->shutdown(); }

void DesktopSwitchAnimator::setParams(const SwitchAnimParams& params, const QString& shellDir) {
	this->mParams = params;
	if (!shellDir.isEmpty()) this->mShellDir = shellDir;
}

bool DesktopSwitchAnimator::shouldAnimate() const {
	if (fakeData() || renderMode() || batterySaverActive() || gameModeActive()) return false;
	return isDesktopSwitchAnimationEnabled(this->mParams, this->mShellDir);
}

void DesktopSwitchAnimator::compositeFrame(MonitorSurface& ms, const SwitchFramePlan& plan, bool hasDestination) {
	const QSize sz = ms.backDib.size;
	if (sz.isEmpty() || !ms.backDib.bits) return;
	constexpr quint32 kGapBg = 0xFF0E0E12u;
	fillRect32(ms.backDib.bits, sz, QRect(QPoint(0, 0), sz), kGapBg);

	if (hasDestination && plan.toAlpha >= 255 && plan.fromAlpha < 255 && plan.toPos == QPoint(0, 0) && plan.fromPos == QPoint(0, 0)) {
		// Pure fade: destination full underneath, outgoing fading on top.
		blitDib(ms.backDib.dc, sz, plan.toPos, ms.toDib.dc, ms.toDib.size, 255);
		blitDib(ms.backDib.dc, sz, plan.fromPos, ms.fromDib.dc, ms.fromDib.size, plan.fromAlpha);
		return;
	}
	if (hasDestination) {
		blitDib(ms.backDib.dc, sz, plan.toPos, ms.toDib.dc, ms.toDib.size, plan.toAlpha);
	}
	blitDib(ms.backDib.dc, sz, plan.fromPos, ms.fromDib.dc, ms.fromDib.size, plan.fromAlpha);
	if (!plan.gapRect.isEmpty()) {
		fillRect32(ms.backDib.bits, sz, plan.gapRect, kGapBg);
	}
}

void DesktopSwitchAnimator::presentSurface(MonitorSurface& ms, int fallbackAlpha) {
	if (!ms.hwnd || !IsWindow(ms.hwnd) || !ms.backDib.dc) return;
	if (ms.layeredFallback) {
		SetLayeredWindowAttributes(ms.hwnd, 0, static_cast<BYTE>(std::clamp(fallbackAlpha, 0, 255)), LWA_ALPHA);
	}
	HDC wndDc = GetDC(ms.hwnd);
	if (!wndDc) return;
	BitBlt(wndDc, 0, 0, ms.backDib.size.width(), ms.backDib.size.height(), ms.backDib.dc, 0, 0, SRCCOPY);
	ReleaseDC(ms.hwnd, wndDc);
}

void DesktopSwitchAnimator::raiseOwnPanelsAboveOverlays() {
	auto* gui = qobject_cast<QGuiApplication*>(QCoreApplication::instance());
	if (!gui) return;
	for (QWindow* qw: gui->topLevelWindows()) {
		if (!qw || !qw->isVisible()) continue;
		HWND ph = reinterpret_cast<HWND>(qw->winId());
		if (ph && IsWindow(ph) && (GetWindowLongPtrW(ph, GWL_EXSTYLE) & WS_EX_TOPMOST)) {
			SetWindowPos(ph, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_NOOWNERZORDER);
		}
	}
}

bool DesktopSwitchAnimator::switchWithAnimation(int fromId, int toId, WorkspaceBackend* backend, const std::function<void()>& afterSwitch) {
	if (!backend || fromId == toId || !this->shouldAnimate() || !ensureSlideClass()) {
		if (!backend) return false;
		bool ok = backend->switchTo(toId);
		if (ok && afterSwitch) afterSwitch();
		return ok;
	}

	struct MonDesc {
		QRect work;
		double scale = 1.0;
		int refreshHz = 60;
	};
	QVector<MonDesc> mons;
	EnumDisplayMonitors(
	    nullptr, nullptr,
	    [](HMONITOR hmon, HDC, LPRECT, LPARAM raw) -> BOOL {
		    MONITORINFOEXW mi {};
		    mi.cbSize = sizeof(mi);
		    if (!GetMonitorInfoW(hmon, &mi)) return TRUE;
		    MonDesc d;
		    d.work = QRect(mi.rcWork.left, mi.rcWork.top, mi.rcWork.right - mi.rcWork.left, mi.rcWork.bottom - mi.rcWork.top);
		    if (d.work.width() < 64 || d.work.height() < 64) return TRUE;
		    UINT dx = 96, dy = 96;
		    if (SUCCEEDED(GetDpiForMonitor(hmon, MDT_EFFECTIVE_DPI, &dx, &dy)) && dx > 0) d.scale = dx / 96.0;
		    DEVMODEW dm {};
		    dm.dmSize = sizeof(dm);
		    if (EnumDisplaySettingsW(mi.szDevice, ENUM_CURRENT_SETTINGS, &dm) && dm.dmDisplayFrequency > 1)
			    d.refreshHz = static_cast<int>(dm.dmDisplayFrequency);
		    reinterpret_cast<QVector<MonDesc>*>(raw)->append(d);
		    return TRUE;
	    },
	    reinterpret_cast<LPARAM>(&mons)
	);

	if (mons.isEmpty()) {
		bool ok = backend->switchTo(toId);
		if (ok && afterSwitch) afterSwitch();
		return ok;
	}

	while (this->mSurfaces.size() < mons.size()) {
		this->mSurfaces.append(new MonitorSurface());
	}
	for (qsizetype i = mons.size(); i < this->mSurfaces.size(); ++i) {
		if (this->mSurfaces[i]->hwnd && IsWindow(this->mSurfaces[i]->hwnd)) ShowWindow(this->mSurfaces[i]->hwnd, SW_HIDE);
	}

	HDC screenDc = GetDC(nullptr);
	int maxHz = 60;
	bool readyAny = false;
	for (qsizetype i = 0; i < mons.size(); ++i) {
		MonitorSurface& ms = *this->mSurfaces[i];
		const MonDesc& md = mons[i];
		maxHz = std::max(maxHz, md.refreshHz);
		ms.rect = md.work;
		ms.scale = md.scale;
		ms.refreshHz = md.refreshHz;

		const QSize sz = md.work.size();
		const bool hadInFlightFrame = this->mRunning && ms.backDib.size == sz && ms.backDib.bits != nullptr;
		if (!ms.fromDib.ensure(sz) || !ms.toDib.ensure(sz) || !ms.backDib.ensure(sz)) continue;

		if (!ms.hwnd || !IsWindow(ms.hwnd)) {
			ms.hwnd = CreateWindowExW(WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE | WS_EX_TRANSPARENT, kSlideWndClass, L"", WS_POPUP,
			                          md.work.x(), md.work.y(), sz.width(), sz.height(), nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
			if (!ms.hwnd) continue;
			ms.affinityExcluded = SetWindowDisplayAffinity(ms.hwnd, WDA_EXCLUDEFROMCAPTURE) != FALSE;
			if (!ms.affinityExcluded) {
				auto ex = GetWindowLongPtrW(ms.hwnd, GWL_EXSTYLE);
				SetWindowLongPtrW(ms.hwnd, GWL_EXSTYLE, ex | WS_EX_LAYERED);
				SetLayeredWindowAttributes(ms.hwnd, 0, 255, LWA_ALPHA);
				ms.layeredFallback = true;
			}
		}
		backend->pinWindow(ms.hwnd);

		if (hadInFlightFrame) {
			// Seamless mid-flight chaining if user switches workspaces rapidly.
			std::memcpy(ms.fromDib.bits, ms.backDib.bits, static_cast<size_t>(sz.width()) * sz.height() * sizeof(quint32));
		} else if (screenDc) {
			BitBlt(ms.fromDib.dc, 0, 0, sz.width(), sz.height(), screenDc, md.work.x(), md.work.y(), SRCCOPY);
		}
		std::memcpy(ms.backDib.bits, ms.fromDib.bits, static_cast<size_t>(sz.width()) * sz.height() * sizeof(quint32));

		SetWindowPos(ms.hwnd, HWND_TOPMOST, md.work.x(), md.work.y(), sz.width(), sz.height(),
		             SWP_SHOWWINDOW | SWP_NOACTIVATE | SWP_NOOWNERZORDER);
		presentSurface(ms, 255);
		readyAny = true;
	}
	if (screenDc) ReleaseDC(nullptr, screenDc);

	if (!readyAny) {
		bool ok = backend->switchTo(toId);
		if (ok && afterSwitch) afterSwitch();
		return ok;
	}

	this->raiseOwnPanelsAboveOverlays();
	GdiFlush();
	DwmFlush();

	this->mDir = (toId > fromId) ? 1 : -1;
	this->mDurationMs = std::clamp(this->mParams.durationMs, 100, 800);
	this->mInFlight = true;
	this->mRunning = true;
	this->mToCaptured = false;
	this->mClock.restart();

	const bool ok = backend->switchTo(toId);
	if (!ok) {
		this->finish();
		return false;
	}
	if (afterSwitch) afterSwitch();

	const int frameInterval = std::clamp(static_cast<int>(std::lround(1000.0 / maxHz)), 4, 16);
	this->mCaptureTimer.start(14);
	this->mAnimTimer.start(frameInterval);
	return true;
}

void DesktopSwitchAnimator::captureDestination() {
	if (!this->mRunning) return;
	HDC screenDc = GetDC(nullptr);
	if (screenDc) {
		for (MonitorSurface* ms: this->mSurfaces) {
			if (!ms || !ms->hwnd || !IsWindowVisible(ms->hwnd)) continue;
			if (ms->affinityExcluded && ms->toDib.dc) {
				BitBlt(ms->toDib.dc, 0, 0, ms->rect.width(), ms->rect.height(), screenDc, ms->rect.x(), ms->rect.y(), SRCCOPY);
			}
		}
		ReleaseDC(nullptr, screenDc);
	}
	this->mToCaptured = true;
	this->tick();
}

void DesktopSwitchAnimator::tick() {
	if (!this->mRunning) {
		this->mAnimTimer.stop();
		return;
	}
	const qint64 elapsed = this->mClock.elapsed();
	if (elapsed >= this->mDurationMs) {
		this->finish();
		return;
	}
	const double progress = std::clamp(static_cast<double>(elapsed) / this->mDurationMs, 0.0, 1.0);
	for (MonitorSurface* ms: this->mSurfaces) {
		if (!ms || !ms->hwnd || !IsWindowVisible(ms->hwnd)) continue;
		const auto plan = computeSwitchFrame(ms->rect.size(), this->mDir, progress, this->mParams, ms->scale);
		if (ms->layeredFallback) {
			SwitchAnimParams fadeFallback = this->mParams;
			fadeFallback.style = QStringLiteral("slidefade");
			const auto fp = computeSwitchFrame(ms->rect.size(), this->mDir, progress, fadeFallback, ms->scale);
			compositeFrame(*ms, fp, false);
			presentSurface(*ms, fp.fromAlpha);
		} else {
			compositeFrame(*ms, plan, this->mToCaptured);
			presentSurface(*ms, 255);
		}
	}
}

void DesktopSwitchAnimator::finish() {
	this->mAnimTimer.stop();
	this->mCaptureTimer.stop();
	this->mRunning = false;
	this->mInFlight = false;
	this->mToCaptured = false;
	for (MonitorSurface* ms: this->mSurfaces) {
		if (ms && ms->hwnd && IsWindow(ms->hwnd)) {
			ShowWindow(ms->hwnd, SW_HIDE);
		}
	}
}

void DesktopSwitchAnimator::shutdown() {
	this->finish();
	for (MonitorSurface* ms: this->mSurfaces) {
		if (!ms) continue;
		if (ms->hwnd && IsWindow(ms->hwnd)) DestroyWindow(ms->hwnd);
		ms->hwnd = nullptr;
		ms->fromDib.destroy();
		ms->toDib.destroy();
		ms->backDib.destroy();
		delete ms;
	}
	this->mSurfaces.clear();
}

bool selfTestTransitionSurface(QString* detailOut) {
	if (!ensureSlideClass()) {
		if (detailOut) *detailOut = "RegisterClassExW failed";
		return false;
	}
	HWND prevFg = GetForegroundWindow();
	const QSize sz(200, 100);
	HWND hwnd = CreateWindowExW(WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE | WS_EX_TRANSPARENT, kSlideWndClass, L"", WS_POPUP,
	                            -32000, -32000, sz.width(), sz.height(), nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
	if (!hwnd) {
		if (detailOut) *detailOut = "CreateWindowExW failed";
		return false;
	}
	SetWindowDisplayAffinity(hwnd, WDA_EXCLUDEFROMCAPTURE);

	HDC screen = GetDC(nullptr);
	HDC fromDc = CreateCompatibleDC(screen);
	HDC toDc = CreateCompatibleDC(screen);
	HDC backDc = CreateCompatibleDC(screen);
	ReleaseDC(nullptr, screen);

	auto makeDib = [&](HDC dc, quint32*& bitsOut) -> HBITMAP {
		BITMAPINFO bmi {};
		bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
		bmi.bmiHeader.biWidth = sz.width();
		bmi.bmiHeader.biHeight = -sz.height();
		bmi.bmiHeader.biPlanes = 1;
		bmi.bmiHeader.biBitCount = 32;
		bmi.bmiHeader.biCompression = BI_RGB;
		void* raw = nullptr;
		HBITMAP b = CreateDIBSection(dc, &bmi, DIB_RGB_COLORS, &raw, nullptr, 0);
		bitsOut = static_cast<quint32*>(raw);
		return b;
	};
	quint32 *fromBits = nullptr, *toBits = nullptr, *backBits = nullptr;
	HBITMAP fromBmp = makeDib(fromDc, fromBits);
	HBITMAP toBmp = makeDib(toDc, toBits);
	HBITMAP backBmp = makeDib(backDc, backBits);
	bool ok = fromBmp && toBmp && backBmp && fromBits && toBits && backBits;
	if (ok) {
		SelectObject(fromDc, fromBmp);
		SelectObject(toDc, toBmp);
		SelectObject(backDc, backBmp);
		fillRect32(fromBits, sz, QRect(QPoint(0, 0), sz), 0xFFFF2030u); // red outgoing workspace
		fillRect32(toBits, sz, QRect(QPoint(0, 0), sz), 0xFF2060FFu);   // blue incoming workspace

		SwitchAnimParams p;
		p.style = "slide";
		p.bezier = {0.0, 0.0, 1.0, 1.0}; // linear for exact midpoint test
		p.gapLogicalPx = 10;

		auto renderAt = [&](double t) {
			auto plan = computeSwitchFrame(sz, 1, t, p, 1.0);
			fillRect32(backBits, sz, QRect(QPoint(0, 0), sz), 0xFF0E0E12u);
			blitDib(backDc, sz, plan.toPos, toDc, sz, plan.toAlpha);
			blitDib(backDc, sz, plan.fromPos, fromDc, sz, plan.fromAlpha);
			if (!plan.gapRect.isEmpty()) fillRect32(backBits, sz, plan.gapRect, 0xFF0E0E12u);
		};

		SetWindowPos(hwnd, HWND_TOPMOST, -32000, -32000, sz.width(), sz.height(), SWP_SHOWWINDOW | SWP_NOACTIVATE | SWP_NOOWNERZORDER);
		renderAt(0.0);
		bool t0Ok = (backBits[50 * sz.width() + 100] & 0x00FFFFFFu) == 0x00FF2030u;
		renderAt(0.5);
		// At t = 0.5 with width 200 and gap 10 (travel = 210): from is at x = -105 (covers 0..94), gap 95..104, to is at x = 105 (covers 105..199)
		bool tMidOk = (backBits[50 * sz.width() + 20] & 0x00FFFFFFu) == 0x00FF2030u &&
		              (backBits[50 * sz.width() + 100] & 0x00FFFFFFu) == 0x000E0E12u &&
		              (backBits[50 * sz.width() + 160] & 0x00FFFFFFu) == 0x002060FFu;
		renderAt(1.0);
		bool t1Ok = (backBits[50 * sz.width() + 100] & 0x00FFFFFFu) == 0x002060FFu;

		HDC wndDc = GetDC(hwnd);
		if (wndDc) {
			BitBlt(wndDc, 0, 0, sz.width(), sz.height(), backDc, 0, 0, SRCCOPY);
			ReleaseDC(hwnd, wndDc);
		}
		bool noFocusSteal = GetForegroundWindow() == prevFg;
		bool clickThrough = SendMessageW(hwnd, WM_NCHITTEST, 0, 0) == HTTRANSPARENT &&
		                    SendMessageW(hwnd, WM_MOUSEACTIVATE, 0, 0) == MA_NOACTIVATE;
		ok = t0Ok && tMidOk && t1Ok && noFocusSteal && clickThrough;
		if (!ok && detailOut) {
			*detailOut = QString("t0=%1 tMid=%2 t1=%3 fg=%4 ct=%5").arg(t0Ok).arg(tMidOk).arg(t1Ok).arg(noFocusSteal).arg(clickThrough);
		}
	}

	DestroyWindow(hwnd);
	if (fromBmp) DeleteObject(fromBmp);
	if (toBmp) DeleteObject(toBmp);
	if (backBmp) DeleteObject(backBmp);
	if (fromDc) DeleteDC(fromDc);
	if (toDc) DeleteDC(toDc);
	if (backDc) DeleteDC(backDc);
	return ok;
}

} // namespace qmlhost::desktop
