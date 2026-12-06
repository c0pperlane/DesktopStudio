#include "manager.hpp"

#include <algorithm>
#include <cmath>
#include <mutex>
#include <unordered_set>
#include <vector>

#include <qcoreapplication.h>
#include <qdir.h>
#include <qdiriterator.h>
#include <qelapsedtimer.h>
#include <qfile.h>
#include <qfileinfo.h>
#include <qguiapplication.h>
#include <qjsonarray.h>
#include <qjsondocument.h>
#include <qloggingcategory.h>
#include <qpointer.h>
#include <qsavefile.h>
#include <qtimer.h>
#include <qwindow.h>

#include <windows.h>
// windows.h first
#include <dwmapi.h>
#include <windowsx.h>
#include <shellapi.h>
#include <shellscalingapi.h>

#include <QtCore/private/qzipreader_p.h>

#include "config.hpp"
#include "elevatedhelper.hpp"
#include "host/gamemode.hpp"
#include "layout.hpp"
#include "modules/desktop/common.hpp"
#include "modules/desktop/desktopmodel.hpp"
#include "modules/desktop/hotkeys.hpp"
#include "modules/desktop/shortcutdefaults.hpp"
#include "modules/desktop/switchanim.hpp"
#include "modules/desktop/winkeys.hpp"
#include "mousehook.hpp"
#include "policy.hpp"
#include "rules.hpp"

Q_LOGGING_CATEGORY(logWm, "qmlhost.tiling", QtInfoMsg);

namespace qmlhost::hyprland {
bool dispatchRequest(const QString& request); // modules/hyprland/dispatch.cpp
}

namespace qmlhost::wm {

using desktop::DesktopModel;

namespace {

// DWM attributes (Windows 11 SDK names; defined here for older SDK headers).
constexpr DWORD kDwmCornerPreference = 33; // DWMWA_WINDOW_CORNER_PREFERENCE
constexpr DWORD kDwmBorderColor = 34;      // DWMWA_BORDER_COLOR
constexpr COLORREF kColorDefault = 0xFFFFFFFF; // DWMWA_COLOR_DEFAULT
constexpr COLORREF kColorNone = 0xFFFFFFFE;    // DWMWA_COLOR_NONE
constexpr int kCornerDefault = 0, kCornerNone = 1, kCornerRound = 2, kCornerSmall = 3;
constexpr UINT kSwpFlags = SWP_NOZORDER | SWP_NOACTIVATE | SWP_NOOWNERZORDER | SWP_ASYNCWINDOWPOS;
constexpr unsigned kMaskVk = 0xE8;

// ---- crash safety: windows whose DWM attributes / topmost band we changed -------------------
std::mutex gTouchedMutex;            // NOLINT
std::vector<HWND> gTouched;          // NOLINT
std::vector<HWND> gTopmostTouched;   // NOLINT
LPTOP_LEVEL_EXCEPTION_FILTER gPrevFilter = nullptr; // NOLINT
bool gFilterInstalled = false;       // NOLINT

void resetDwm(HWND h) {
	COLORREF c = kColorDefault;
	DwmSetWindowAttribute(h, kDwmBorderColor, &c, sizeof(c));
	int corner = kCornerDefault;
	DwmSetWindowAttribute(h, kDwmCornerPreference, &corner, sizeof(corner));
}

void resetTopmost(HWND h) {
	SetWindowPos(h, HWND_NOTOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_NOOWNERZORDER | SWP_ASYNCWINDOWPOS);
}

void resetAllTouched() {
	std::vector<HWND> list;
	std::vector<HWND> topList;
	{
		std::lock_guard lock(gTouchedMutex);
		list.swap(gTouched);
		topList.swap(gTopmostTouched);
	}
	for (auto h: topList)
		if (IsWindow(h)) resetTopmost(h);
	for (auto h: list)
		if (IsWindow(h)) resetDwm(h);
}

LONG WINAPI crashFilter(EXCEPTION_POINTERS* info) {
	resetAllTouched();
	return gPrevFilter ? gPrevFilter(info) : EXCEPTION_CONTINUE_SEARCH;
}

void touch(HWND h) {
	std::lock_guard lock(gTouchedMutex);
	if (std::find(gTouched.begin(), gTouched.end(), h) == gTouched.end()) gTouched.push_back(h);
}
void untouch(HWND h) {
	std::lock_guard lock(gTouchedMutex);
	gTouched.erase(std::remove(gTouched.begin(), gTouched.end(), h), gTouched.end());
}
void touchTopmost(HWND h) {
	std::lock_guard lock(gTouchedMutex);
	if (std::find(gTopmostTouched.begin(), gTopmostTouched.end(), h) == gTopmostTouched.end()) gTopmostTouched.push_back(h);
}
void untouchTopmost(HWND h) {
	std::lock_guard lock(gTouchedMutex);
	gTopmostTouched.erase(std::remove(gTopmostTouched.begin(), gTopmostTouched.end(), h), gTopmostTouched.end());
}

// Managed set for the mouse hook thread.
std::mutex gManagedMutex;                  // NOLINT
std::unordered_set<HWND> gManagedSet;      // NOLINT

HWND toHwnd(WinId w) { return reinterpret_cast<HWND>(w); }
WinId toId(HWND h) { return reinterpret_cast<WinId>(h); }

QRect qrect(const RECT& r) { return QRect(r.left, r.top, r.right - r.left, r.bottom - r.top); }

QRect frameBounds(HWND h) {
	RECT r {};
	if (FAILED(DwmGetWindowAttribute(h, DWMWA_EXTENDED_FRAME_BOUNDS, &r, sizeof(r)))) GetWindowRect(h, &r);
	return qrect(r);
}

QRect windowRect(HWND h) {
	RECT r {};
	GetWindowRect(h, &r);
	return qrect(r);
}

// Outer (GetWindowRect) rect whose visible DWM frame is `visible`, scaled when crossing DPI monitors.
QRect outerFor(HWND h, const QRect& visible) {
	RECT wr {};
	GetWindowRect(h, &wr);
	RECT fb {};
	if (FAILED(DwmGetWindowAttribute(h, DWMWA_EXTENDED_FRAME_BOUNDS, &fb, sizeof(fb)))) fb = wr;
	int l = std::clamp(static_cast<int>(fb.left - wr.left), 0, 40);
	int t = std::clamp(static_cast<int>(fb.top - wr.top), 0, 40);
	int r = std::clamp(static_cast<int>(wr.right - fb.right), 0, 40);
	int b = std::clamp(static_cast<int>(wr.bottom - fb.bottom), 0, 40);
	double srcScale = 1.0;
	if (HMONITOR srcMon = MonitorFromWindow(h, MONITOR_DEFAULTTONEAREST)) {
		UINT dx = 96, dy = 96;
		if (SUCCEEDED(GetDpiForMonitor(srcMon, MDT_EFFECTIVE_DPI, &dx, &dy)) && dx > 0) srcScale = dx / 96.0;
	}
	double dstScale = srcScale;
	POINT pt {visible.center().x(), visible.center().y()};
	if (HMONITOR dstMon = MonitorFromPoint(pt, MONITOR_DEFAULTTONEAREST)) {
		UINT dx = 96, dy = 96;
		if (SUCCEEDED(GetDpiForMonitor(dstMon, MDT_EFFECTIVE_DPI, &dx, &dy)) && dx > 0) dstScale = dx / 96.0;
	}
	if (std::abs(dstScale - srcScale) > 1e-3) {
		l = policy::scaleBorderPx(l, srcScale, dstScale);
		t = policy::scaleBorderPx(t, srcScale, dstScale);
		r = policy::scaleBorderPx(r, srcScale, dstScale);
		b = policy::scaleBorderPx(b, srcScale, dstScale);
	}
	return QRect(visible.x() - l, visible.y() - t, visible.width() + l + r, visible.height() + t + b);
}

// The app's minimum visible size, asked with WM_GETMINMAXINFO (the system marshals it across
// processes). Invalid when the app does not set one, does not answer within 50 ms, or reports
// something implausible (the verify loop then learns the real one from a refused placement).
QSize askMinSize(HWND h, const QSize& workArea) {
	MINMAXINFO mmi {};
	mmi.ptMaxTrackSize = {100000, 100000};
	DWORD_PTR res = 0;
	if (!SendMessageTimeoutW(h, WM_GETMINMAXINFO, 0, reinterpret_cast<LPARAM>(&mmi), SMTO_ABORTIFHUNG | SMTO_ERRORONEXIT, 50, &res)) return {};
	auto outer = windowRect(h), visible = frameBounds(h);
	int w = mmi.ptMinTrackSize.x - std::max(0, outer.width() - visible.width());
	int hgt = mmi.ptMinTrackSize.y - std::max(0, outer.height() - visible.height());
	// Windows' own defaults (a caption and a few buttons) are no constraint worth a split move.
	if (w < 200 && hgt < 200) return {};
	if (workArea.isValid() && (w > workArea.width() * 0.9 || hgt > workArea.height() * 0.9)) return {};
	return QSize(std::max(w, 1), std::max(hgt, 1));
}

bool closeTo(const QRect& a, const QRect& b, int tol) {
	return std::abs(a.x() - b.x()) <= tol && std::abs(a.y() - b.y()) <= tol && std::abs(a.width() - b.width()) <= tol &&
	       std::abs(a.height() - b.height()) <= tol;
}

bool selfElevated() {
	static int v = -1;
	if (v < 0) {
		v = 0;
		HANDLE tok = nullptr;
		if (OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &tok)) {
			TOKEN_ELEVATION e {};
			DWORD n = 0;
			if (GetTokenInformation(tok, TokenElevation, &e, sizeof(e), &n)) v = e.TokenIsElevated ? 1 : 0;
			CloseHandle(tok);
		}
	}
	return v == 1;
}

// True when the process is elevated (or its token cannot be read: protected / other user).
bool processElevated(DWORD pid) {
	static QHash<DWORD, bool> cache;
	if (auto it = cache.constFind(pid); it != cache.constEnd()) return *it;
	bool elevated = false;
	HANDLE p = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
	if (!p) elevated = true;
	else {
		HANDLE tok = nullptr;
		if (OpenProcessToken(p, TOKEN_QUERY, &tok)) {
			TOKEN_ELEVATION e {};
			DWORD n = 0;
			if (GetTokenInformation(tok, TokenElevation, &e, sizeof(e), &n)) elevated = e.TokenIsElevated != 0;
			CloseHandle(tok);
		} else {
			elevated = true;
		}
		CloseHandle(p);
	}
	if (cache.size() > 512) cache.clear();
	cache.insert(pid, elevated);
	return elevated;
}

// Windows Battery Saver / Energy Saver: the only time window animations are skipped (Windows'
// own "Animation effects" setting does not turn them off; tiling.json "animations": false does).
bool batterySaverOn() {
	SYSTEM_POWER_STATUS ps {};
	return GetSystemPowerStatus(&ps) && (ps.SystemStatusFlag & 1) != 0;
}

// Cubic bezier easing (x1, y1, x2, y2), Hyprland-style curves.
double bezier(double x1, double y1, double x2, double y2, double x) {
	auto bx = [&](double t) { return 3 * (1 - t) * (1 - t) * t * x1 + 3 * (1 - t) * t * t * x2 + t * t * t; };
	auto by = [&](double t) { return 3 * (1 - t) * (1 - t) * t * y1 + 3 * (1 - t) * t * t * y2 + t * t * t; };
	double lo = 0, hi = 1, t = x;
	for (int i = 0; i < 24; i++) {
		t = (lo + hi) / 2;
		if (bx(t) < x) lo = t;
		else hi = t;
	}
	return by(t);
}

QJsonObject readJson(const QString& path) {
	QFile f(path);
	if (!f.open(QFile::ReadOnly)) return {};
	return QJsonDocument::fromJson(f.readAll()).object();
}

// ---- hypr config discovery ----------------------------------------------------------------
bool hasEntry(const FileSet& fs) { return fs.contains("hyprland.lua") || fs.contains("hyprland.conf"); }

FileSet hyprFromDir(const QString& dir) {
	if (dir.isEmpty() || !QFileInfo(dir).isDir()) return {};
	if (!QFileInfo::exists(dir + "/hyprland.lua") && !QFileInfo::exists(dir + "/hyprland.conf")) return {};
	return loadFileSet(dir);
}

FileSet hyprFromZip(const QString& zip, QString* where) {
	QZipReader reader(zip);
	if (!reader.isReadable()) return {};
	// The shallowest ".../hypr/hyprland.{lua,conf}" (dots-hyprland: dots/.config/hypr).
	QString prefix;
	const auto infos = reader.fileInfoList();
	for (const auto& fi: infos) {
		const auto& p = fi.filePath;
		for (const QString entry: {QStringLiteral("hypr/hyprland.lua"), QStringLiteral("hypr/hyprland.conf")}) {
			if (!p.endsWith(entry)) continue;
			if (p.size() > entry.size() && p[p.size() - entry.size() - 1] != '/') continue;
			auto cand = p.left(p.size() - entry.size()) + "hypr/";
			if (prefix.isEmpty() || cand.size() < prefix.size()) prefix = cand;
		}
	}
	if (prefix.isEmpty()) return {};
	FileSet out;
	qint64 total = 0;
	for (const auto& fi: infos) {
		if (!fi.isFile || !fi.filePath.startsWith(prefix)) continue;
		if (!fi.filePath.endsWith(".lua") && !fi.filePath.endsWith(".conf")) continue;
		if (out.size() >= 400 || total > 4 * 1024 * 1024) break;
		auto data = reader.fileData(fi.filePath);
		total += data.size();
		out.insert(fi.filePath.mid(prefix.size()), QString::fromUtf8(data));
	}
	if (where) *where = zip + "!" + prefix;
	return out;
}

QJsonObject manifestOf(const QString& shellDir) { return shellDir.isEmpty() ? QJsonObject() : readJson(shellDir + "/shell.json"); }

// Embedded per-config profiles (:/qmlhost/tiling/<id>.json, same keys as tiling.json + detect).
QJsonObject matchingProfile(const QString& configDir, QString* id) {
	QDirIterator it(":/qmlhost/tiling", {"*.json"}, QDir::Files);
	while (it.hasNext()) {
		auto obj = readJson(it.next());
		if (obj.isEmpty() || !desktop::shortcutDetectMatches(configDir, obj.value("detect").toObject())) continue;
		if (id) *id = obj.value("id").toString();
		return obj;
	}
	return {};
}

// ---- keybinds -------------------------------------------------------------------------------
QList<QPair<QString, QStringList>> defaultBinds() {
	QList<QPair<QString, QStringList>> b {
	    {"movefocus l", {"Win+Left"}},
	    {"movefocus r", {"Win+Right"}},
	    {"movefocus u", {"Win+Up"}},
	    {"movefocus d", {"Win+Down"}},
	    {"movewindow l", {"Win+Shift+Left"}},
	    {"movewindow r", {"Win+Shift+Right"}},
	    {"movewindow u", {"Win+Shift+Up"}},
	    {"movewindow d", {"Win+Shift+Down"}},
	    {"fullscreen 0", {"Win+F"}},
	    {"fullscreen 1", {"Win+Alt+F"}},
	    {"togglefloating", {"Win+Alt+Space"}},
	    {"killactive", {"Win+Q"}},
	    {"resizeactive -50 0", {"Win+Minus", "Win+Alt+Left"}},
	    {"resizeactive 50 0", {"Win+Equal", "Win+Alt+Right"}},
	    {"resizeactive 0 -50", {"Win+Shift+Minus", "Win+Alt+Up"}},
	    {"resizeactive 0 50", {"Win+Shift+Equal", "Win+Alt+Down"}},
	    {"centerwindow", {"Ctrl+Win+Backslash"}},
	    {"togglesplit", {"Win+J"}},
	    {"workspace e+1", {"Win+PageDown"}},
	    {"workspace e-1", {"Win+PageUp"}},
	    {"movetoworkspace e+1", {"Win+Alt+PageDown"}},
	    {"movetoworkspace e-1", {"Win+Alt+PageUp"}},
	};
	for (int i = 1; i <= 10; i++) {
		auto key = QString::number(i % 10);
		b.append({QString("workspace %1").arg(i), {"Win+" + key}});
		b.append({QString("movetoworkspace %1").arg(i), {"Win+Alt+" + key}});
		b.append({QString("movetoworkspacesilent %1").arg(i), {"Win+Shift+" + key}});
	}
	return b;
}

} // namespace

// =============================================================================================
class Manager: public QObject {
public:
	explicit Manager(const ShellContext& ctx);
	~Manager() override;

	void startWm();
	void shutdownWm();
	LRESULT onMessage(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp);
	void onMoveSize(DWORD event, HWND h);
	void onForegroundEvent(HWND h);
	int dispatch(const QString& name, const QString& arg);
	bool stateOf(WinId w, desktop::TilingWindowState& out) const;

private:
	struct Managed {
		HWND h = nullptr;
		TileDecision decision = TileDecision::Ignore;
		QString reason;
		bool inEngine = false;
		bool fresh = false;
		bool minimized = false;
		bool maximizedFs = false; // user-maximized tiled window = fullscreen 1
		QRect target;             // visible frame we placed it at
		bool hasTarget = false;
		qint64 placedAt = 0;
		QRect restoreRect;
		QList<qint64> fights;
		bool heavy = false;
		bool forcedFloat = false;
		qint64 managedAt = 0;      // tile/float decision is static after policy::kDecisionSettleMs
		bool decisionNoted = false; // logged once that a later reclassification was ignored
		bool fitted = false;       // was seen at its tile once: never floated for its size
		policy::RefusalProbe probe; // min-size learning needs a stable refusal
		bool viaHelper = false;   // elevated window: moved through the elevated helper
		QSize minSize;            // minimum visible size (asked or learned from a refused placement)
		QString minSizeMonitor;   // monitor whose DPI produced minSize
		double minSizeScale = 0.0;
		COLORREF border = kColorDefault;
		int corner = -1;
		bool borderSet = false;
		bool origTopmost = false;
		bool promotedTopmost = false;
	};
	struct Anim {
		QRect from, to;
		qint64 start = 0;
		int duration = 200;
		QRect lastSent;
		int sent = 0, skipped = 0;
	};
	struct Drag {
		HWND h = nullptr;
		int button = -1;
		QPoint start;
		QRect startRect; // visible
		bool tiled = false;
		QPoint last;
		int corner = 3; // resize corner: 0 tl, 1 tr, 2 bl, 3 br
	} drag;

	void loadConfig();
	void readScheme();
	void bindKeys();
	void unbindKeys();
	void pollFiles();

	void consider(WinId w, bool fresh);
	void forget(WinId w, bool resetBorder, const QString& why);
	// Every change of the tiling tree is logged at info level with its reason (the live log then
	// explains any rearrangement).
	void treeLog(WinId w, const QString& what) const;
	WindowTraits traitsOf(HWND h, const desktop::WindowInfo& info) const;
	WsKey keyOf(const desktop::WindowInfo& info) const;
	void markDirty(const WsKey& key) { this->dirty.insert(key), this->scheduleLayout(); }
	void markAllDirty() { this->dirtyAll = true, this->scheduleLayout(); }
	void scheduleLayout(int ms = 0) {
		if (!this->layoutTimer.isActive() || this->layoutTimer.remainingTime() > ms) this->layoutTimer.start(ms);
	}
	void performLayout();
	void place(Managed& m, const QRect& visible, bool animate);
	void setPos(Managed& m, const QRect& outer);
	void tick();
	void verify(WinId w);
	void forceFloat(Managed& m, WsKey key, const QSize& size, const QString& why);
	HWND effectiveActiveHwnd() const;
	void applyBorder(Managed& m, bool force = false);
	void applyAllBorders(bool force = false);
	void refreshBordersForFocus();
	void keepUntiledAboveTiles(bool fromPoll = false);
	void notifyState(WinId w);

	// Win32 calls on managed windows; elevated ones go through the helper.
	bool sysPos(HWND h, bool top, const QRect& r, UINT flags);
	void sysShow(HWND h, int sw);
	void sysDwm(HWND h, DWORD attr, DWORD value);
	void restoreBorder(HWND h);
	bool focusWin(WinId w);
	QString statusFile() const;
	void writeStatus();
	void helperConnected();
	void helperLost();

	struct MonitorGeo {
		int id = 0;
		QString name;
		QString description;
		HMONITOR hmon = nullptr;
		QRect monitor, work;
		double scale = 1;
		int refresh = 60;
	};
	QList<MonitorGeo> monitorGeos() const;
	QList<policy::MonitorArea> monitorAreas() const;
	MonitorGeo geoFor(const QString& name) const;
	QString monitorAt(const QPoint& p) const;
	void onMonitorsOrDpiChanged();
	void resetMinSizeFor(WinId w);
	void refreshMinSizeFor(WinId w, const QString& targetMon, bool queryIfOnTarget);
	bool moveWindowToMonitor(WinId w, const QString& targetMon);
	bool focusMonitor(const QString& target);
	bool moveCurrentWorkspaceToMonitor(const QString& target);
	bool swapActiveWorkspaces(const QString& arg);
	WinId focused() const;
	WinId resolveWindow(const QString& arg) const;
	bool floatToggle(WinId w, int mode);
	bool fullscreen(WinId w, int mode);
	bool moveDir(WinId w, Dir d, bool swapOnly);
	bool focusDir(WinId w, Dir d);
	bool resizeActive(WinId w, const QString& arg);
	bool moveActive(WinId w, const QString& arg);
	bool center(WinId w);

	void dragStart(int button, QPoint p);
	void dragMove(QPoint p);
	void dragEnd(QPoint p);
	// Tiled `w` dropped with the mouse at `p`: next to / swapped with the tile there, else onto
	// the monitor there, else back to its tile.
	void dropAt(WinId w, QPoint p, const WsKey& key);
	// Focus follows mouse (input:follow_mouse = 1): the pointer rested over another window.
	void checkHover();
	void applyHover() {
		bool on = this->started && policy::followMouseEnabled(this->cfg.followMouse);
		MouseDragHook::instance().setHover(on);
		if (on) this->hoverHealth.start();
		else this->hoverHealth.stop();
	}
	// Focus follows mouse: SetForegroundWindow past the foreground lock (true when `h` is in front).
	bool hoverFocus(HWND h, const char** how);
	// INFO for the first decisions and every refusal (rate-limited); `h` the window under the pointer.
	void hoverLog(const char* what, HWND h, bool failure);
	// Every 2 s: the mouse hook is alive and hover reports still arrive.
	void checkHoverHealth();
	int hoverLogs = 0;
	qint64 lastHoverFailLog = -100000;
	qint64 lastHoverMsg = 0;
	POINT lastHealthPos {};
	int hoverReinstalls = 0;

	ShellContext ctx;
	TilingConfig cfg;
	TilingEngine engine;
	QHash<QString, QColor> scheme;
	QColor schemeSurface;
	QHash<HWND, Managed> wins;
	QHash<HWND, Anim> anims;
	QSet<WsKey> dirty;
	bool dirtyAll = false;
	QSet<HWND> applyFloat;
	QHash<HWND, qint64> parkedAt; // windows out of the layout with their slot kept (engine.parkWindow)
	struct KeptDecision {
		TileDecision decision = TileDecision::Tile;
		qint64 managedAt = 0;
	};
	QHash<HWND, KeptDecision> parkedDecision; // a parked window comes back with its old decision
	QSet<WinId> selfNotify;
	QTimer layoutTimer, animTimer, pollTimer, hoverTimer, hoverHealth, borderSettleTimer;
	int borderSettlePass = 0;
	QElapsedTimer clock;
	int tickCount = 0;
	int refreshHz = 60;
	HWND msgWnd = nullptr;
	HWINEVENTHOOK moveSizeHook = nullptr;
	HWINEVENTHOOK focusHook = nullptr;
	HWND moveSizeWnd = nullptr;
	QRect moveSizeStart;
	QHash<int, QString> bindIds;
	int holdId = 0;
	QHash<QString, QPair<qint64, qint64>> fileStamps;
	QStringList watched;
	QString touchedFile;
	QSet<quintptr> persistedTouched;
	QSet<quintptr> persistedTopmost;
	ElevatedHelper helper;
	QSet<HWND> elevatedSkipped; // admin windows that would be managed but cannot be moved
	QSet<HWND> helperRefused;   // windows the helper will not touch (left alone)
	QByteArray lastStatus;
	bool started = false;
	bool zOrderDirty = true;
	qint64 lastZOrderScanAt = 0;
	QHash<QString, double> monitorScales;
	QList<QMetaObject::Connection> conns;
};

namespace {
Manager* gManager = nullptr; // NOLINT
HANDLE gMutex = nullptr;     // NOLINT
QPointer<QObject> gWatcher;  // NOLINT

LRESULT CALLBACK wndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
	if (gManager) return gManager->onMessage(hwnd, msg, wp, lp);
	return DefWindowProcW(hwnd, msg, wp, lp);
}

void CALLBACK moveSizeProc(HWINEVENTHOOK, DWORD event, HWND hwnd, LONG idObject, LONG idChild, DWORD, DWORD) {
	if (idObject != OBJID_WINDOW || idChild != CHILDID_SELF || !gManager) return;
	gManager->onMoveSize(event, hwnd);
}

void CALLBACK focusEventProc(HWINEVENTHOOK, DWORD event, HWND hwnd, LONG /*idObject*/, LONG /*idChild*/, DWORD, DWORD) {
	if (event != EVENT_SYSTEM_FOREGROUND || !gManager) return;
	gManager->onForegroundEvent(hwnd);
}
} // namespace

Manager::Manager(const ShellContext& c): QObject(QCoreApplication::instance()), ctx(c) {
	this->clock.start();
	this->layoutTimer.setSingleShot(true);
	QObject::connect(&this->layoutTimer, &QTimer::timeout, this, &Manager::performLayout);
	this->animTimer.setTimerType(Qt::PreciseTimer);
	QObject::connect(&this->animTimer, &QTimer::timeout, this, &Manager::tick);
	this->pollTimer.setInterval(1500);
	QObject::connect(&this->pollTimer, &QTimer::timeout, this, &Manager::pollFiles);
	this->hoverTimer.setSingleShot(true);
	this->hoverTimer.setInterval(80); // the pointer rests ~80 ms before focus follows it
	QObject::connect(&this->hoverTimer, &QTimer::timeout, this, &Manager::checkHover);
	this->hoverHealth.setInterval(1200);
	QObject::connect(&this->hoverHealth, &QTimer::timeout, this, &Manager::checkHoverHealth);
	this->borderSettleTimer.setSingleShot(true);
	QObject::connect(&this->borderSettleTimer, &QTimer::timeout, this, [this] {
		if (!this->started) return;
		this->applyAllBorders(true);
		if (this->borderSettlePass == 0) this->keepUntiledAboveTiles();
		++this->borderSettlePass;
		if (this->borderSettlePass == 1) this->borderSettleTimer.start(85);
		else if (this->borderSettlePass == 2) this->borderSettleTimer.start(160);
	});
}

Manager::~Manager() { this->shutdownWm(); }

void Manager::loadConfig() {
	auto home = this->ctx.homeDir;
	TilingConfig c = defaultTilingConfig();
	auto userPath = home + "/.config/qmlhost/tiling.json";
	auto user = readJson(userPath);
	auto hyprOverride = user.value("hyprConfig").toString();
	FileSet files;
	QString where;
	if (!hyprOverride.isEmpty()) {
		auto p = QDir::fromNativeSeparators(hyprOverride);
		if (p.startsWith("~/")) p = home + p.mid(1);
		if (QFileInfo(p).isFile()) p = QFileInfo(p).absolutePath();
		files = hyprFromDir(p);
		where = p;
	}
	if (!hasEntry(files)) {
		files = hyprFromDir(home + "/.config/hypr");
		where = home + "/.config/hypr";
	}
	auto manifest = manifestOf(this->ctx.shellDir);
	auto source = manifest.value("source").toObject();
	if (!hasEntry(files) && source.value("kind").toString() == "folder") {
		auto base = QDir::fromNativeSeparators(source.value("path").toString());
		auto sub = source.value("subdir").toString();
		QDir d(sub.isEmpty() ? base : base + "/" + sub);
		for (int i = 0; i < 6 && !hasEntry(files); i++) {
			for (const auto& cand: {d.filePath("hypr"), d.filePath(".config/hypr")}) {
				files = hyprFromDir(cand);
				if (hasEntry(files)) {
					where = cand;
					break;
				}
			}
			if (!d.cdUp()) break;
		}
	}
	if (!hasEntry(files) && source.value("kind").toString() == "zip") files = hyprFromZip(source.value("path").toString(), &where);
	QString profileId;
	auto profile = matchingProfile(this->ctx.configDir, &profileId);
	if (hasEntry(files)) {
		applyHyprConfig(files, c);
		c.sources = {QDir::toNativeSeparators(where)};
	} else if (!profile.isEmpty()) {
		applyTilingJson(profile, c);
		c.sources = {"built-in profile " + profileId + " (" + profile.value("source").toString() + ")"};
	} else {
		c.sources = {"defaults"};
	}
	if (!user.isEmpty()) {
		applyTilingJson(user, c);
		c.sources << QDir::toNativeSeparators(userPath);
	}
	this->cfg = c;
	this->engine.params = c.layout;
	for (auto it = c.workspaceLayout.begin(); it != c.workspaceLayout.end(); ++it) this->engine.workspaceLayout.insert(it.key(), it.value());
	this->engine.setLayout(c.layout.layout);
	desktop::SwitchAnimParams wsAnim;
	wsAnim.dotfilesEnabled = c.workspaceAnimations;
	wsAnim.durationMs = c.workspaceAnimMs;
	wsAnim.style = c.workspaceAnimStyle;
	wsAnim.bezier = c.workspaceBezier;
	wsAnim.gapLogicalPx = c.workspaceGap;
	desktop::DesktopSwitchAnimator::instance().setParams(wsAnim, this->ctx.shellDir);
	qCInfo(logWm).noquote() << QString("tiling config: layout %1, gaps %2/%3, border %4, rounding %5, active %6, inactive %7, %8 rule(s); from %9")
	                               .arg(c.layout.layout)
	                               .arg(c.layout.gapsIn.left)
	                               .arg(c.layout.gapsOut.left)
	                               .arg(c.borderSize)
	                               .arg(c.rounding)
	                               .arg(c.activeBorder.text(), c.inactiveBorder.text())
	                               .arg(c.rules.size())
	                               .arg(c.sources.join(", "));
	for (const auto& n: c.notes) qCInfo(logWm).noquote() << "tiling config:" << n;

	// Effective values for the user (never read back).
	QJsonObject eff {
	    {"comment", "Effective tiling settings (written by QmlHost at start; edit tiling.json to change them)."},
	    {"sources", QJsonArray::fromStringList(c.sources)},
	    {"layout", c.layout.layout},
	    {"gapsIn", c.layout.gapsIn.left},
	    {"gapsOut", QJsonArray {c.layout.gapsOut.top, c.layout.gapsOut.right, c.layout.gapsOut.bottom, c.layout.gapsOut.left}},
	    {"singleWindowGapsOut", c.layout.singleGapsOut},
	    {"borderSize", c.borderSize},
	    {"rounding", c.rounding},
	    {"activeBorder", c.activeBorder.text()},
	    {"inactiveBorder", c.inactiveBorder.text()},
	    {"animations", c.animations},
	    {"animationMs", c.animationMs},
	    {"followMouse", c.followMouse},
	    {"preserveSplit", c.layout.preserveSplit},
	    {"mfact", c.layout.mfact},
	};
	QJsonArray rules;
	for (const auto& r: c.rules)
		rules.append(QJsonObject {{"class", r.classRe}, {"title", r.titleRe}, {"float", r.floatIt}, {"source", r.source}});
	eff.insert("rules", rules);
	QDir().mkpath(home + "/.config/qmlhost");
	QSaveFile f(home + "/.config/qmlhost/tiling.effective.json");
	if (f.open(QFile::WriteOnly)) {
		f.write(QJsonDocument(eff).toJson(QJsonDocument::Indented));
		f.commit();
	}
}

void Manager::readScheme() {
	QStringList files;
	this->scheme = readSchemeColours(this->ctx.homeDir, &files);
	this->schemeSurface = this->scheme.value("surface", QColor("#1c1b1f"));
}

void Manager::pollFiles() {
	// Admin windows waiting: retry the helper (picks up a fresh install; throttled inside).
	if (!this->elevatedSkipped.isEmpty() && !this->helper.connected()) this->helper.ensure();
	this->writeStatus();
	bool changed = false;
	bool configChanged = false;
	for (const auto& p: this->watched) {
		QFileInfo fi(p);
		QPair<qint64, qint64> stamp {fi.exists() ? fi.lastModified().toMSecsSinceEpoch() : -1, fi.exists() ? fi.size() : -1};
		auto old = this->fileStamps.value(p, {-2, -2});
		if (old != stamp) {
			if (old.first != -2) {
				changed = true;
				if (p.endsWith("tiling.json") || p.endsWith(".conf") || p.endsWith(".lua")) configChanged = true;
			}
			this->fileStamps.insert(p, stamp);
		}
	}
	if (!changed) {
		if (HWND activeH = this->effectiveActiveHwnd()) {
			auto ait = this->wins.find(activeH);
			if (ait != this->wins.end()) this->applyBorder(ait.value(), true);
		}
		this->keepUntiledAboveTiles(true);
		return;
	}
	if (configChanged) {
		qCInfo(logWm) << "tiling/hyprland config changed; reloading";
		this->loadConfig();
		this->unbindKeys();
		this->bindKeys();
		this->applyHover();
		this->markAllDirty();
	}
	this->readScheme();
	this->zOrderDirty = true;
	this->applyAllBorders(true);
	this->keepUntiledAboveTiles(false);
}

void Manager::startWm() {
	if (this->started) return;
	this->started = true;
	gManager = this;
	if (!gFilterInstalled) {
		gFilterInstalled = true;
		gPrevFilter = SetUnhandledExceptionFilter(crashFilter);
		std::atexit(resetAllTouched);
	}
	// A previous run that was killed: give those windows their default borders and Z-order back.
	this->touchedFile = this->ctx.homeDir + "/.cache/qmlhost/tiling-touched.txt";
	{
		QFile f(this->touchedFile);
		if (f.open(QFile::ReadOnly)) {
			for (const auto& rawLine: QString::fromUtf8(f.readAll()).split('\n', Qt::SkipEmptyParts)) {
				auto line = rawLine.trimmed();
				if (line.startsWith("topmost:", Qt::CaseInsensitive)) {
					auto h = reinterpret_cast<HWND>(static_cast<quintptr>(line.mid(8).trimmed().toULongLong(nullptr, 16)));
					if (h && IsWindow(h)) resetTopmost(h);
				} else {
					auto h = reinterpret_cast<HWND>(static_cast<quintptr>(line.toULongLong(nullptr, 16)));
					if (h && IsWindow(h)) resetDwm(h);
				}
			}
			f.close();
			QFile::remove(this->touchedFile);
		}
	}
	this->loadConfig();
	this->readScheme();
	auto home = this->ctx.homeDir;
	this->watched = {
	    home + "/.config/qmlhost/tiling.json",
	    home + "/.local/state/caelestia/scheme.json",
	    home + "/.local/state/quickshell/user/generated/colors.json",
	    home + "/.config/hypr/hyprland.conf",
	    home + "/.config/hypr/hyprland.lua",
	    home + "/.config/hypr/custom/keybinds.lua",
	    home + "/.config/hypr/custom/general.lua",
	    home + "/.config/hypr/custom/rules.lua",
	    home + "/.config/caelestia/hypr-user.lua",
	    home + "/.config/caelestia/hypr-vars.lua",
	};
	this->pollFiles();
	this->pollTimer.start();

	WNDCLASSW wc {};
	wc.lpfnWndProc = wndProc;
	wc.hInstance = GetModuleHandleW(nullptr);
	wc.lpszClassName = L"DesktopStudio.QmlHost.Tiling";
	RegisterClassW(&wc);
	// A hidden top-level window: WM_SETTINGCHANGE (work area, animations) and WM_DISPLAYCHANGE
	// are broadcast to top-level windows only.
	this->msgWnd = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE, wc.lpszClassName, L"QmlHost tiling", WS_POPUP, 0, 0, 0, 0,
	                               nullptr, nullptr, wc.hInstance, nullptr);
	this->moveSizeHook = SetWinEventHook(EVENT_SYSTEM_MOVESIZESTART, EVENT_SYSTEM_MOVESIZEEND, nullptr, moveSizeProc, 0, 0,
	                                     WINEVENT_OUTOFCONTEXT | WINEVENT_SKIPOWNPROCESS);
	this->focusHook = SetWinEventHook(EVENT_SYSTEM_FOREGROUND, EVENT_SYSTEM_FOREGROUND, nullptr, focusEventProc, 0, 0,
	                                  WINEVENT_OUTOFCONTEXT);

	auto* model = DesktopModel::instance();
	this->conns << QObject::connect(model, &DesktopModel::windowAdded, this, [this](quintptr h) {
		this->zOrderDirty = true;
		this->consider(h, true);
	});
	this->conns << QObject::connect(model, &DesktopModel::windowRemoved, this, [this](quintptr h) {
		this->zOrderDirty = true;
		this->forget(h, false, "left the window list (closed, hidden or untitled)");
		this->helperRefused.remove(toHwnd(h));
		if (this->elevatedSkipped.remove(toHwnd(h))) this->writeStatus();
	});
	this->conns << QObject::connect(model, &DesktopModel::windowChanged, this, [this](quintptr h) {
		if (this->selfNotify.remove(h)) return;
		this->zOrderDirty = true;
		this->consider(h, false);
	});
	this->conns << QObject::connect(model, &DesktopModel::currentWorkspaceChanged, this, [this] {
		this->dirtyAll = true;
		this->zOrderDirty = true;
		this->scheduleLayout();
		this->refreshBordersForFocus();
		if (policy::followMouseEnabled(this->cfg.followMouse)) {
			const int delayMs = desktop::DesktopSwitchAnimator::instance().shouldAnimate() ? 320 : 140;
			this->hoverTimer.start(delayMs);
		}
	});
	this->conns << QObject::connect(model, &DesktopModel::monitorsChanged, this, [this] {
		this->zOrderDirty = true;
		this->onMonitorsOrDpiChanged();
	});
	this->conns << QObject::connect(model, &DesktopModel::activeWindowChanged, this, [this] {
		this->zOrderDirty = true;
		this->refreshBordersForFocus();
	});

	// Elevated helper callbacks run from inside a helper call: defer them.
	this->helper.onConnected = [this] { QTimer::singleShot(0, this, [this] { this->helperConnected(); }); };
	this->helper.onLost = [this] { QTimer::singleShot(0, this, [this] { this->helperLost(); }); };

	desktop::tilingDispatch() = [this](const QString& n, const QString& a) { return this->dispatch(n, a); };
	desktop::tilingState() = [this](quintptr h, desktop::TilingWindowState& s) { return this->stateOf(h, s); };

	auto& hook = MouseDragHook::instance();
	hook.isManaged = [](HWND h) {
		std::lock_guard lock(gManagedMutex);
		return gManagedSet.contains(h);
	};
	hook.setNotifyWindow(this->msgWnd);
	auto* hk = desktop::HotkeyManager::instance();
	this->conns << QObject::connect(hk, &desktop::HotkeyManager::pressed, this, [this](int id) {
		if (id == this->holdId && id) {
			MouseDragHook::instance().setArmed(true);
			return;
		}
		auto cmd = this->bindIds.value(id);
		if (!cmd.isEmpty()) hyprland::dispatchRequest(cmd);
	});
	this->conns << QObject::connect(hk, &desktop::HotkeyManager::released, this, [this](int id) {
		if (id == this->holdId && id) MouseDragHook::instance().setArmed(false);
	});
	this->bindKeys();
	this->applyHover();

	for (const auto& g: this->monitorGeos()) this->monitorScales.insert(g.name, g.scale);
	for (auto h: model->windowOrder()) this->consider(h, false);
	this->markAllDirty();
	this->writeStatus();
	qCInfo(logWm).noquote() << QString("tiling on: %1 window(s) managed, animations %2%3, focus follows mouse %4")
	                               .arg(this->wins.size())
	                               .arg(this->cfg.animations ? QString("%1 ms").arg(this->cfg.animationMs) : QString("off"))
	                               .arg(this->cfg.animations && batterySaverOn() ? " (skipped while battery saver is on)" : "")
	                               .arg(policy::followMouseEnabled(this->cfg.followMouse) ? "on" : QString("off (follow_mouse %1)").arg(this->cfg.followMouse));
}

void Manager::shutdownWm() {
	if (!this->started) return;
	this->started = false;
	for (const auto& c: this->conns) QObject::disconnect(c);
	this->conns.clear();
	desktop::tilingDispatch() = nullptr;
	desktop::tilingState() = nullptr;
	this->unbindKeys();
	this->hoverTimer.stop();
	this->hoverHealth.stop();
	this->borderSettleTimer.stop();
	MouseDragHook::instance().setHover(false);
	MouseDragHook::instance().setArmed(false);
	MouseDragHook::instance().shutdown();
	MouseDragHook::instance().setNotifyWindow(nullptr);
	this->layoutTimer.stop();
	this->animTimer.stop();
	this->pollTimer.stop();
	// Finish running animations at their target (windows stay where they are).
	for (auto it = this->anims.begin(); it != this->anims.end(); ++it)
		if (IsWindow(it.key())) this->sysPos(it.key(), false, it->to, kSwpFlags);
	this->anims.clear();
	for (auto it = this->wins.begin(); it != this->wins.end(); ++it) {
		if (it->promotedTopmost && !it->origTopmost && IsWindow(it.key())) resetTopmost(it.key());
		untouchTopmost(it.key());
		if (it->borderSet && IsWindow(it.key())) this->restoreBorder(it.key());
		untouch(it.key());
	}
	// The helper also restores the admin windows' frames when we disconnect.
	this->helper.onConnected = nullptr;
	this->helper.onLost = nullptr;
	this->helper.disconnect();
	this->elevatedSkipped.clear();
	this->helperRefused.clear();
	if (!this->statusFile().isEmpty()) QFile::remove(this->statusFile());
	this->lastStatus.clear();
	auto* model = DesktopModel::instance();
	auto ids = this->wins.keys();
	this->wins.clear();
	{
		std::lock_guard lock(gManagedMutex);
		gManagedSet.clear();
	}
	for (auto h: ids) emit model->windowChanged(toId(h)); // Hyprland: floating again
	resetAllTouched();
	this->persistedTouched.clear();
	this->persistedTopmost.clear();
	QFile::remove(this->touchedFile);
	if (this->focusHook) UnhookWinEvent(this->focusHook);
	this->focusHook = nullptr;
	if (this->moveSizeHook) UnhookWinEvent(this->moveSizeHook);
	this->moveSizeHook = nullptr;
	if (this->msgWnd) DestroyWindow(this->msgWnd);
	this->msgWnd = nullptr;
	if (gManager == this) gManager = nullptr;
	qCInfo(logWm) << "tiling off: window borders restored";
}

// ---- keybinds -------------------------------------------------------------------------------
void Manager::bindKeys() {
	auto* hk = desktop::HotkeyManager::instance();
	if (!this->bindIds.isEmpty() || this->holdId) return;
	if (this->cfg.mouse) {
		QString err;
		this->holdId = hk->acquire("Win:hold", &err);
		if (!this->holdId) qCInfo(logWm).noquote() << "Win+drag unavailable:" << err;
	}
	if (this->cfg.keybinds) {
		// Chords the shell's GlobalShortcuts use stay the shell's.
		QSet<QString> taken;
		desktop::ShortcutMap defaults = desktop::effectiveShortcutDefaults(this->ctx.configDir, this->ctx.homeDir + "/.config/hypr");
		QSet<QString> disabled;
		auto user = desktop::parseShortcutMap(readJson(this->ctx.homeDir + "/.config/qmlhost/shortcuts.json"), &disabled);
		auto merged = desktop::mergeShortcutMaps(defaults, user, disabled);
		for (auto it = merged.begin(); it != merged.end(); ++it)
			for (const auto& c: it.value()) taken.insert(desktop::HotkeyManager::chordText(desktop::HotkeyManager::parseChord(c)));

		QList<QPair<QString, QStringList>> binds;
		QSet<QString> overridden;
		for (auto it = this->cfg.binds.begin(); it != this->cfg.binds.end(); ++it) {
			binds.append({it.key(), it.value()});
			overridden.insert(it.key());
		}
		for (const auto& [cmd, chords]: defaultBinds())
			if (!overridden.contains(cmd) && !this->cfg.disabledBinds.contains(cmd)) binds.append({cmd, chords});
		QStringList skipped;
		int bound = 0;
		QSet<QString> used;
		for (const auto& [cmd, chords]: binds) {
			for (const auto& chord: chords) {
				auto norm = desktop::HotkeyManager::chordText(desktop::HotkeyManager::parseChord(chord));
				if (norm.isEmpty() || used.contains(norm)) continue;
				if (taken.contains(norm) && !overridden.contains(cmd)) {
					skipped << chord + " (" + cmd + ": the shell's shortcut)";
					continue;
				}
				QString err;
				auto id = hk->acquire(chord, &err);
				if (!id) {
					skipped << chord + " (" + cmd + ": " + err + ")";
					continue;
				}
				used.insert(norm);
				this->bindIds.insert(id, cmd);
				bound++;
			}
		}
		qCInfo(logWm).noquote() << QString("tiling keybinds: %1 bound").arg(bound)
		                        << (skipped.isEmpty() ? QString() : "; left alone: " + skipped.join(", "));
	}
}

void Manager::unbindKeys() {
	auto* hk = desktop::HotkeyManager::instance();
	for (auto it = this->bindIds.begin(); it != this->bindIds.end(); ++it) hk->release(it.key());
	this->bindIds.clear();
	if (this->holdId) hk->release(this->holdId);
	this->holdId = 0;
}

// ---- windows ------------------------------------------------------------------------------
WindowTraits Manager::traitsOf(HWND h, const desktop::WindowInfo& info) const {
	WindowTraits t;
	t.style = static_cast<quint32>(GetWindowLongW(h, GWL_STYLE));
	t.exStyle = static_cast<quint32>(GetWindowLongW(h, GWL_EXSTYLE));
	t.winClass = info.winClass;
	t.appClass = info.appClass;
	t.exePath = info.exePath;
	t.title = info.title;
	// Owned by a visible window = a dialog / popup; a hidden owner (VCL, some frameworks' main
	// windows) does not make an app window a popup.
	HWND owner = GetWindow(h, GW_OWNER);
	t.owned = owner && IsWindowVisible(owner);
	DWORD cloaked = 0;
	DwmGetWindowAttribute(h, DWMWA_CLOAKED, &cloaked, sizeof(cloaked));
	t.cloakedByApp = (cloaked & DWM_CLOAKED_APP) != 0;
	t.minimized = IsIconic(h) != FALSE;
	t.maximized = IsZoomed(h) != FALSE;
	DWORD pid = 0;
	GetWindowThreadProcessId(h, &pid);
	t.ownProcess = pid == GetCurrentProcessId();
	t.desktopStudio = isDesktopStudioExe(info.exePath, QCoreApplication::applicationDirPath());
	// Elevated windows: through the helper when it is connected, else left alone (UIPI).
	bool elevated = !selfElevated() && processElevated(pid);
	t.elevated = elevated;
	t.elevatedInaccessible = elevated && !this->helper.connected();
	t.size = frameBounds(h).size();
	if (auto mon = MonitorFromWindow(h, MONITOR_DEFAULTTONEAREST)) {
		MONITORINFO mi {};
		mi.cbSize = sizeof(mi);
		RECT wr {};
		GetWindowRect(h, &wr);
		if (GetMonitorInfoW(mon, &mi)) {
			t.workArea = qrect(mi.rcWork).size();
			t.coversMonitor = wr.left <= mi.rcMonitor.left && wr.top <= mi.rcMonitor.top && wr.right >= mi.rcMonitor.right &&
			                  wr.bottom >= mi.rcMonitor.bottom;
		}
	}
	if (t.coversMonitor && h == GetForegroundWindow()) {
		QUERY_USER_NOTIFICATION_STATE st {};
		if (SUCCEEDED(SHQueryUserNotificationState(&st))) t.exclusiveFullscreen = st == QUNS_RUNNING_D3D_FULL_SCREEN;
	}
	return t;
}

WsKey Manager::keyOf(const desktop::WindowInfo& info) const {
	auto* model = DesktopModel::instance();
	int ws = info.workspace > 0 ? info.workspace : (info.workspace == 0 ? model->currentWorkspace() : -1);
	return WsKey {ws, info.monitor};
}

void Manager::treeLog(WinId w, const QString& what) const {
	const auto* info = DesktopModel::instance()->window(w);
	qCInfo(logWm).noquote() << QString("tiling tree: %1 (%2) %3").arg(info ? info->appClass : QString("?"), desktop::hwndAddress(w), what);
}

namespace {
QString keyText(const WsKey& k) { return QString("workspace %1 / %2").arg(k.workspace).arg(k.monitor); }
QString decisionText(TileDecision d) {
	return d == TileDecision::Float ? QString("float") : d == TileDecision::Tile ? QString("tile") : QString("ignore");
}
bool winKeyDown() { return (GetAsyncKeyState(VK_LWIN) & 0x8000) || (GetAsyncKeyState(VK_RWIN) & 0x8000); }
} // namespace

void Manager::consider(WinId w, bool fresh) {
	auto* model = DesktopModel::instance();
	const auto* info = model->window(w);
	auto h = toHwnd(w);
	if (!info) {
		this->forget(w, false, "left the window list");
		return;
	}
	auto traits = this->traitsOf(h, *info);
	auto cls = classifyWindow(traits, this->cfg.rules);
	if (this->helperRefused.contains(h)) cls = {TileDecision::Ignore, "the elevated helper cannot move it"};
	// Admin windows we would manage if we could move them: tiled around, counted for Studio, and
	// the helper is started when it is installed.
	if (traits.elevatedInaccessible) {
		auto t2 = traits;
		t2.elevatedInaccessible = false;
		bool would = !traits.minimized && classifyWindow(t2, this->cfg.rules).decision != TileDecision::Ignore;
		if (would && !this->elevatedSkipped.contains(h)) {
			this->elevatedSkipped.insert(h);
			desktop::logOnce("tiling-elevated:" + info->appClass,
			                 "tiling: " + info->appClass + " runs as administrator; " +
			                     (ElevatedHelper::installed() ? QString("asking the elevated helper to move it")
			                                                  : QString("not tiled (the elevated helper is not installed)")));
			this->helper.ensure();
			this->writeStatus();
		} else if (!would && this->elevatedSkipped.remove(h)) {
			this->writeStatus();
		}
	} else if (this->elevatedSkipped.remove(h)) {
		this->writeStatus();
	}
	auto it = this->wins.find(h);
	if (traits.minimized) {
		// Out of the layout while minimized (back in on restore).
		if (it != this->wins.end() && it->inEngine) {
			auto key = this->engine.window(w) ? this->engine.window(w)->key : WsKey {};
			this->engine.parkWindow(w); // restored into the same slot
			if (this->engine.isParked(w)) this->parkedAt.insert(h, this->clock.elapsed());
			it->inEngine = false;
			it->minimized = true;
			this->anims.remove(h);
			this->markDirty(key);
			this->treeLog(w, "minimized: parked (its slot is kept)");
		}
		return;
	}
	if (cls.decision == TileDecision::Ignore) {
		if (it != this->wins.end()) {
			// A tile that leaves the layout while still on screen would sit over its neighbours'
			// new tiles: say why, so the log explains any overlap.
			const auto* st0 = this->engine.window(w);
			if (st0 && !st0->floating && IsWindowVisible(h))
				desktop::logOnce("tiling-unmanage:" + info->appClass + ":" + cls.reason,
				                 QString("tiling: %1 (%2) left the layout while visible: %3").arg(info->appClass, desktop::hwndAddress(w), cls.reason));
			this->forget(w, true, cls.reason);
		}
		return;
	}
	auto key = this->keyOf(*info);
	const QString spawnMonitor = key.monitor;
	qint64 now = this->clock.elapsed();
	// Back from a desktop switch, the tray, a minimize or full screen: not a new window (no pop-in,
	// no move to the pointer's monitor); the engine puts it back into its old slot, with the
	// decision it had (a title it got meanwhile does not float it).
	bool returning = this->engine.isParked(w);
	if (returning) {
		fresh = false;
		this->parkedAt.remove(h);
		// Back into the slot on the monitor it left from (full screen on monitor 2 and back must not
		// land on the primary monitor because the app restored itself there for a moment).
		WsKey kept;
		if (this->engine.parkedKey(w, &kept)) {
			bool keptGone = true;
			for (const auto& g: this->monitorGeos()) keptGone = keptGone && g.name != kept.monitor;
			auto back = policy::returnKey(kept, key, winKeyDown() && !model->isSwitchRecent(400), keptGone);
			if (back != key) {
				this->treeLog(w, QString("came back on %1; returns to its kept slot on %2").arg(keyText(key), keyText(back)));
				key = back;
			}
		}
	}
	bool isNew = it == this->wins.end();
	if (isNew) {
		Managed m;
		m.h = h;
		m.decision = cls.decision;
		m.reason = cls.reason;
		m.restoreRect = info->rect;
		m.fresh = fresh;
		m.managedAt = now;
		m.origTopmost = (traits.exStyle & WS_EX_TOPMOST) != 0;
		if (auto kept = this->parkedDecision.find(h); kept != this->parkedDecision.end()) {
			if (returning && kept->decision != cls.decision) {
				m.decision = kept->decision;
				m.reason = "kept from before it left the layout";
			}
			m.managedAt = kept->managedAt;
			this->parkedDecision.erase(kept);
		}
		it = this->wins.insert(h, m);
		{
			std::lock_guard lock(gManagedMutex);
			gManagedSet.insert(h);
		}
		bool floats = it->decision == TileDecision::Float || key.workspace < 0;
		qCDebug(logWm).noquote() << "manage" << desktop::hwndAddress(w) << info->appClass << (floats ? "float:" : "tile:") << it->reason;
		// Once per app and decision at info level: the live log then says what happened to a window.
		desktop::logOnce(QString("tiling-manage:%1:%2").arg(info->appClass).arg(floats ? 1 : 0),
		                 QString("tiling: %1 (%2, %3) %4: %5%6")
		                     .arg(info->appClass, info->winClass, desktop::hwndAddress(w), floats ? QString("floats") : QString("tiles"), it->reason,
		                          key.workspace < 0 ? QString(" (on no workspace)") : QString()));
	}
	auto& m = it.value();
	m.viaHelper = traits.elevated;
	if (!isNew && m.decision != cls.decision && !m.forcedFloat) {
		if (policy::decisionMayChange(m.decision, cls.decision, now - m.managedAt)) {
			// Still settling (the app is mapping): the decision follows.
			m.decision = cls.decision;
			m.reason = cls.reason;
			if (m.inEngine && this->engine.setFloating(w, m.decision == TileDecision::Float || key.workspace < 0, info->rect, this->focused())) {
				this->treeLog(w, QString("%1 while opening: %2").arg(m.decision == TileDecision::Float ? "floats" : "tiles", cls.reason));
				this->notifyState(w);
			}
		} else if (!m.decisionNoted) {
			// Static after the window opened (Hyprland static rules): a title change never floats
			// or re-tiles it. Said once, so the log shows the rule that would have matched.
			m.decisionNoted = true;
			qCInfo(logWm).noquote() << QString("tiling: %1 (%2) now looks like %3 (%4, title \"%5\"); it keeps its %6 decision from when it opened")
			                               .arg(info->appClass, desktop::hwndAddress(w), decisionText(cls.decision), cls.reason, info->title.left(80),
			                                    decisionText(m.decision));
		}
	}
	bool wantFloat = m.decision == TileDecision::Float || key.workspace < 0 || m.forcedFloat;
	if (!m.inEngine && fresh && !wantFloat && key.workspace == model->currentWorkspace()) {
		// Hyprland opens new windows on the focused monitor (the one under the pointer).
		POINT cur {};
		if (GetCursorPos(&cur)) {
			auto mon = this->monitorAt(QPoint(cur.x, cur.y));
			if (!mon.isEmpty() && mon != key.monitor) key.monitor = mon;
		}
	}
	if (isNew && !wantFloat && !traits.elevated) {
		const auto spawnGeo = this->geoFor(spawnMonitor);
		const auto targetGeo = this->geoFor(key.monitor);
		if (key.monitor == spawnMonitor || std::abs(spawnGeo.scale - targetGeo.scale) < 1e-3) {
			m.minSize = askMinSize(h, targetGeo.work.size());
			m.minSizeMonitor = key.monitor;
			m.minSizeScale = targetGeo.scale;
		}
	}
	if (!m.inEngine) {
		this->engine.addWindow(w, key, wantFloat, info->rect, this->focused());
		if (m.minSize.isValid()) this->engine.setMinSize(w, m.minSize);
		else if (const auto* s0 = this->engine.window(w); s0 && s0->minSize.isValid()) {
			m.minSize = s0->minSize; // kept while parked
			if (m.minSizeMonitor.isEmpty()) {
				m.minSizeMonitor = key.monitor;
				m.minSizeScale = this->geoFor(key.monitor).scale;
			}
		}
		m.inEngine = true;
		m.minimized = false;
		m.hasTarget = false;
		m.probe = {};
		this->notifyState(w);
		QString how = wantFloat ? QString("added floating") : returning ? QString("back into its kept slot") : QString("added as a new tile");
		this->treeLog(w, QString("%1 on %2 (%3)").arg(how, keyText(key), returning ? QString("returned") : m.reason));
	}
	const auto* st = this->engine.window(w);
	bool busy = this->anims.contains(h) || this->drag.h == h || this->moveSizeWnd == h;
	bool grace = m.placedAt && now - m.placedAt < 500;
	if (st && st->key != key) {
		// Workspace (virtual desktop) moves and unplugged-monitor migrations always follow (even during
		// busy/grace); user moves (Win held) wait for animations/grace so self-moves are put back.
		bool wsChanged = st->key.workspace != key.workspace;
		bool monitorGone = true;
		for (const auto& g: this->monitorGeos()) monitorGone = monitorGone && g.name != st->key.monitor;
		bool user = winKeyDown() && !model->isSwitchRecent(400);
		if (policy::shouldFollowMonitorChange(wsChanged, monitorGone, busy, grace, user)) {
			auto old = st->key;
			bool monChanged = old.monitor != key.monitor;
			if (monitorGone) this->anims.remove(h);
			this->engine.moveWindow(w, key, 0);
			if (monChanged) this->refreshMinSizeFor(w, key.monitor, true);
			if (st->floating && monitorGone) {
				auto clamped = policy::clampFloatRect(st->floatRect, this->geoFor(key.monitor).work);
				this->engine.setFloatRect(w, clamped);
				this->applyFloat.insert(h);
			}
			m.hasTarget = false;
			if (monChanged) this->notifyState(w);
			this->markDirty(old);
			this->treeLog(w, QString("moved from %1 to %2 (%3)")
			                     .arg(keyText(old), keyText(key),
			                          wsChanged ? QString("moved to another desktop") : monitorGone ? QString("its monitor is gone") : QString("moved with Win held")));
		}
	}
	// User maximize on a tiled window = Hyprland fullscreen 1 (Windows draws it; we do not fight).
	st = this->engine.window(w);
	if (st && !st->floating && !m.viaHelper) {
		const auto targetGeo = this->geoFor(st->key.monitor);
		if (m.minSizeMonitor != st->key.monitor || std::abs(m.minSizeScale - targetGeo.scale) > 1e-3) {
			this->refreshMinSizeFor(w, st->key.monitor, true);
		}
	}
	if (st && !st->floating) {
		if (traits.maximized && st->fullscreen < 0) {
			this->engine.setFullscreen(w, 1);
			m.maximizedFs = true;
			m.hasTarget = false; // it is no longer at its tile
			this->notifyState(w);
		} else if (!traits.maximized && m.maximizedFs) {
			this->engine.setFullscreen(w, -1);
			m.maximizedFs = false;
			m.hasTarget = false;
			this->notifyState(w);
		}
	}
	if (st && st->floating && !busy && !this->applyFloat.contains(h)) this->engine.setFloatRect(w, info->rect);
	if (st && !st->floating && !busy && !grace && m.hasTarget && st->fullscreen < 0) {
		if (!closeTo(info->rect, m.target, 3)) QTimer::singleShot(120, this, [this, w] { this->verify(w); });
		else m.fitted = true;
	}
	this->applyBorder(m, isNew);
	if (st) this->markDirty(st->key);
}

void Manager::forget(WinId w, bool resetBorder, const QString& why) {
	auto h = toHwnd(w);
	auto it = this->wins.find(h);
	if (it == this->wins.end()) return;
	const auto* st = this->engine.window(w);
	if (st) this->markDirty(st->key);
	// Still a window (cloaked by a desktop switch, hidden to the tray, full screen, briefly
	// untrackable): keep its slot so it comes back where it was, in whatever order windows
	// reappear, with the same decision. Closed: gone.
	if (IsWindow(h) && ((st && !st->floating) || this->engine.isParked(w))) {
		if (st) this->engine.parkWindow(w);
		if (this->engine.isParked(w)) {
			this->parkedAt.insert(h, this->clock.elapsed());
			this->parkedDecision.insert(h, KeptDecision {it->decision, it->managedAt});
			if (st) this->treeLog(w, "parked, its slot is kept (" + why + ")");
		}
	} else {
		if (st && !st->floating) this->treeLog(w, "removed from the layout (" + why + ")");
		this->engine.removeWindow(w);
		this->parkedAt.remove(h);
		this->parkedDecision.remove(h);
	}
	if (it->promotedTopmost && !it->origTopmost && IsWindow(h)) resetTopmost(h);
	untouchTopmost(h);
	if (resetBorder && it->borderSet && IsWindow(h)) this->restoreBorder(h);
	untouch(h);
	this->anims.remove(h);
	this->wins.erase(it);
	{
		std::lock_guard lock(gManagedMutex);
		gManagedSet.erase(h);
	}
}

void Manager::verify(WinId w) {
	auto h = toHwnd(w);
	auto it = this->wins.find(h);
	if (it == this->wins.end() || !IsWindow(h)) return;
	auto& m = it.value();
	const auto* st = this->engine.window(w);
	if (!st || st->floating || st->fullscreen >= 0 || !m.hasTarget) return;
	if (this->anims.contains(h) || this->drag.h == h || this->moveSizeWnd == h || IsIconic(h) || IsZoomed(h)) return;
	auto actual = frameBounds(h);
	auto now = this->clock.elapsed();
	if (closeTo(actual, m.target, 3)) {
		m.fitted = true;
		m.probe = {};
		return;
	}
	auto* info = DesktopModel::instance()->window(w);
	auto g0 = this->geoFor(st->key.monitor);
	auto app = info ? info->appClass : QString();
	// Larger than its tile at the tile's origin: maybe its minimum size. Learned only when the app
	// refuses the same size twice, >= 300 ms apart (policy::observeRefusal); a transient size
	// (navigation, a resize still in flight) is just put back. Learning moves the split so it fits
	// next to its neighbours; a window that fitted its tile before never floats for it.
	bool tooBig = actual.width() > g0.work.width() + 8 || actual.height() > g0.work.height() + 8;
	auto refusal = policy::observeRefusal(m.probe, m.target, actual, now);
	if (refusal == policy::Refusal::Learn && !tooBig) {
		auto need = m.minSize.isValid() ? m.minSize : QSize(0, 0);
		bool wider = actual.width() > m.target.width() + 3, taller = actual.height() > m.target.height() + 3;
		need = need.expandedTo(QSize(wider ? actual.width() : 0, taller ? actual.height() : 0));
		m.fights.clear();
		if (need == m.minSize) return; // already known; the layout could not give more
		m.minSize = need;
		m.minSizeMonitor = st->key.monitor;
		m.minSizeScale = g0.scale;
		qCInfo(logWm).noquote() << QString("tiling %1 (%2): its minimum size (%3x%4) is larger than its tile (%5x%6) (refused twice); moving the split so it fits")
		                               .arg(app, desktop::hwndAddress(w))
		                               .arg(actual.width()).arg(actual.height()).arg(m.target.width()).arg(m.target.height());
		this->engine.setMinSize(w, need);
		m.hasTarget = false;
		this->markDirty(st->key);
		return;
	}
	if (refusal == policy::Refusal::Wait) {
		// Put it back and look again once the app had time to settle.
		m.hasTarget = false;
		this->markDirty(st->key);
		QTimer::singleShot(static_cast<int>(policy::kRefusalStableMs) + 250, this, [this, w] { this->verify(w); });
		return;
	}
	m.fights.append(now);
	while (!m.fights.isEmpty() && now - m.fights.first() > 4000) m.fights.removeFirst();
	bool minSize = tooBig && m.fights.size() >= 2;
	if (!m.fitted && (m.fights.size() >= 4 || minSize)) {
		auto why = minSize ? QString("its minimum size (%1x%2) does not fit the work area (%3x%4)")
		                         .arg(actual.width()).arg(actual.height()).arg(g0.work.width()).arg(g0.work.height())
		                   : QString("it keeps moving or resizing itself");
		this->forceFloat(m, st->key, actual.size(), why);
		return;
	}
	if (m.fitted && m.fights.size() >= 4) {
		desktop::logOnce("tiling-fights:" + desktop::hwndAddress(w),
		                 QString("tiling: %1 (%2) keeps moving or resizing itself; it stays tiled (it fitted its tile before) and is put back")
		                     .arg(app, desktop::hwndAddress(w)));
		m.fights.clear();
	}
	// Put it back: an app-initiated move or resize; the tree and the split ratios stay.
	m.hasTarget = false;
	this->markDirty(st->key);
}

// Out of the layout for good (until togglefloating): centred on its monitor's work area at
// `size` (bounded by the work area), on top of the tiles, like Hyprland's floating windows.
void Manager::forceFloat(Managed& m, WsKey key, const QSize& size, const QString& why) {
	auto w = toId(m.h);
	auto* info = DesktopModel::instance()->window(w);
	qCInfo(logWm).noquote() << QString("floating %1 (%2): %3").arg(info ? info->appClass : QString(), desktop::hwndAddress(w), why);
	m.forcedFloat = true;
	auto g = this->geoFor(key.monitor);
	QRect r(QPoint(0, 0), size.boundedTo(g.work.size()));
	r.moveCenter(g.work.center());
	this->engine.setFloating(w, true, r, 0);
	this->applyFloat.insert(m.h);
	this->notifyState(w);
	this->markDirty(key);
}

// ---- monitors ------------------------------------------------------------------------------
QList<Manager::MonitorGeo> Manager::monitorGeos() const {
	QList<MonitorGeo> out;
	struct Found {
		QString dev;
		HMONITOR h;
	};
	QList<Found> found;
	EnumDisplayMonitors(
	    nullptr, nullptr,
	    [](HMONITOR mon, HDC, LPRECT, LPARAM raw) -> BOOL {
		    MONITORINFOEXW mi {};
		    mi.cbSize = sizeof(mi);
		    if (GetMonitorInfoW(mon, &mi)) reinterpret_cast<QList<Found>*>(raw)->append({QString::fromWCharArray(mi.szDevice), mon});
		    return TRUE;
	    },
	    reinterpret_cast<LPARAM>(&found)
	);
	for (const auto& m: DesktopModel::instance()->monitors()) {
		MonitorGeo g;
		g.id = m.id;
		g.name = m.name;
		g.description = m.description;
		for (const auto& f: found)
			if (f.dev.compare(m.description, Qt::CaseInsensitive) == 0) g.hmon = f.h;
		if (!g.hmon) {
			POINT c {m.geometry.center().x(), m.geometry.center().y()};
			g.hmon = MonitorFromPoint(c, MONITOR_DEFAULTTONEAREST);
		}
		MONITORINFOEXW mi {};
		mi.cbSize = sizeof(mi);
		if (!GetMonitorInfoW(g.hmon, &mi)) continue;
		g.monitor = qrect(mi.rcMonitor);
		g.work = qrect(mi.rcWork);
		UINT dx = 96, dy = 96;
		if (SUCCEEDED(GetDpiForMonitor(g.hmon, MDT_EFFECTIVE_DPI, &dx, &dy))) g.scale = dx / 96.0;
		DEVMODEW dm {};
		dm.dmSize = sizeof(dm);
		if (EnumDisplaySettingsW(mi.szDevice, ENUM_CURRENT_SETTINGS, &dm) && dm.dmDisplayFrequency > 1)
			g.refresh = static_cast<int>(dm.dmDisplayFrequency);
		out.append(g);
	}
	return out;
}

QList<policy::MonitorArea> Manager::monitorAreas() const {
	QList<policy::MonitorArea> areas;
	for (const auto& g: this->monitorGeos()) {
		areas.append({g.id, g.name, g.description, g.monitor, g.work, g.scale});
	}
	return areas;
}

void Manager::resetMinSizeFor(WinId w) {
	this->engine.setMinSize(w, QSize());
	if (auto it = this->wins.find(toHwnd(w)); it != this->wins.end()) {
		it->minSize = QSize();
		it->minSizeMonitor.clear();
		it->minSizeScale = 0.0;
		it->probe = {};
		it->fights.clear();
		it->fitted = false;
	}
}

void Manager::refreshMinSizeFor(WinId w, const QString& targetMon, bool queryIfOnTarget) {
	this->resetMinSizeFor(w);
	if (!queryIfOnTarget) return;
	HWND h = toHwnd(w);
	auto it = this->wins.find(h);
	const auto* st = this->engine.window(w);
	if (it == this->wins.end() || !st || st->floating || it->viaHelper || !IsWindow(h)) return;
	const auto geo = this->geoFor(targetMon);
	if (!geo.hmon) return;
	HMONITOR actualMon = MonitorFromWindow(h, MONITOR_DEFAULTTONEAREST);
	double actualScale = geo.scale;
	if (actualMon) {
		UINT dx = 96, dy = 96;
		if (SUCCEEDED(GetDpiForMonitor(actualMon, MDT_EFFECTIVE_DPI, &dx, &dy)) && dx > 0) actualScale = dx / 96.0;
	}
	if (actualMon != geo.hmon && std::abs(actualScale - geo.scale) >= 1e-3) return;
	it->minSize = askMinSize(h, geo.work.size());
	it->minSizeMonitor = targetMon;
	it->minSizeScale = geo.scale;
	if (it->minSize.isValid()) this->engine.setMinSize(w, it->minSize);
}

void Manager::onMonitorsOrDpiChanged() {
	auto* m = DesktopModel::instance();
	auto geos = this->monitorGeos();
	QSet<QString> activeMonitors;
	QSet<QString> dpiChangedMonitors;
	QHash<QString, double> nextScales;
	for (const auto& g: geos) {
		activeMonitors.insert(g.name);
		nextScales.insert(g.name, g.scale);
		auto oldIt = this->monitorScales.constFind(g.name);
		if (oldIt != this->monitorScales.constEnd() && std::abs(*oldIt - g.scale) > 1e-3) {
			dpiChangedMonitors.insert(g.name);
		}
	}
	this->monitorScales = nextScales;

	for (auto it = this->wins.begin(); it != this->wins.end(); ++it) {
		WinId w = toId(it.key());
		const auto* st = this->engine.window(w);
		if (st && (dpiChangedMonitors.contains(st->key.monitor) || !activeMonitors.contains(st->key.monitor))) {
			this->resetMinSizeFor(w);
			it->hasTarget = false;
		}
	}
	for (auto h: m->windowOrder()) this->consider(h, false);
	this->engine.pruneMissingMonitors(activeMonitors);
	for (auto it = this->parkedAt.begin(); it != this->parkedAt.end();) {
		if (!this->engine.isParked(toId(it.key()))) {
			this->parkedDecision.remove(it.key());
			it = this->parkedAt.erase(it);
		} else {
			++it;
		}
	}
	this->markAllDirty();
}

Manager::MonitorGeo Manager::geoFor(const QString& name) const {
	auto all = this->monitorGeos();
	for (const auto& g: all)
		if (g.name == name) return g;
	return all.isEmpty() ? MonitorGeo {} : all.first();
}

QString Manager::monitorAt(const QPoint& p) const {
	for (const auto& g: this->monitorGeos())
		if (g.monitor.contains(p)) return g.name;
	return {};
}

// ---- layout -------------------------------------------------------------------------------
void Manager::performLayout() {
	auto* model = DesktopModel::instance();
	auto cur = model->currentWorkspace();
	auto geos = this->monitorGeos();
	this->refreshHz = 60;
	for (const auto& g: geos) this->refreshHz = std::max(this->refreshHz, g.refresh);
	// Parked slots of closed windows, or of windows hidden (tray) for over a minute, go. A window
	// still on screen but out of the layout (borderless full screen video) keeps its slot.
	for (auto it = this->parkedAt.begin(); it != this->parkedAt.end();) {
		bool exists = IsWindow(it.key()) != FALSE;
		if (policy::dropParkedSlot(exists, exists && IsWindowVisible(it.key()), this->clock.elapsed() - it.value())) {
			this->treeLog(toId(it.key()), exists ? QString("parked slot dropped (hidden for over a minute)") : QString("parked slot dropped (closed)"));
			this->engine.removeWindow(toId(it.key()));
			this->parkedDecision.remove(it.key());
			it = this->parkedAt.erase(it);
		} else {
			++it;
		}
	}
	bool all = this->dirtyAll;
	this->dirtyAll = false;
	auto dirtyKeys = std::exchange(this->dirty, {});
	for (const auto& g: geos) {
		WsKey key {cur, g.name};
		if (!all && !dirtyKeys.contains(key)) continue;
		auto placements = this->engine.arrange(key, g.work, g.monitor, g.scale);
		// Minimum sizes that no split position satisfies: float the newest such window (centred)
		// and lay out the rest again, until every tile fits. A window that already fitted its tile
		// is never floated for it (policy::pickUnfitToFloat): the newcomer floats instead.
		for (int pass = 0; pass < 16; pass++) {
			auto order = this->engine.windowsOn(key);
			QSet<WinId> fitted;
			for (auto it = this->wins.cbegin(); it != this->wins.cend(); ++it)
				if (it->fitted) fitted.insert(toId(it.key()));
			WinId unfit = policy::pickUnfitToFloat(placements, order, fitted);
			auto mi = unfit ? this->wins.find(toHwnd(unfit)) : this->wins.end();
			if (mi == this->wins.end()) break;
			const auto* st = this->engine.window(unfit);
			auto ms = st ? st->minSize : QSize();
			bool itself = false;
			for (const auto& p: placements) itself = itself || (p.id == unfit && p.unfit);
			this->forceFloat(*mi, key, ms.isValid() ? ms : windowRect(mi->h).size(),
			                 itself ? QString("its minimum size (%1x%2) does not fit next to the other tiles").arg(ms.width()).arg(ms.height())
			                        : QString("the tiles that were here first need its space (their minimum sizes)"));
			placements = this->engine.arrange(key, g.work, g.monitor, g.scale);
		}
		for (const auto& p: placements) {
			auto h = toHwnd(p.id);
			auto it = this->wins.find(h);
			if (it == this->wins.end() || !IsWindow(h) || IsIconic(h)) continue;
			if (this->drag.h == h || this->moveSizeWnd == h) continue;
			if (p.fullscreen == 1) continue; // maximized natively
			if (p.floating && p.fullscreen < 0) {
				if (!this->applyFloat.remove(h)) continue;
			}
			this->place(*it, p.rect, !desktop::DesktopSwitchAnimator::instance().isInFlight());
		}
	}
	// applyFloat entries of windows on other workspaces stay until they are visible.
	this->zOrderDirty = true;
	this->keepUntiledAboveTiles(false);
}

void Manager::place(Managed& m, const QRect& visible, bool animate) {
	auto h = m.h;
	if (IsZoomed(h)) this->sysShow(h, SW_RESTORE);
	bool same = m.hasTarget && m.target == visible;
	m.target = visible;
	m.hasTarget = true;
	m.placedAt = this->clock.elapsed();
	auto outer = outerFor(h, visible);
	auto from = windowRect(h);
	if (same && !this->anims.contains(h) && closeTo(frameBounds(h), visible, 1)) return;
	// Always animated (slow-to-resize windows too: tick() waits for them); only battery saver skips.
	bool anim = animate && this->cfg.animations && this->cfg.animationMs > 0 && !batterySaverOn();
	if (anim && closeTo(from, outer, 1)) anim = false;
	if (!anim) {
		this->anims.remove(h);
		this->setPos(m, outer);
		m.fresh = false;
		return;
	}
	Anim a;
	auto running = this->anims.find(h);
	a.from = running != this->anims.end() && running->lastSent.isValid() ? running->lastSent : from;
	if (m.fresh) {
		// Hyprland "popin": new windows grow into their tile from 85 %.
		QRect pop(QPoint(0, 0), outer.size() * 0.85);
		pop.moveCenter(outer.center());
		a.from = pop;
		m.fresh = false;
	}
	a.to = outer;
	a.start = this->clock.elapsed();
	a.duration = this->cfg.animationMs;
	this->anims.insert(h, a);
	if (!this->animTimer.isActive()) {
		this->animTimer.start(std::max(4, static_cast<int>(1000.0 / this->refreshHz)));
		this->tickCount = 0;
	}
	this->tick();
}

void Manager::setPos(Managed& m, const QRect& r) { this->sysPos(m.h, false, r, kSwpFlags); }

bool Manager::sysPos(HWND h, bool top, const QRect& r, UINT flags) {
	auto it = this->wins.find(h);
	auto w = toId(h);
	if (it != this->wins.end() && it->viaHelper) {
		if (this->helper.setPos(h, top, r, flags)) return true;
		if (this->helper.connected() && !this->helperRefused.contains(h)) {
			// The helper refuses it (not an elevated window it may touch, e.g. a protected process).
			this->helperRefused.insert(h);
			desktop::logOnce("tiling-refused:" + desktop::hwndAddress(w),
			                 "tiling: the elevated helper cannot move " + desktop::hwndAddress(w) + "; leaving it alone");
			QTimer::singleShot(0, this, [this, w] { this->forget(w, true, "the elevated helper cannot move it"); });
		}
		return false;
	}
	SetLastError(0);
	if (SetWindowPos(h, top ? HWND_TOP : nullptr, r.x(), r.y(), r.width(), r.height(), flags)) return true;
	if (GetLastError() != ERROR_ACCESS_DENIED || it == this->wins.end()) return false;
	if (this->helper.connected()) {
		it->viaHelper = true; // UIPI: elevated after all
		return this->helper.setPos(h, top, r, flags);
	}
	desktop::logOnce("tiling-denied:" + desktop::hwndAddress(w),
	                 "tiling: cannot move " + desktop::hwndAddress(w) + " (access denied: elevated window); tiling around it");
	this->elevatedSkipped.insert(h);
	this->helper.ensure();
	this->writeStatus();
	QTimer::singleShot(0, this, [this, w] { this->forget(w, true, "access denied (elevated window)"); });
	return false;
}

void Manager::sysShow(HWND h, int sw) {
	auto it = this->wins.constFind(h);
	if (it != this->wins.constEnd() && it->viaHelper) this->helper.show(h, sw);
	else ShowWindowAsync(h, sw);
}

void Manager::sysDwm(HWND h, DWORD attr, DWORD value) {
	auto it = this->wins.constFind(h);
	if (it != this->wins.constEnd() && it->viaHelper) this->helper.dwm(h, attr, value);
	else DwmSetWindowAttribute(h, attr, &value, sizeof(value));
}

void Manager::restoreBorder(HWND h) {
	auto it = this->wins.constFind(h);
	if (it != this->wins.constEnd() && it->viaHelper) {
		this->helper.dwm(h, kDwmBorderColor, kColorDefault);
		this->helper.dwm(h, kDwmCornerPreference, kCornerDefault);
	} else {
		resetDwm(h);
	}
}

bool Manager::focusWin(WinId w) {
	bool ok = DesktopModel::instance()->focusWindow(w);
	auto h = toHwnd(w);
	auto it = this->wins.constFind(h);
	if (it != this->wins.constEnd() && it->viaHelper && GetForegroundWindow() != h) ok = this->helper.focus(h) || ok;
	this->refreshBordersForFocus();
	return ok;
}

QString Manager::statusFile() const {
	if (!this->ctx.shellDir.isEmpty()) return this->ctx.shellDir + "/tiling-status.json";
	return this->ctx.homeDir.isEmpty() ? QString() : this->ctx.homeDir + "/.cache/qmlhost/tiling-status.json";
}

// tiling-status.json next to shell.json (Studio: "N admin windows can't be tiled").
void Manager::writeStatus() {
	for (auto it = this->elevatedSkipped.begin(); it != this->elevatedSkipped.end();) {
		if (!IsWindow(*it) || IsIconic(*it)) it = this->elevatedSkipped.erase(it);
		else ++it;
	}
	auto path = this->statusFile();
	if (path.isEmpty()) return;
	int n = static_cast<int>(this->elevatedSkipped.size());
	bool installed = ElevatedHelper::installed();
	auto state = this->helper.status();
	if (state == ElevatedHelper::State::Unknown && !installed) state = ElevatedHelper::State::NotInstalled;
	QJsonObject o {
	    {"comment", "Written by QmlHost while it tiles; Studio shows it on the QML shells page."},
	    {"elevatedUntiled", n},
	    {"helper", ElevatedHelper::stateName(state)},
	    {"helperInstalled", installed},
	};
	auto data = QJsonDocument(o).toJson(QJsonDocument::Indented);
	if (data == this->lastStatus) return;
	this->lastStatus = data;
	QDir().mkpath(QFileInfo(path).absolutePath());
	QSaveFile f(path);
	if (f.open(QFile::WriteOnly)) {
		f.write(data);
		f.commit();
	}
	if (n > 0 && state != ElevatedHelper::State::Connected && state != ElevatedHelper::State::Starting)
		desktop::logOnce("tiling-elevated-count",
		                 QString("tiling: %1 admin window(s) can't be tiled (elevated; Studio > QML shells > \"Tile admin windows too\" "
		                         "installs a helper); the layout tiles around them")
		                     .arg(n));
}

void Manager::helperConnected() {
	// Admin windows we skipped: manage them now.
	auto skipped = this->elevatedSkipped.values();
	this->elevatedSkipped.clear();
	for (auto h: skipped)
		if (IsWindow(h)) this->consider(toId(h), false);
	this->writeStatus();
	this->markAllDirty();
}

void Manager::helperLost() {
	QList<HWND> drop;
	for (auto it = this->wins.begin(); it != this->wins.end(); ++it)
		if (it->viaHelper) drop.append(it.key());
	for (auto h: drop) {
		this->forget(toId(h), false, "the elevated helper went away");
		if (IsWindow(h)) this->elevatedSkipped.insert(h);
	}
	this->writeStatus();
	this->markAllDirty();
}

void Manager::tick() {
	auto now = this->clock.elapsed();
	this->tickCount++;
	// Resize frames at most ~60 per second: every resize makes the app repaint.
	int resizeDivisor = std::max(1, static_cast<int>(std::lround(this->refreshHz / 60.0)));
	for (auto it = this->anims.begin(); it != this->anims.end();) {
		auto h = it.key();
		auto mi = this->wins.find(h);
		if (mi == this->wins.end() || !IsWindow(h)) {
			it = this->anims.erase(it);
			continue;
		}
		auto& a = it.value();
		double t = a.duration > 0 ? std::clamp(double(now - a.start) / a.duration, 0.0, 1.0) : 1.0;
		if (t >= 1.0) {
			this->setPos(*mi, a.to);
			mi->placedAt = now;
			it = this->anims.erase(it);
			continue;
		}
		double e = bezier(0.05, 0.9, 0.1, 1.0, t);
		auto lerp = [e](int x0, int x1) { return static_cast<int>(std::lround(x0 + (x1 - x0) * e)); };
		QRect r(QPoint(lerp(a.from.x(), a.to.x()), lerp(a.from.y(), a.to.y())),
		        QSize(lerp(a.from.width(), a.to.width()), lerp(a.from.height(), a.to.height())));
		bool resizing = !a.lastSent.isValid() || r.size() != a.lastSent.size();
		// Skip this frame while the app has not applied the previous one (async SetWindowPos).
		if (a.lastSent.isValid() && !closeTo(windowRect(h), a.lastSent, 1)) {
			a.skipped++;
			if (a.skipped > 4 && a.skipped > a.sent && !mi->heavy) {
				mi->heavy = true; // slow to resize: fewer frames, the animation still plays to the end
				qCDebug(logWm).noquote() << "slow window" << desktop::hwndAddress(toId(h)) << "- resize frames follow the app";
			}
			++it;
			continue;
		}
		if (resizing && this->tickCount % resizeDivisor != 0) {
			++it;
			continue;
		}
		this->setPos(*mi, r);
		a.lastSent = r;
		a.sent++;
		++it;
	}
	if (this->anims.isEmpty()) this->animTimer.stop();
}

// ---- borders & untiled Z-order ------------------------------------------------------------
HWND Manager::effectiveActiveHwnd() const {
	auto* model = DesktopModel::instance();
	HWND fg = GetForegroundWindow();
	HWND fgRoot = fg ? GetAncestor(fg, GA_ROOT) : nullptr;
	if (!fgRoot) return toHwnd(model->activeWindow());
	if (this->wins.contains(fgRoot)) return fgRoot;
	DWORD pid = 0;
	GetWindowThreadProcessId(fgRoot, &pid);
	if (pid == GetCurrentProcessId() && !(GetWindowLongW(fgRoot, GWL_STYLE) & WS_CAPTION)) {
		return toHwnd(model->activeWindow());
	}
	wchar_t clsBuf[64] {};
	GetClassNameW(fgRoot, clsBuf, 64);
	auto cls = QString::fromWCharArray(clsBuf);
	static const QStringList passiveShell {"Shell_TrayWnd", "Shell_SecondaryTrayWnd", "NotifyIconOverflowWindow",
	                                       "TopLevelWindowForOverflowXamlIsland", "XamlExplorerHostIslandWindow", "ForegroundStaging"};
	if (passiveShell.contains(cls)) return toHwnd(model->activeWindow());
	return fgRoot;
}

void Manager::applyBorder(Managed& m, bool force) {
	auto w = toId(m.h);
	const auto* st = this->engine.window(w);
	bool active = this->effectiveActiveHwnd() == m.h;
	bool fullscreen0 = st && st->fullscreen == 0;
	COLORREF c = kColorNone;
	if (this->cfg.borderSize > 0 && !fullscreen0) {
		auto q = resolveColour(active ? this->cfg.activeBorder : this->cfg.inactiveBorder, this->scheme, this->schemeSurface);
		if (q.isValid()) c = RGB(q.red(), q.green(), q.blue());
	}
	int corner = kCornerRound;
	if (this->cfg.corners == "none" || this->cfg.rounding <= 0) corner = kCornerNone;
	else if (this->cfg.corners == "small" || (this->cfg.corners.isEmpty() && this->cfg.rounding <= 6)) corner = kCornerSmall;
	else if (this->cfg.corners == "default") corner = kCornerDefault;
	if (fullscreen0) corner = kCornerNone;
	if (force || c != m.border || !m.borderSet) {
		this->sysDwm(m.h, kDwmBorderColor, c);
		m.border = c;
	}
	if (force || corner != m.corner) {
		this->sysDwm(m.h, kDwmCornerPreference, static_cast<DWORD>(corner));
		m.corner = corner;
	}
	if (!m.borderSet) {
		m.borderSet = true;
		touch(m.h);
		// Persist for a hard kill (Task Manager): the next start resets these.
		if (!this->persistedTouched.contains(w)) {
			this->persistedTouched.insert(w);
			QDir().mkpath(QFileInfo(this->touchedFile).absolutePath());
			QFile f(this->touchedFile);
			if (f.open(QFile::Append)) f.write((desktop::hwndAddress(w) + "\n").toUtf8());
		}
	}
}

void Manager::applyAllBorders(bool force) {
	for (auto it = this->wins.begin(); it != this->wins.end(); ++it) this->applyBorder(it.value(), force);
}

void Manager::refreshBordersForFocus() {
	if (!this->started) return;
	this->zOrderDirty = true;
	this->applyAllBorders(true);
	this->keepUntiledAboveTiles(false);
	this->borderSettlePass = 0;
	this->borderSettleTimer.start(35);
}

void Manager::onForegroundEvent(HWND /*h*/) {
	if (!this->started) return;
	this->zOrderDirty = true;
	this->refreshBordersForFocus();
}

void Manager::keepUntiledAboveTiles(bool fromPoll) {
	if (!this->started || desktop::renderMode()) return;
	auto* model = DesktopModel::instance();
	int cur = model->currentWorkspace();
	const auto geos = this->monitorGeos();

	QSet<HMONITOR> fsHmons;
	QSet<QString> fsMonitors;
	auto markFsMonitor = [&](HMONITOR hmon, const QString& name) {
		if (hmon) fsHmons.insert(hmon);
		if (!name.isEmpty()) fsMonitors.insert(name);
		for (const auto& g: geos) {
			if ((hmon && g.hmon == hmon) || (!name.isEmpty() && g.name == name)) {
				if (g.hmon) fsHmons.insert(g.hmon);
				fsMonitors.insert(g.name);
			}
		}
	};
	for (const auto& g: geos) {
		if (g.hmon && gamemode::isMonitorFullscreen(g.hmon)) markFsMonitor(g.hmon, g.name);
	}
	for (auto it = this->wins.cbegin(); it != this->wins.cend(); ++it) {
		const auto* st = it->inEngine ? this->engine.window(toId(it.key())) : nullptr;
		if (st && st->key.workspace == cur && st->fullscreen == 0 && IsWindowVisible(it.key()) && !IsIconic(it.key())) {
			markFsMonitor(MonitorFromWindow(it.key(), MONITOR_DEFAULTTONULL), st->key.monitor);
		}
	}
	if (HWND fg = GetForegroundWindow()) {
		HWND fgRoot = GetAncestor(fg, GA_ROOT);
		if (fgRoot && !this->wins.contains(fgRoot) && IsWindowVisible(fgRoot) && !IsIconic(fgRoot)) {
			auto style = static_cast<quint32>(GetWindowLongW(fgRoot, GWL_STYLE));
			if (!(style & WS_CAPTION) && !IsZoomed(fgRoot)) {
				if (auto mon = MonitorFromWindow(fgRoot, MONITOR_DEFAULTTONULL)) {
					MONITORINFO mi {};
					mi.cbSize = sizeof(mi);
					RECT wr {};
					GetWindowRect(fgRoot, &wr);
					if (GetMonitorInfoW(mon, &mi) && wr.left <= mi.rcMonitor.left && wr.top <= mi.rcMonitor.top &&
					    wr.right >= mi.rcMonitor.right && wr.bottom >= mi.rcMonitor.bottom)
						markFsMonitor(mon, {});
				}
			}
		}
	}

	bool promotedAny = false;
	for (auto it = this->wins.begin(); it != this->wins.end(); ++it) {
		HWND h = it.key();
		auto& m = it.value();
		if (!IsWindow(h)) continue;
		const auto* st = m.inEngine ? this->engine.window(toId(h)) : nullptr;
		const bool monFs = st && (fsMonitors.contains(st->key.monitor) || fsHmons.contains(MonitorFromWindow(h, MONITOR_DEFAULTTONULL)));
		bool wantTopmost = st && st->floating && st->fullscreen < 0 && st->key.workspace == cur && !m.minimized && !IsIconic(h) &&
		                   IsWindowVisible(h) && !monFs;
		if (wantTopmost) {
			if (!m.origTopmost && !m.viaHelper && !(GetWindowLongPtrW(h, GWL_EXSTYLE) & WS_EX_TOPMOST)) {
				if (SetWindowPos(h, HWND_TOPMOST, 0, 0, 0, 0,
				                 SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_NOOWNERZORDER | SWP_ASYNCWINDOWPOS)) {
					m.promotedTopmost = true;
					promotedAny = true;
					touchTopmost(h);
					auto w = toId(h);
					if (!this->persistedTopmost.contains(w)) {
						this->persistedTopmost.insert(w);
						QDir().mkpath(QFileInfo(this->touchedFile).absolutePath());
						QFile f(this->touchedFile);
						if (f.open(QFile::Append)) f.write(("topmost:" + desktop::hwndAddress(w) + "\n").toUtf8());
					}
				}
			}
		} else if (m.promotedTopmost && !m.origTopmost) {
			resetTopmost(h);
			m.promotedTopmost = false;
			untouchTopmost(h);
		}
	}

	if (promotedAny) this->zOrderDirty = true;

	const qint64 now = this->clock.elapsed();
	if (fromPoll && !this->zOrderDirty && (now - this->lastZOrderScanAt) < 4500) return;
	this->zOrderDirty = false;
	this->lastZOrderScanAt = now;

	QHash<HMONITOR, QSet<WinId>> tiledByMon;
	for (auto it = this->wins.cbegin(); it != this->wins.cend(); ++it) {
		const auto* st = it->inEngine ? this->engine.window(toId(it.key())) : nullptr;
		if (!st || st->floating || st->fullscreen >= 0 || st->key.workspace != cur || IsIconic(it.key()) || !IsWindowVisible(it.key()))
			continue;
		if (fsMonitors.contains(st->key.monitor)) continue;
		HMONITOR mon = this->geoFor(st->key.monitor).hmon;
		if (!mon) mon = MonitorFromWindow(it.key(), MONITOR_DEFAULTTONEAREST);
		if (mon && !fsHmons.contains(mon)) tiledByMon[mon].insert(toId(it.key()));
	}

	QHash<HMONITOR, QSet<WinId>> untiledByMon;
	for (HWND eh: this->elevatedSkipped) {
		const auto* info = model->window(toId(eh));
		if (IsWindow(eh) && IsWindowVisible(eh) && !IsIconic(eh) && (!info || info->workspace == cur)) {
			if (HMONITOR mon = MonitorFromWindow(eh, MONITOR_DEFAULTTONEAREST); mon && !fsHmons.contains(mon))
				untiledByMon[mon].insert(toId(eh));
		}
	}
	for (auto it = this->wins.cbegin(); it != this->wins.cend(); ++it) {
		const auto* st = it->inEngine ? this->engine.window(toId(it.key())) : nullptr;
		if (st && st->floating && st->fullscreen < 0 && st->key.workspace == cur && !IsIconic(it.key()) && IsWindowVisible(it.key()) &&
		    !(GetWindowLongPtrW(it.key(), GWL_EXSTYLE) & WS_EX_TOPMOST) && !fsMonitors.contains(st->key.monitor)) {
			HMONITOR mon = this->geoFor(st->key.monitor).hmon;
			if (!mon) mon = MonitorFromWindow(it.key(), MONITOR_DEFAULTTONEAREST);
			if (mon && !fsHmons.contains(mon)) untiledByMon[mon].insert(toId(it.key()));
		}
	}

	QSet<HWND> panelHwnds;
	if (auto* gui = qobject_cast<QGuiApplication*>(QCoreApplication::instance())) {
		for (QWindow* qw: gui->topLevelWindows()) {
			if (!qw || !qw->isVisible()) continue;
			HWND ph = reinterpret_cast<HWND>(qw->winId());
			if (!ph || !IsWindow(ph)) continue;
			const bool isPanel = (GetWindowLongPtrW(ph, GWL_EXSTYLE) & WS_EX_TOOLWINDOW) != 0 || qw->property("_dsRenderLayer").isValid();
			if (isPanel) panelHwnds.insert(ph);
		}
	}

	HWND fgNow = GetForegroundWindow();
	HWND fgRootNow = fgNow ? GetAncestor(fgNow, GA_ROOT) : nullptr;
	DWORD fgPidNow = 0;
	if (fgRootNow) GetWindowThreadProcessId(fgRootNow, &fgPidNow);

	struct ScanCtx {
		const QHash<HWND, Managed>* wins;
		const QSet<HWND>* panelHwnds;
		const QSet<HMONITOR>* fsHmons;
		DWORD selfPid;
		QString appDir;
		HWND fgRoot;
		DWORD fgPid;
		int curWs;
		QHash<HMONITOR, QSet<WinId>>* untiledByMon;
		QHash<DWORD, bool> studioPids;
		QList<WinId> zOrder;
		QList<WinId> topmostZOrder;
		QSet<WinId> panelTopmostSet;
		QList<HWND> panelTopmostList;
		QSet<WinId> protectedTopSet;
		QSet<WinId> managedTopmostSet;
		QList<HWND> protectedNonTopmost;

		bool isStudioPid(DWORD pid) {
			if (!pid) return false;
			if (auto it = this->studioPids.constFind(pid); it != this->studioPids.constEnd()) return *it;
			bool match = false;
			if (HANDLE p = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid)) {
				wchar_t path[MAX_PATH] {};
				DWORD sz = MAX_PATH;
				if (QueryFullProcessImageNameW(p, 0, path, &sz)) {
					auto exe = QString::fromWCharArray(path, sz);
					match = QFileInfo(exe).completeBaseName().compare(QStringLiteral("studio"), Qt::CaseInsensitive) == 0 &&
					        isDesktopStudioExe(exe, this->appDir);
				}
				CloseHandle(p);
			}
			this->studioPids.insert(pid, match);
			return match;
		}
	} sctx {&this->wins, &panelHwnds, &fsHmons, GetCurrentProcessId(), QCoreApplication::applicationDirPath(), fgRootNow, fgPidNow, cur, &untiledByMon};

	EnumWindows(
	    [](HWND h, LPARAM raw) -> BOOL {
		    auto* s = reinterpret_cast<ScanCtx*>(raw);
		    if (!IsWindowVisible(h) || IsIconic(h)) return TRUE;
		    auto ex = GetWindowLongPtrW(h, GWL_EXSTYLE);
		    DWORD pid = 0;
		    GetWindowThreadProcessId(h, &pid);
		    const WinId wid = reinterpret_cast<WinId>(h);
		    HMONITOR hmon = MonitorFromWindow(h, MONITOR_DEFAULTTONEAREST);
		    const bool monFs = hmon && s->fsHmons->contains(hmon);
		    if (ex & WS_EX_TOPMOST) {
			    if (pid == s->selfPid) {
				    if (s->panelHwnds->contains(h)) {
					    if (!monFs) {
						    s->panelTopmostSet.insert(wid);
						    s->panelTopmostList.append(h);
						    s->topmostZOrder.append(wid);
					    }
				    } else if (!(ex & WS_EX_TOOLWINDOW) && !(ex & WS_EX_NOACTIVATE)) {
					    DWORD cloaked = 0;
					    if (FAILED(DwmGetWindowAttribute(h, DWMWA_CLOAKED, &cloaked, sizeof(cloaked))) || cloaked == 0) {
						    if (!monFs) {
							    s->protectedTopSet.insert(wid);
							    s->topmostZOrder.append(wid);
						    }
					    }
				    }
			    } else if (s->wins->contains(h)) {
				    if (!monFs) {
					    s->managedTopmostSet.insert(wid);
					    s->topmostZOrder.append(wid);
				    }
			    } else if (!(ex & WS_EX_TOOLWINDOW) && !(ex & WS_EX_NOACTIVATE) && s->isStudioPid(pid)) {
				    DWORD cloaked = 0;
				    if (FAILED(DwmGetWindowAttribute(h, DWMWA_CLOAKED, &cloaked, sizeof(cloaked))) || cloaked == 0) {
					    if (!monFs) {
						    s->protectedTopSet.insert(wid);
						    s->topmostZOrder.append(wid);
					    }
				    }
			    }
			    return TRUE;
		    }
		    s->zOrder.append(wid);
		    if (s->wins->contains(h) || (ex & WS_EX_TOOLWINDOW) || (ex & WS_EX_NOACTIVATE)) return TRUE;
		    DWORD cloaked = 0;
		    if (SUCCEEDED(DwmGetWindowAttribute(h, DWMWA_CLOAKED, &cloaked, sizeof(cloaked))) && cloaked != 0) return TRUE;
		    if (monFs || !hmon) return TRUE;
		    if (pid == s->selfPid) {
			    if (!s->panelHwnds->contains(h)) {
				    s->protectedNonTopmost.append(h);
				    (*s->untiledByMon)[hmon].insert(wid);
			    }
			    return TRUE;
		    }
		    if (s->isStudioPid(pid)) {
			    (*s->untiledByMon)[hmon].insert(wid);
			    const bool studioDialogActive = s->fgRoot && (GetWindow(s->fgRoot, GW_OWNER) == h || s->fgPid == pid);
			    if (!studioDialogActive) s->protectedNonTopmost.append(h);
			    return TRUE;
		    }
		    HWND owner = GetWindow(h, GW_OWNER);
		    if (owner && s->wins->contains(owner)) {
			    (*s->untiledByMon)[hmon].insert(wid);
			    return TRUE;
		    }
		    wchar_t cls[64] {};
		    GetClassNameW(h, cls, 64);
		    auto c = QString::fromWCharArray(cls);
		    if (c == "#32770" || c == "OperationStatusWindow") {
			    int ws = DesktopModel::instance()->workspaceOf(reinterpret_cast<quintptr>(h));
			    if (ws <= 0 || ws == s->curWs) (*s->untiledByMon)[hmon].insert(wid);
		    }
		    return TRUE;
	    },
	    reinterpret_cast<LPARAM>(&sctx)
	);

	// Keep Nexus (ownProcess FloatingWindow) and Studio.exe promoted above managed windows,
	// while keeping topmost PanelWindows above both (scoped off fullscreen monitors).
	for (auto it = sctx.protectedNonTopmost.crbegin(); it != sctx.protectedNonTopmost.crend(); ++it) {
		HWND ph = *it;
		if (SetWindowPos(ph, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_NOOWNERZORDER)) {
			const WinId pwid = toId(ph);
			sctx.protectedTopSet.insert(pwid);
			sctx.topmostZOrder.prepend(pwid);
		}
	}

	WinId lowestProtected = 0;
	auto managedAboveProtected = policy::tilesAboveLowestUntiled(sctx.topmostZOrder, sctx.managedTopmostSet, sctx.protectedTopSet, &lowestProtected);
	if (lowestProtected && !managedAboveProtected.isEmpty()) {
		HWND anchor = toHwnd(lowestProtected);
		for (WinId mw: managedAboveProtected) {
			HWND mh = toHwnd(mw);
			auto mit = this->wins.find(mh);
			if (mit != this->wins.end() && mit->viaHelper) continue;
			if (SetWindowPos(mh, anchor, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_NOOWNERZORDER | SWP_ASYNCWINDOWPOS))
				anchor = mh;
		}
	}

	QSet<WinId> belowPanels = sctx.protectedTopSet;
	belowPanels.unite(sctx.managedTopmostSet);
	WinId lowestPanel = 0;
	auto abovePanels = policy::tilesAboveLowestUntiled(sctx.topmostZOrder, belowPanels, sctx.panelTopmostSet, &lowestPanel);
	if (promotedAny || !sctx.protectedNonTopmost.isEmpty() || !abovePanels.isEmpty()) {
		for (auto it = sctx.panelTopmostList.crbegin(); it != sctx.panelTopmostList.crend(); ++it) {
			SetWindowPos(*it, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_NOOWNERZORDER);
		}
	}

	for (auto monIt = tiledByMon.cbegin(); monIt != tiledByMon.cend(); ++monIt) {
		const HMONITOR mon = monIt.key();
		if (fsHmons.contains(mon)) continue;
		const auto& tSet = monIt.value();
		const auto uSet = untiledByMon.value(mon);
		if (tSet.isEmpty() || uSet.isEmpty()) continue;
		WinId lowestUntiled = 0;
		auto tilesAbove = policy::tilesAboveLowestUntiled(sctx.zOrder, tSet, uSet, &lowestUntiled);
		if (!lowestUntiled || tilesAbove.isEmpty()) continue;
		HWND anchor = toHwnd(lowestUntiled);
		for (WinId tw: tilesAbove) {
			HWND th = toHwnd(tw);
			auto mit = this->wins.find(th);
			if (mit != this->wins.end() && mit->viaHelper) continue;
			if (SetWindowPos(th, anchor, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_NOOWNERZORDER | SWP_ASYNCWINDOWPOS))
				anchor = th;
		}
	}
}

void Manager::notifyState(WinId w) {
	// Hyprland module: refresh lastIpcObject (floating / fullscreen) without re-entering consider().
	QTimer::singleShot(0, this, [this, w] {
		auto* model = DesktopModel::instance();
		if (!model->window(w)) return;
		this->selfNotify.insert(w);
		emit model->windowChanged(w);
		this->selfNotify.remove(w);
		const auto* st = this->engine.window(w);
		if (st) emit model->rawEvent("changefloatingmode", desktop::hwndAddress(w) + (st->floating ? ",1" : ",0"));
	});
}

bool Manager::stateOf(WinId w, desktop::TilingWindowState& out) const {
	auto it = this->wins.constFind(toHwnd(w));
	if (it == this->wins.constEnd()) return false;
	const auto* st = this->engine.window(w);
	if (!st) return false;
	out.floating = st->floating;
	out.pseudo = st->pseudo;
	out.fullscreen = st->fullscreen == 0 ? 2 : st->fullscreen == 1 ? 1 : 0;
	return true;
}

// ---- dispatchers --------------------------------------------------------------------------
WinId Manager::focused() const { return DesktopModel::instance()->activeWindow(); }

WinId Manager::resolveWindow(const QString& argIn) const {
	auto arg = argIn.trimmed();
	if (arg.contains("address:")) return desktop::parseAddress(arg.mid(arg.indexOf("address:")));
	return this->focused();
}

int Manager::dispatch(const QString& nameIn, const QString& arg) {
	auto name = nameIn.toLower();
	static const QSet<QString> handled {"movefocus", "movewindow", "swapwindow", "focusmonitor", "movecurrentworkspacetomonitor",
	                                    "swapactiveworkspaces", "togglefloating", "setfloating", "settiled", "fullscreen",
	                                    "fullscreenstate", "pseudo", "togglesplit", "swapsplit", "splitratio", "layoutmsg",
	                                    "resizeactive", "moveactive", "centerwindow", "resizewindowpixel", "movewindowpixel"};
	if (!handled.contains(name)) return -1;
	if (desktop::renderMode()) return 0;
	auto w = this->resolveWindow(arg);
	auto h = toHwnd(w);
	const auto* st = this->engine.window(w);
	auto dirOf = [&](Dir* d) { return parseDir(arg.section(',', 0, 0), d); };
	Dir d {};
	if (name == "movefocus") return dirOf(&d) && this->focusDir(w, d) ? 1 : 0;
	if (name == "focusmonitor") return this->focusMonitor(arg) ? 1 : 0;
	if (name == "movecurrentworkspacetomonitor") return this->moveCurrentWorkspaceToMonitor(arg) ? 1 : 0;
	if (name == "swapactiveworkspaces") return this->swapActiveWorkspaces(arg) ? 1 : 0;
	if (!st || !this->wins.contains(h)) {
		desktop::logOnce("tiling-unmanaged:" + name, "tiling: " + name + " ignored (the active window is not managed)");
		return 0;
	}
	// Tree changes by keybinds / IPC are logged with the dispatcher.
	auto logged = [&](bool ok) {
		if (ok) this->treeLog(w, QString("dispatcher %1 %2").arg(name, arg.trimmed()));
		return ok ? 1 : 0;
	};
	if (name == "movewindow") {
		auto first = arg.section(',', 0, 0).trimmed();
		if (first.startsWith("mon:", Qt::CaseInsensitive)) return logged(this->moveWindowToMonitor(w, first.mid(4).trimmed()));
		return logged(dirOf(&d) && this->moveDir(w, d, false));
	}
	if (name == "swapwindow") return logged(dirOf(&d) && this->moveDir(w, d, true));
	if (name == "togglefloating") return logged(this->floatToggle(w, -1));
	if (name == "setfloating") return logged(this->floatToggle(w, 1));
	if (name == "settiled") return logged(this->floatToggle(w, 0));
	if (name == "fullscreen" || name == "fullscreenstate") {
		auto mode = arg.trimmed().section(' ', 0, 0).toInt();
		return this->fullscreen(w, mode == 1 ? 1 : 0) ? 1 : 0;
	}
	if (name == "pseudo") {
		auto size = this->wins.value(h).restoreRect.size();
		this->engine.setPseudo(w, !st->pseudo, size);
		this->notifyState(w);
		this->markDirty(st->key);
		return 1;
	}
	if (name == "resizeactive" || name == "resizewindowpixel") return logged(this->resizeActive(w, arg.section(',', 0, 0)));
	if (name == "moveactive" || name == "movewindowpixel") return this->moveActive(w, arg.section(',', 0, 0)) ? 1 : 0;
	if (name == "centerwindow") return this->center(w) ? 1 : 0;
	LayoutResult r;
	if (name == "layoutmsg") r = this->engine.message(w, arg.section(' ', 0, 0), arg.section(' ', 1));
	else r = this->engine.message(w, name, arg); // togglesplit, swapsplit, splitratio
	if (!r.handled) {
		desktop::logOnce("tiling-layoutmsg:" + arg, "tiling: layoutmsg '" + arg + "' is not supported by the " + this->engine.layoutName(st->key) + " layout");
		return 0;
	}
	if (r.changed) {
		logged(true);
		this->markDirty(st->key);
	}
	if (r.focus) this->focusWin(r.focus);
	return 1;
}

bool Manager::floatToggle(WinId w, int mode) {
	auto h = toHwnd(w);
	auto& m = this->wins[h];
	const auto* st = this->engine.window(w);
	bool want = mode < 0 ? !st->floating : mode == 1;
	if (want == st->floating) return true;
	auto key = st->key;
	if (want) {
		// Like Hyprland: the window floats at its own size, centred on its monitor.
		auto g = this->geoFor(key.monitor);
		auto size = m.restoreRect.isValid() ? m.restoreRect.size() : m.target.size() * 0.8;
		size = size.boundedTo(g.work.size() * 0.9);
		QRect r(QPoint(0, 0), size);
		r.moveCenter(g.work.center());
		this->engine.setFloating(w, true, r, 0);
		this->applyFloat.insert(h);
	} else {
		m.forcedFloat = false;
		this->engine.setFloating(w, false, {}, 0);
	}
	this->notifyState(w);
	this->markDirty(key);
	return true;
}

bool Manager::fullscreen(WinId w, int mode) {
	auto h = toHwnd(w);
	auto& m = this->wins[h];
	const auto* st = this->engine.window(w);
	auto key = st->key;
	if (mode == 1) {
		// Hyprland fullscreen 1 = maximize (native, respects the bars).
		bool on = !IsZoomed(h);
		this->sysShow(h, on ? SW_MAXIMIZE : SW_RESTORE);
		this->engine.setFullscreen(w, on ? 1 : -1);
		m.maximizedFs = on;
		if (!on) m.hasTarget = false;
	} else {
		bool on = st->fullscreen != 0;
		if (IsZoomed(h)) this->sysShow(h, SW_RESTORE);
		this->engine.setFullscreen(w, on ? 0 : -1);
		m.maximizedFs = false;
		m.hasTarget = false;
		if (on) this->sysPos(h, true, QRect(), SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_ASYNCWINDOWPOS);
		if (st->floating) this->applyFloat.insert(h);
	}
	this->applyBorder(m);
	this->notifyState(w);
	emit DesktopModel::instance()->rawEvent("fullscreen", this->engine.window(w)->fullscreen >= 0 ? "1" : "0");
	this->markDirty(key);
	return true;
}

bool Manager::moveWindowToMonitor(WinId w, const QString& targetMon) {
	const auto* st = this->engine.window(w);
	auto h = toHwnd(w);
	if (!st || !this->wins.contains(h)) return false;
	const auto areas = this->monitorAreas();
	auto resolved = policy::resolveMonitorTarget(targetMon, st->key.monitor, areas);
	if (resolved.isEmpty() || resolved == st->key.monitor) return false;
	auto oldKey = st->key;
	WsKey newKey {oldKey.workspace, resolved};
	if (st->floating) {
		auto clamped = policy::clampFloatRect(st->floatRect, this->geoFor(resolved).work);
		this->engine.setFloatRect(w, clamped);
		this->applyFloat.insert(h);
	} else if (IsZoomed(h)) {
		this->sysShow(h, SW_RESTORE);
		this->wins[h].maximizedFs = false;
	}
	this->engine.moveWindow(w, newKey, 0);
	this->refreshMinSizeFor(w, resolved, true);
	this->wins[h].hasTarget = false;
	this->notifyState(w);
	this->markDirty(oldKey);
	this->markDirty(newKey);
	return true;
}

bool Manager::focusMonitor(const QString& target) {
	auto* model = DesktopModel::instance();
	const auto areas = this->monitorAreas();
	if (areas.isEmpty()) return false;
	QString curName;
	for (const auto& a: areas) {
		if (a.id == model->focusedMonitor()) {
			curName = a.name;
			break;
		}
	}
	if (curName.isEmpty()) {
		if (const auto* st = this->engine.window(this->focused())) curName = st->key.monitor;
		else curName = areas.first().name;
	}
	int targetId = 0;
	auto targetName = policy::resolveMonitorTarget(target, curName, areas, &targetId);
	if (targetName.isEmpty()) return false;
	model->setFocusedMonitor(targetId);

	int curWs = model->currentWorkspace();
	struct FindTop {
		const Manager* mgr;
		int curWs;
		QString targetName;
		WinId top = 0;
		WinId topFs = 0;
	} ctx {this, curWs, targetName};
	EnumWindows(
	    [](HWND h, LPARAM raw) -> BOOL {
		    auto* c = reinterpret_cast<FindTop*>(raw);
		    if (!IsWindowVisible(h) || IsIconic(h)) return TRUE;
		    WinId id = toId(h);
		    const auto* st = c->mgr->engine.window(id);
		    if (!st || st->key.workspace != c->curWs || st->key.monitor != c->targetName) return TRUE;
		    if (st->fullscreen >= 0 && !c->topFs) c->topFs = id;
		    if (!c->top) c->top = id;
		    return TRUE;
	    },
	    reinterpret_cast<LPARAM>(&ctx)
	);
	WinId pick = ctx.topFs ? ctx.topFs : ctx.top;
	if (!pick) {
		auto onMon = this->engine.windowsOn(WsKey {curWs, targetName});
		for (WinId id: onMon) {
			HWND wh = toHwnd(id);
			if (IsWindow(wh) && IsWindowVisible(wh) && !IsIconic(wh)) {
				pick = id;
				break;
			}
		}
	}
	if (pick) this->focusWin(pick);
	return true;
}

bool Manager::moveCurrentWorkspaceToMonitor(const QString& target) {
	auto* model = DesktopModel::instance();
	const auto areas = this->monitorAreas();
	if (areas.isEmpty()) return false;
	QString srcName;
	for (const auto& a: areas) {
		if (a.id == model->focusedMonitor()) {
			srcName = a.name;
			break;
		}
	}
	if (srcName.isEmpty()) {
		if (const auto* st = this->engine.window(this->focused())) srcName = st->key.monitor;
		else srcName = areas.first().name;
	}
	int dstId = 0;
	auto dstName = policy::resolveMonitorTarget(target, srcName, areas, &dstId);
	if (dstName.isEmpty() || dstName == srcName) return false;
	const int cur = model->currentWorkspace();
	const auto list = this->engine.windowsOn(WsKey {cur, srcName});
	for (WinId win: list) this->moveWindowToMonitor(win, dstName);
	model->setFocusedMonitor(dstId);
	this->markDirty(WsKey {cur, srcName});
	this->markDirty(WsKey {cur, dstName});
	return true;
}

bool Manager::swapActiveWorkspaces(const QString& arg) {
	auto* model = DesktopModel::instance();
	const auto areas = this->monitorAreas();
	if (areas.size() < 2) return false;
	const auto parts = arg.trimmed().split(QRegularExpression("[,\\s]+"), Qt::SkipEmptyParts);
	if (parts.size() < 2) return false;
	QString curName = areas.first().name;
	for (const auto& a: areas) {
		if (a.id == model->focusedMonitor()) {
			curName = a.name;
			break;
		}
	}
	auto m1 = policy::resolveMonitorTarget(parts[0], curName, areas);
	auto m2 = policy::resolveMonitorTarget(parts[1], curName, areas);
	if (m1.isEmpty() || m2.isEmpty() || m1 == m2) return false;
	const int cur = model->currentWorkspace();
	const auto list1 = this->engine.windowsOn(WsKey {cur, m1});
	const auto list2 = this->engine.windowsOn(WsKey {cur, m2});
	for (WinId win: list1) this->moveWindowToMonitor(win, m2);
	for (WinId win: list2) this->moveWindowToMonitor(win, m1);
	this->markDirty(WsKey {cur, m1});
	this->markDirty(WsKey {cur, m2});
	return true;
}

bool Manager::focusDir(WinId w, Dir d) {
	auto* model = DesktopModel::instance();
	auto cur = model->currentWorkspace();
	const auto areas = this->monitorAreas();
	QList<Placement> all;
	for (const auto& g: areas) {
		auto pl = policy::visibleMonitorPlacements(this->engine.arrange(WsKey {cur, g.name}, g.work, g.monitor, g.scale));
		for (auto& p: pl) {
			auto h = toHwnd(p.id);
			if (!IsWindow(h) || IsIconic(h)) continue;
			if (p.floating || p.fullscreen >= 0) p.rect = frameBounds(h);
			all.append(p);
		}
	}
	QString focusedMonName = areas.isEmpty() ? QString() : areas.first().name;
	QRect focusedMonRect = areas.isEmpty() ? QRect() : areas.first().monitor;
	for (const auto& a: areas) {
		if (a.id == model->focusedMonitor()) {
			focusedMonName = a.name;
			focusedMonRect = a.monitor;
			break;
		}
	}
	const auto* st = w ? this->engine.window(w) : nullptr;
	const bool onEmptyFocusedMon = !st || !this->wins.contains(toHwnd(w)) || (!focusedMonName.isEmpty() && st->key.monitor != focusedMonName);
	if (onEmptyFocusedMon) {
		if (!focusedMonRect.isValid()) return false;
		constexpr WinId kOrigin = ~WinId(0);
		QList<Placement> candidates = all;
		candidates.append(Placement {kOrigin, focusedMonRect});
		if (WinId n = neighbour(kOrigin, d, candidates)) return this->focusWin(n);
		int adjId = 0;
		QString adj = policy::adjacentMonitor(focusedMonName, d, areas, &adjId);
		if (!adj.isEmpty()) {
			model->setFocusedMonitor(adjId);
			return true;
		}
		return false;
	}
	if (WinId n = neighbour(w, d, all)) return this->focusWin(n);
	int adjId = 0;
	QString adj = policy::adjacentMonitor(st->key.monitor, d, areas, &adjId);
	if (!adj.isEmpty()) {
		model->setFocusedMonitor(adjId);
		return true;
	}
	return false;
}

bool Manager::moveDir(WinId w, Dir d, bool swapOnly) {
	const auto* st = this->engine.window(w);
	auto key = st->key;
	if (st->floating) {
		// Floating: nudge like moveactive.
		int step = static_cast<int>(50 * this->geoFor(key.monitor).scale);
		QString arg = d == Dir::Left ? QString("-%1 0").arg(step) : d == Dir::Right ? QString("%1 0").arg(step)
		            : d == Dir::Up   ? QString("0 -%1").arg(step) : QString("0 %1").arg(step);
		return this->moveActive(w, arg);
	}
	WsKey oldKey, newKey;
	if (!policy::moveTiledDir(this->engine, w, d, swapOnly, this->monitorAreas(), &oldKey, &newKey)) return false;
	if (oldKey.monitor != newKey.monitor) {
		HWND h = toHwnd(w);
		if (IsZoomed(h)) {
			this->sysShow(h, SW_RESTORE);
			this->wins[h].maximizedFs = false;
		}
		this->refreshMinSizeFor(w, newKey.monitor, true);
		this->wins[h].hasTarget = false;
		this->notifyState(w);
	}
	this->markDirty(oldKey);
	this->markDirty(newKey);
	return true;
}

bool Manager::resizeActive(WinId w, const QString& argIn) {
	const auto* st = this->engine.window(w);
	auto g = this->geoFor(st->key.monitor);
	auto parts = argIn.trimmed().split(' ', Qt::SkipEmptyParts);
	bool exact = !parts.isEmpty() && parts.first().toLower() == "exact";
	if (exact) parts.removeFirst();
	if (parts.size() < 2) return false;
	auto cur = st->floating ? st->floatRect : this->wins.value(toHwnd(w)).target;
	auto value = [&](const QString& p, int span) {
		if (p.endsWith('%')) return static_cast<int>(span * p.chopped(1).toDouble() / 100.0);
		return static_cast<int>(std::lround(p.toDouble() * g.scale));
	};
	int dx = value(parts[0], g.work.width());
	int dy = value(parts[1], g.work.height());
	if (exact) {
		dx -= cur.width();
		dy -= cur.height();
	}
	if (st->floating) {
		this->engine.resize(w, dx, dy, g.work);
		this->applyFloat.insert(toHwnd(w));
	} else if (!this->engine.resize(w, dx, dy, g.work)) {
		return false;
	}
	this->markDirty(st->key);
	return true;
}

bool Manager::moveActive(WinId w, const QString& argIn) {
	const auto* st = this->engine.window(w);
	auto g = this->geoFor(st->key.monitor);
	auto parts = argIn.trimmed().split(' ', Qt::SkipEmptyParts);
	bool exact = !parts.isEmpty() && parts.first().toLower() == "exact";
	if (exact) parts.removeFirst();
	if (parts.size() < 2) return false;
	auto px = [&](const QString& p, int span) {
		if (p.endsWith('%')) return static_cast<int>(span * p.chopped(1).toDouble() / 100.0);
		return static_cast<int>(std::lround(p.toDouble() * g.scale));
	};
	int x = px(parts[0], g.work.width());
	int y = px(parts[1], g.work.height());
	if (!st->floating) {
		// Tiled windows move through the layout, like Hyprland.
		if (x == 0 && y == 0) return false;
		Dir d = std::abs(x) >= std::abs(y) ? (x < 0 ? Dir::Left : Dir::Right) : (y < 0 ? Dir::Up : Dir::Down);
		return this->moveDir(w, d, false);
	}
	auto r = st->floatRect;
	if (exact) r.moveTo(g.monitor.x() + x, g.monitor.y() + y);
	else r.translate(x, y);
	auto oldKey = st->key;
	this->engine.setFloatRect(w, r);
	this->applyFloat.insert(toHwnd(w));
	auto mon = this->monitorAt(r.center());
	if (!mon.isEmpty() && mon != oldKey.monitor) {
		WsKey newKey {oldKey.workspace, mon};
		this->engine.moveWindow(w, newKey, 0);
		this->resetMinSizeFor(w);
		this->notifyState(w);
		this->markDirty(oldKey);
		this->markDirty(newKey);
		return true;
	}
	this->markDirty(oldKey);
	return true;
}

bool Manager::center(WinId w) {
	const auto* st = this->engine.window(w);
	if (!st->floating) return false;
	auto g = this->geoFor(st->key.monitor);
	auto r = st->floatRect;
	r.moveCenter(g.work.center());
	this->engine.setFloatRect(w, r);
	this->applyFloat.insert(toHwnd(w));
	this->markDirty(st->key);
	return true;
}

// ---- mouse --------------------------------------------------------------------------------
void Manager::dragStart(int button, QPoint p) {
	POINT pt {p.x(), p.y()};
	HWND under = WindowFromPoint(pt);
	HWND h = under ? GetAncestor(under, GA_ROOT) : nullptr;
	auto it = this->wins.find(h);
	if (it == this->wins.end()) return;
	// A mouse press while Win is down: make sure the Win release is not a "tap" (launcher /
	// Start menu). The unassigned mask key reads as "another key was pressed".
	INPUT in[2] {};
	in[0].type = INPUT_KEYBOARD;
	in[0].ki.wVk = static_cast<WORD>(kMaskVk);
	in[1] = in[0];
	in[1].ki.dwFlags = KEYEVENTF_KEYUP;
	SendInput(2, in, sizeof(INPUT));
	const auto* st = this->engine.window(toId(h));
	this->focusWin(toId(h));
	if (!st || st->fullscreen >= 0 || IsZoomed(h)) return;
	this->drag = Drag {};
	this->drag.h = h;
	this->drag.button = button;
	this->drag.start = p;
	this->drag.last = p;
	this->drag.startRect = frameBounds(h);
	this->drag.tiled = !st->floating && st->fullscreen < 0;
	auto c = this->drag.startRect.center();
	this->drag.corner = (p.x() < c.x() ? 0 : 1) + (p.y() < c.y() ? 0 : 2);
	this->anims.remove(h);
}

void Manager::dragMove(QPoint p) {
	MouseDragHook::instance().moveHandled();
	auto h = this->drag.h;
	if (!h) return;
	auto it = this->wins.find(h);
	if (it == this->wins.end()) return;
	auto w = toId(h);
	const auto* st = this->engine.window(w);
	if (!st || st->fullscreen >= 0 || IsZoomed(h)) return;
	QPoint delta = p - this->drag.start;
	if (this->drag.button == 0) {
		auto r = this->drag.startRect.translated(delta);
		this->setPos(*it, outerFor(h, r));
		return;
	}
	if (this->drag.tiled) {
		auto step = p - this->drag.last;
		if (step.manhattanLength() < 2) return;
		this->drag.last = p;
		auto g = this->geoFor(st->key.monitor);
		if (this->engine.resizeWithMouse(w, step.x(), step.y(), this->drag.corner, g.work)) {
			auto pl = this->engine.arrange(st->key, g.work, g.monitor, g.scale);
			for (const auto& pp: pl) {
				auto ph = toHwnd(pp.id);
				auto pm = this->wins.find(ph);
				if (pp.tiled && pm != this->wins.end() && !IsIconic(ph)) this->place(*pm, pp.rect, false);
			}
		}
		return;
	}
	auto r = this->drag.startRect;
	if (this->drag.corner & 1) r.setRight(r.right() + delta.x());
	else r.setLeft(r.left() + delta.x());
	if (this->drag.corner & 2) r.setBottom(r.bottom() + delta.y());
	else r.setTop(r.top() + delta.y());
	if (r.width() < 120 || r.height() < 80) return;
	this->setPos(*it, outerFor(h, r));
}

void Manager::dragEnd(QPoint p) {
	auto h = this->drag.h;
	auto d = this->drag;
	this->drag = Drag {};
	if (!h || !this->wins.contains(h)) return;
	auto w = toId(h);
	const auto* st = this->engine.window(w);
	if (!st) return;
	auto key = st->key;
	if (st->floating) {
		auto r = frameBounds(h);
		this->engine.setFloatRect(w, r);
		auto mon = this->monitorAt(r.center());
		if (mon.isEmpty()) mon = this->monitorAt(p);
		if (!mon.isEmpty() && mon != key.monitor) {
			WsKey newKey {key.workspace, mon};
			this->engine.moveWindow(w, newKey, 0);
			this->resetMinSizeFor(w);
			this->notifyState(w);
			this->markDirty(key);
			this->markDirty(newKey);
		}
		return;
	}
	if (d.button == 0 && d.tiled) {
		this->wins[h].hasTarget = false;
		if (policy::isDrag(d.start, p)) this->dropAt(w, p, key); // Win+click without a drag: no drop
		else this->markDirty(key);
		return;
	}
	if (d.button != 0 && d.tiled && policy::isDrag(d.start, p)) this->treeLog(w, "split resized with Win+right-drag");
	this->markDirty(key);
}

void Manager::dropAt(WinId w, QPoint p, const WsKey& key) {
	// The tile under the cursor from a fresh arrangement (policy::dropTarget): remembered rects of
	// maximized / full-screen windows are stale and must never take a drop.
	auto cur = DesktopModel::instance()->currentWorkspace();
	auto mon = this->monitorAt(p);
	WinId other = 0;
	QRect rect;
	if (!mon.isEmpty()) {
		auto g = this->geoFor(mon);
		other = policy::dropTarget(this->engine.arrange(WsKey {cur, mon}, g.work, g.monitor, g.scale), p, w, &rect);
	}
	if (other) {
		// Like Hyprland: the dropped window splits the tile under the cursor on the cursor's side
		// (left part of the tile -> left of it); the middle of the tile swaps the two.
		const auto* stOther = this->engine.window(other);
		const QString otherMon = stOther ? stOther->key.monitor : QString();
		Dir side {};
		bool edge = dropZone(rect, p, &side);
		bool ok = edge ? this->engine.insertAt(w, other, side) : this->engine.swap(w, other);
		if (ok) {
			if (!otherMon.isEmpty() && otherMon != key.monitor) {
				this->refreshMinSizeFor(w, otherMon, true);
				this->notifyState(w);
				if (!edge) {
					this->refreshMinSizeFor(other, key.monitor, false);
					this->notifyState(other);
				}
			}
			this->treeLog(w, edge ? QString("dropped %1 of %2").arg(dirName(side), desktop::hwndAddress(other))
			                      : QString("dropped onto %1: swapped").arg(desktop::hwndAddress(other)));
		}
	} else if (!mon.isEmpty() && mon != key.monitor) {
		this->engine.moveWindow(w, WsKey {key.workspace, mon}, 0);
		this->refreshMinSizeFor(w, mon, true);
		this->notifyState(w);
		this->treeLog(w, "dropped on monitor " + mon);
	}
	// Empty space / its own tile: it snaps back.
	this->markAllDirty();
}

void Manager::hoverLog(const char* what, HWND h, bool failure) {
	auto now = this->clock.elapsed();
	bool first = this->hoverLogs < 12;
	if (!first && !(failure && now - this->lastHoverFailLog > 10000)) return;
	this->hoverLogs++;
	if (failure) this->lastHoverFailLog = now;
	QString app = "?";
	if (h) {
		DWORD pid = 0;
		GetWindowThreadProcessId(h, &pid);
		if (HANDLE proc = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid)) {
			wchar_t path[MAX_PATH] {};
			DWORD size = MAX_PATH;
			if (QueryFullProcessImageNameW(proc, 0, path, &size)) app = QFileInfo(QString::fromWCharArray(path, size)).completeBaseName().toLower();
			CloseHandle(proc);
		}
	}
	auto line = QString("focus follows mouse: %1 (%2) - %3").arg(app, desktop::hwndAddress(reinterpret_cast<quintptr>(h)), QString::fromUtf8(what));
	if (failure) qCWarning(logWm).noquote() << line;
	else qCInfo(logWm).noquote() << line;
}

bool Manager::hoverFocus(HWND h, const char** how) {
	// Not DesktopModel::focusWindow: its Alt press + release would open the old window's menu bar
	// on every hover. Same ladder as the panels' / Start guard's handoff instead.
	*how = "SetForegroundWindow";
	if (SetForegroundWindow(h) && GetForegroundWindow() == h) return true;
	// Join the foreground thread's input state: SetForegroundWindow from an attached thread passes.
	HWND fg = GetForegroundWindow();
	DWORD fgThread = fg ? GetWindowThreadProcessId(fg, nullptr) : 0;
	DWORD self = GetCurrentThreadId();
	bool attached = fgThread && fgThread != self && AttachThreadInput(fgThread, self, TRUE);
	BringWindowToTop(h);
	SetForegroundWindow(h);
	if (attached) AttachThreadInput(fgThread, self, FALSE);
	*how = attached ? "AttachThreadInput" : "BringWindowToTop";
	if (GetForegroundWindow() == h) return true;
	// Last resort: a lone tagged Alt release (no press, so no menu opens; our keyboard hook ignores
	// it) counts as our input and lifts the foreground lock.
	INPUT in {};
	in.type = INPUT_KEYBOARD;
	in.ki.wVk = VK_MENU;
	in.ki.dwFlags = KEYEVENTF_KEYUP;
	in.ki.dwExtraInfo = desktop::kInjectTag;
	SendInput(1, &in, sizeof(in));
	SetForegroundWindow(h);
	*how = "tagged Alt release";
	return GetForegroundWindow() == h;
}

void Manager::checkHoverHealth() {
	if (!this->started || !policy::followMouseEnabled(this->cfg.followMouse)) return;
	auto& hook = MouseDragHook::instance();
	POINT pt {};
	if (!GetCursorPos(&pt)) return; // secure desktop: nothing to check
	bool moved = pt.x != this->lastHealthPos.x || pt.y != this->lastHealthPos.y;
	this->lastHealthPos = pt;
	if (!moved || this->drag.h) return;
	// If UIPI or a transient transition suppressed WH_MOUSE_LL, schedule hover directly too.
	if (!this->hoverTimer.isActive()) this->hoverTimer.start(80);
	auto now = this->clock.elapsed();
	// The pointer moved in the last 2 s, yet no hover report came in for longer: the hook is gone
	// (Windows removes a low-level hook after a callback timeout) or the coalescing flag is stuck.
	bool dead = !hook.hookInstalled() || GetTickCount() - hook.lastEventTick() > 2500;
	if (!dead && now - this->lastHoverMsg < 2500) return;
	if (this->hoverReinstalls++ < 20)
		qCWarning(logWm).noquote() << QString("focus follows mouse: pointer moved but %1; reinstalling the mouse hook")
		                                  .arg(dead ? "the mouse hook saw nothing" : "no hover report arrived");
	hook.reinstall();
	this->lastHoverMsg = now;
}

void Manager::checkHover() {
	if (!this->started || !policy::followMouseEnabled(this->cfg.followMouse)) return;
	this->hoverTimer.setInterval(80);
	if (DesktopModel::instance()->isSwitchRecent(320)) return;
	policy::HoverInput in;
	in.dragOrMoveSize = this->drag.h || this->moveSizeWnd;
	for (int vk: {VK_LBUTTON, VK_RBUTTON, VK_MBUTTON, VK_XBUTTON1, VK_XBUTTON2})
		if (GetAsyncKeyState(vk) & 0x8000) in.buttonsHeld = true;
	POINT pt {};
	if (!GetCursorPos(&pt)) return;
	HWND under = WindowFromPoint(pt);
	HWND root = under ? GetAncestor(under, GA_ROOT) : nullptr;
	in.nothingUnder = root == nullptr;
	DWORD pid = 0;
	if (root) GetWindowThreadProcessId(root, &pid);
	in.ownUnder = root && pid == GetCurrentProcessId(); // the shell's own bars and popups never take focus
	HWND fg = GetForegroundWindow();
	HWND fgRoot = fg ? GetAncestor(fg, GA_ROOT) : nullptr;
	in.underIsForeground = root && (root == fg || root == fgRoot);
	auto it = root ? this->wins.constFind(root) : this->wins.constEnd();
	const WindowState* st = nullptr;
	if (it == this->wins.constEnd() || !it->inEngine) {
		in.underManaged = false;
	} else {
		in.underMinimized = it->minimized || IsIconic(root);
		in.underNeedsHelper = it->viaHelper && !this->helper.connected();
		st = this->engine.window(toId(root));
		in.underManaged = st != nullptr;
		in.underOtherWorkspace = st && st->key.workspace != DesktopModel::instance()->currentWorkspace();
	}
	HMONITOR underMon = root ? MonitorFromWindow(root, MONITOR_DEFAULTTONEAREST) : nullptr;
	HMONITOR fgMon = fgRoot ? MonitorFromWindow(fgRoot, MONITOR_DEFAULTTONEAREST) : nullptr;
	if (fgRoot) {
		DWORD fpid = 0;
		DWORD tid = GetWindowThreadProcessId(fgRoot, &fpid);
		// Only captionless layer-shell panels (launchers / popouts / lock) block hover focus;
		// standalone settings/welcome windows (WS_CAPTION) allow normal focus-follows-mouse.
		in.ownForeground = fpid == GetCurrentProcessId() && IsWindowVisible(fgRoot) && !(GetWindowLongW(fgRoot, GWL_STYLE) & WS_CAPTION);
		GUITHREADINFO gi {};
		gi.cbSize = sizeof(gi);
		in.foregroundMenuMode = GetGUIThreadInfo(tid, &gi) && (gi.flags & (GUI_INMENUMODE | GUI_POPUPMENUMODE | GUI_SYSTEMMENUMODE | GUI_INMOVESIZE));
		if (!this->wins.contains(fgRoot) && !in.ownForeground) {
			wchar_t clsBuf[64] {};
			GetClassNameW(fgRoot, clsBuf, 64);
			QString fgApp;
			if (HANDLE proc = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, fpid)) {
				wchar_t path[MAX_PATH] {};
				DWORD sz = MAX_PATH;
				if (QueryFullProcessImageNameW(proc, 0, path, &sz)) fgApp = QFileInfo(QString::fromWCharArray(path, sz)).completeBaseName().toLower();
				CloseHandle(proc);
			}
			auto fgStyle = static_cast<quint32>(GetWindowLongW(fgRoot, GWL_STYLE));
			bool fgMax = IsZoomed(fgRoot) != FALSE;
			bool coversMon = false;
			if (auto mon = MonitorFromWindow(fgRoot, MONITOR_DEFAULTTONULL)) {
				MONITORINFO mi {};
				mi.cbSize = sizeof(mi);
				RECT wr {};
				GetWindowRect(fgRoot, &wr);
				if (GetMonitorInfoW(mon, &mi)) {
					coversMon = wr.left <= mi.rcMonitor.left && wr.top <= mi.rcMonitor.top &&
					            wr.right >= mi.rcMonitor.right && wr.bottom >= mi.rcMonitor.bottom;
				}
			}
			HWND owner = GetWindow(fgRoot, GW_OWNER);
			bool ownedByUnder = root && (owner == root || GetAncestor(fgRoot, GA_ROOTOWNER) == root);
			in.foregroundUnmanaged = policy::foregroundBlocksHover(QString::fromWCharArray(clsBuf), fgApp, fgStyle, fgMax,
			                                                       coversMon && fgMon == underMon, ownedByUnder);
		} else if (const auto* fs = this->engine.window(toId(fgRoot)); fs && fs->fullscreen == 0 && fgMon == underMon) {
			in.foregroundFullscreen = true;
		}
	}
	QUERY_USER_NOTIFICATION_STATE qs {};
	if (SUCCEEDED(SHQueryUserNotificationState(&qs))) in.quns = static_cast<int>(qs);
	in.gameMode = underMon && gamemode::isMonitorFullscreen(underMon);
	if (const char* why = policy::hoverSkipReason(in)) {
		// The frequent, obvious ones are not worth a line.
		if (!in.underIsForeground && !in.buttonsHeld && !in.dragOrMoveSize && !in.nothingUnder) this->hoverLog(why, root, false);
		return;
	}
	const bool alreadyFg = (fgRoot == root) || (this->effectiveActiveHwnd() == root);
	const char* how = "";
	bool ok = false;
	if (it->viaHelper) {
		how = "elevated helper";
		ok = this->helper.focus(root);
	} else {
		ok = this->hoverFocus(root, &how);
	}
	if (!ok) {
		this->hoverLog(QString("Windows refused the focus change (foreground lock; tried up to %1)").arg(how).toUtf8().constData(), root, true);
		return;
	}
	this->hoverLog(QString("focused (%1)").arg(how).toUtf8().constData(), root, false);
	if (!alreadyFg) this->refreshBordersForFocus();
}

void Manager::onMoveSize(DWORD event, HWND h) {
	auto it = this->wins.find(h);
	if (it == this->wins.end()) return;
	auto w = toId(h);
	if (event == EVENT_SYSTEM_MOVESIZESTART) {
		this->moveSizeWnd = h;
		this->moveSizeStart = frameBounds(h);
		this->anims.remove(h);
		return;
	}
	if (event != EVENT_SYSTEM_MOVESIZEEND || this->moveSizeWnd != h) return;
	this->moveSizeWnd = nullptr;
	const auto* st = this->engine.window(w);
	if (!st) return;
	auto now = frameBounds(h);
	if (st->floating) {
		auto key = st->key;
		this->engine.setFloatRect(w, now);
		auto mon = this->monitorAt(now.center());
		if (mon.isEmpty()) {
			POINT cur {};
			if (GetCursorPos(&cur)) mon = this->monitorAt(QPoint(cur.x, cur.y));
		}
		if (!mon.isEmpty() && mon != key.monitor) {
			WsKey newKey {key.workspace, mon};
			this->engine.moveWindow(w, newKey, 0);
			this->resetMinSizeFor(w);
			this->notifyState(w);
			this->markDirty(key);
			this->markDirty(newKey);
		}
		return;
	}
	auto key = st->key;
	auto& m = it.value();
	m.hasTarget = false;
	if (IsZoomed(h)) return; // snapped to maximize: consider() turns it into fullscreen 1
	int dw = now.width() - this->moveSizeStart.width();
	int dh = now.height() - this->moveSizeStart.height();
	// A border resize keeps the opposite edges; a title-bar move that Windows Snap resized (dragged
	// to a screen edge) moves both edges and is a drop, not a resize. A click in a title bar or a
	// browser's tab strip / drag region also enters and leaves the move loop: not a drop.
	switch (policy::classifyMoveSizeEnd(this->moveSizeStart, now)) {
	case policy::MoveSizeEnd::Click: this->markDirty(key); return;
	case policy::MoveSizeEnd::Resize: {
		// Border resize: grow the tile on the dragged edges.
		auto g = this->geoFor(key.monitor);
		if (this->engine.resize(w, dw, dh, g.work)) this->treeLog(w, QString("split resized by a border drag (%1, %2 px)").arg(dw).arg(dh));
		this->markDirty(key);
		return;
	}
	case policy::MoveSizeEnd::Drop: break;
	}
	POINT cur {};
	GetCursorPos(&cur);
	this->dropAt(w, QPoint(cur.x, cur.y), key);
}

LRESULT Manager::onMessage(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
	switch (msg) {
	case MouseDragHook::StartMsg: this->dragStart(static_cast<int>(wp), QPoint(GET_X_LPARAM(lp), GET_Y_LPARAM(lp))); return 0;
	case MouseDragHook::MoveMsg: {
		auto pt = MouseDragHook::instance().latest();
		this->dragMove(QPoint(pt.x, pt.y));
		return 0;
	}
	case MouseDragHook::EndMsg: this->dragEnd(QPoint(GET_X_LPARAM(lp), GET_Y_LPARAM(lp))); return 0;
	case MouseDragHook::HoverMsg:
		MouseDragHook::instance().hoverHandled();
		this->lastHoverMsg = this->clock.elapsed();
		if (!this->hoverTimer.isActive() || !DesktopModel::instance()->isSwitchRecent(320)) {
			this->hoverTimer.start(80); // restarts: fires once the pointer rests
		}
		return 0;
	case WM_SETTINGCHANGE:
		if (wp == SPI_SETWORKAREA) this->markAllDirty();
		break;
	case WM_DISPLAYCHANGE:
	case WM_DPICHANGED: this->onMonitorsOrDpiChanged(); break;
	default: break;
	}
	return DefWindowProcW(hwnd, msg, wp, lp);
}

// =============================================================================================
bool tilingWanted(const QJsonObject& manifest, const QString& configDir) {
	auto v = manifest.value("tiling");
	if (v.isBool()) return v.toBool();
	auto kind = manifest.value("source").toObject().value("kind").toString();
	if (kind != "zip" && kind != "folder") return false;
	QDirIterator it(configDir, {"*.qml"}, QDir::Files, QDirIterator::Subdirectories);
	int n = 0;
	while (it.hasNext() && n++ < 3000) {
		QFile f(it.next());
		if (f.open(QFile::ReadOnly) && f.read(65536).contains("import Quickshell.Hyprland")) return true;
	}
	return false;
}

namespace {

void startManager(const ShellContext& ctx) {
	if (gManager) return;
	if (!gMutex) {
		gMutex = CreateMutexW(nullptr, FALSE, L"Local\\DesktopStudio.QmlHost.Tiling");
		if (gMutex && GetLastError() == ERROR_ALREADY_EXISTS) {
			CloseHandle(gMutex);
			gMutex = nullptr;
			qCInfo(logWm) << "tiling: another QmlHost already tiles; this one does not";
			return;
		}
	}
	auto* m = new Manager(ctx);
	m->startWm();
}

void stopManager() {
	if (!gManager) return;
	auto* m = gManager;
	m->shutdownWm();
	m->deleteLater();
	if (gMutex) {
		CloseHandle(gMutex);
		gMutex = nullptr;
	}
}

} // namespace

void startForShell(const ShellContext& ctx) {
	if (desktop::renderMode() || desktop::fakeData()) return;
	desktop::DesktopSwitchAnimator::instance().setParams(desktop::DesktopSwitchAnimator::instance().params(), ctx.shellDir);
	if (qEnvironmentVariable("QMLHOST_NO_TILING") == "1") {
		qCInfo(logWm) << "tiling: off (QMLHOST_NO_TILING=1)";
		return;
	}
	auto apply = [ctx] {
		auto want = tilingWanted(manifestOf(ctx.shellDir), ctx.configDir);
		if (want && !gManager) startManager(ctx);
		else if (!want && gManager) stopManager();
	};
	apply();
	if (!gManager) qCInfo(logWm) << "tiling: off for this shell (shell.json \"tiling\")";
	// Follow shell.json (Studio's toggle) without a restart.
	if (!ctx.shellDir.isEmpty() && !gWatcher) {
		auto* timer = new QTimer(QCoreApplication::instance());
		gWatcher = timer;
		auto path = ctx.shellDir + "/shell.json";
		auto stamp = std::make_shared<qint64>(QFileInfo(path).lastModified().toMSecsSinceEpoch());
		QObject::connect(timer, &QTimer::timeout, timer, [path, stamp, apply] {
			auto now = QFileInfo(path).lastModified().toMSecsSinceEpoch();
			if (now == *stamp) return;
			*stamp = now;
			apply();
		});
		timer->start(1500);
	}
	desktop::onShutdown(QCoreApplication::instance(), [] { stop(); });
}

void stop() {
	stopManager();
	resetAllTouched();
}

} // namespace qmlhost::wm
