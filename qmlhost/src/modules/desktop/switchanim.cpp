#include "switchanim.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>

#include <qcoreapplication.h>
#include <qdatetime.h>
#include <qdir.h>
#include <qfile.h>
#include <qfileinfo.h>
#include <qjsondocument.h>
#include <qjsonobject.h>
#include <qpointer.h>
#include <qstandardpaths.h>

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

	auto evalUncached = [&](const QString& sidecar) -> bool {
		if (!shellDir.isEmpty()) {
			const auto manifest = readJsonObject(QDir::fromNativeSeparators(shellDir) + "/shell.json");
			if (manifest.contains("desktopSwitchAnimation") && manifest.value("desktopSwitchAnimation").isBool()) {
				return manifest.value("desktopSwitchAnimation").toBool(true);
			}
		}
		if (QFileInfo::exists(sidecar)) {
			const auto obj = readJsonObject(sidecar);
			if (obj.contains("desktopSwitchAnimation") && obj.value("desktopSwitchAnimation").isBool()) {
				return obj.value("desktopSwitchAnimation").toBool(true);
			}
		}
		return params.dotfilesEnabled;
	};

	if (!sidecarOverride.isEmpty()) return evalUncached(sidecarOverride);

	struct AnimConfigCache {
		QElapsedTimer ttl;
		QString shellDir;
		QString sidecarPath;
		bool dotfilesEnabled = true;
		bool shellExists = false;
		QDateTime shellMtime;
		qint64 shellSize = -1;
		bool hasShellVal = false;
		bool shellVal = true;
		bool sidecarExists = false;
		QDateTime sidecarMtime;
		qint64 sidecarSize = -1;
		bool hasSidecarVal = false;
		bool sidecarVal = true;
		bool result = true;
	};
	static AnimConfigCache cache;
	const QString sidecar = defaultSidecarPath();
	if (cache.ttl.isValid() && cache.ttl.elapsed() < 500 &&
	    cache.shellDir == shellDir && cache.sidecarPath == sidecar &&
	    cache.dotfilesEnabled == params.dotfilesEnabled) {
		return cache.result;
	}

	const bool dirty = !cache.ttl.isValid() || cache.shellDir != shellDir || cache.sidecarPath != sidecar;
	const QString manifestPath = shellDir.isEmpty() ? QString() : (QDir::fromNativeSeparators(shellDir) + "/shell.json");
	if (!manifestPath.isEmpty()) {
		QFileInfo fi(manifestPath);
		const bool ex = fi.exists();
		const QDateTime mt = ex ? fi.lastModified() : QDateTime();
		const qint64 sz = ex ? fi.size() : -1;
		if (dirty || ex != cache.shellExists || mt != cache.shellMtime || sz != cache.shellSize) {
			cache.shellExists = ex;
			cache.shellMtime = mt;
			cache.shellSize = sz;
			const auto manifest = ex ? readJsonObject(manifestPath) : QJsonObject();
			cache.hasShellVal = manifest.contains("desktopSwitchAnimation") && manifest.value("desktopSwitchAnimation").isBool();
			cache.shellVal = cache.hasShellVal ? manifest.value("desktopSwitchAnimation").toBool(true) : true;
		}
	} else {
		cache.shellExists = false;
		cache.shellMtime = {};
		cache.shellSize = -1;
		cache.hasShellVal = false;
	}

	{
		QFileInfo fi(sidecar);
		const bool ex = fi.exists();
		const QDateTime mt = ex ? fi.lastModified() : QDateTime();
		const qint64 sz = ex ? fi.size() : -1;
		if (dirty || ex != cache.sidecarExists || mt != cache.sidecarMtime || sz != cache.sidecarSize) {
			cache.sidecarExists = ex;
			cache.sidecarMtime = mt;
			cache.sidecarSize = sz;
			const auto obj = ex ? readJsonObject(sidecar) : QJsonObject();
			cache.hasSidecarVal = obj.contains("desktopSwitchAnimation") && obj.value("desktopSwitchAnimation").isBool();
			cache.sidecarVal = cache.hasSidecarVal ? obj.value("desktopSwitchAnimation").toBool(true) : true;
		}
	}

	cache.shellDir = shellDir;
	cache.sidecarPath = sidecar;
	cache.dotfilesEnabled = params.dotfilesEnabled;
	cache.result = cache.hasShellVal ? cache.shellVal : (cache.hasSidecarVal ? cache.sidecarVal : params.dotfilesEnabled);
	cache.ttl.restart();
	return cache.result;
}

DesktopSwitchAnimator& DesktopSwitchAnimator::instance() {
	static QPointer<DesktopSwitchAnimator> anim;
	if (!anim) {
		anim = new DesktopSwitchAnimator(QCoreApplication::instance());
	}
	return *anim;
}

DesktopSwitchAnimator::DesktopSwitchAnimator(QObject* parent): QObject(parent) {
	this->mInFlightTimer.setSingleShot(true);
	QObject::connect(&this->mInFlightTimer, &QTimer::timeout, this, &DesktopSwitchAnimator::finish);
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

bool DesktopSwitchAnimator::switchWithAnimation(int fromId, int toId, WorkspaceBackend* backend, const std::function<void()>& afterSwitch) {
	if (!backend) return false;
	const bool animate = (fromId != toId) && this->shouldAnimate();
	const bool ok = backend->switchTo(toId, animate);
	if (!ok) {
		this->finish();
		return false;
	}
	if (animate) {
		constexpr int kNativeSwitchAnimMs = 280;
		this->mInFlight = true;
		this->mClock.restart();
		this->mInFlightTimer.start(kNativeSwitchAnimMs);
	} else {
		this->finish();
	}
	if (afterSwitch) afterSwitch();
	return true;
}

void DesktopSwitchAnimator::finish() {
	this->mInFlightTimer.stop();
	this->mInFlight = false;
}

void DesktopSwitchAnimator::shutdown() {
	this->finish();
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
