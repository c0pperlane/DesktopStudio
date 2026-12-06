#pragma once
// Pure decisions that keep the tiling tree stable, Hyprland style: the tree only changes when a
// window opens or closes, on explicit user actions (drag and drop, keybinds, split resizes) and on
// minimize / restore. Everything an app does on its own (a browser changing its title while
// navigating, Chromium / Firefox clicks in a drag region, transient self-resizes, moving itself to
// another monitor) is corrected back without touching the tree or the split ratios.
//
// manager.cpp makes these calls; the --self-test replays browser-like event sequences through the
// same functions and the layout engine with fake windows (selftest_wm.cpp, "tiling stability").

#include <algorithm>
#include <cmath>
#include <cstdlib>

#include <qlist.h>
#include <qrect.h>
#include <qset.h>

#include "layout.hpp"
#include "rules.hpp"

namespace qmlhost::wm::policy {

// ---- tile / float decision --------------------------------------------------------------------
// A window's tile/float decision may still change this long after it is first managed (apps set
// their final title and styles while they map). After that it is static like Hyprland's static
// window rules ("float" is evaluated once, when the window opens): a browser tab titled
// "... Properties" or "Save As ..." never floats a tiled browser, and back again never re-tiles it
// into a new slot. Ignore (minimized, cloaked, borderless full screen) is not a decision change:
// the manager parks the window with its slot kept.
constexpr qint64 kDecisionSettleMs = 1500;

inline bool decisionMayChange(TileDecision current, TileDecision next, qint64 sinceManagedMs) {
	if (current == next) return false;
	if (current == TileDecision::Ignore || next == TileDecision::Ignore) return false;
	return sinceManagedMs >= 0 && sinceManagedMs < kDecisionSettleMs;
}

// ---- end of a Windows move/size loop on a tiled window -----------------------------------------
// Click:  the frame (almost) did not move: a click in a title bar / drag region (Chromium and
//         Firefox tab strips, Electron title bars) enters and leaves the move loop. Never a drop.
// Resize: a border drag (the opposite edges stayed): the split moves.
// Drop:   a title-bar drag (Snap may also have resized it): the window goes where the cursor is.
enum class MoveSizeEnd : unsigned char { Click, Resize, Drop };
constexpr int kDragThreshold = 12; // px the frame must travel before a title-bar move is a drag

inline MoveSizeEnd classifyMoveSizeEnd(const QRect& was, const QRect& now) {
	int dw = now.width() - was.width();
	int dh = now.height() - was.height();
	auto same = [](int a, int b) { return std::abs(a - b) <= 2; };
	bool keptEdges = (same(now.left(), was.left()) || same(now.right(), was.right())) &&
	                 (same(now.top(), was.top()) || same(now.bottom(), was.bottom()));
	if ((std::abs(dw) > 4 || std::abs(dh) > 4) && keptEdges) return MoveSizeEnd::Resize;
	int travel = std::max({std::abs(now.x() - was.x()), std::abs(now.y() - was.y()), std::abs(dw), std::abs(dh)});
	return travel < kDragThreshold ? MoveSizeEnd::Click : MoveSizeEnd::Drop;
}

// Win+drag: a press and release without moving is not a drop either.
inline bool isDrag(const QPoint& start, const QPoint& end) { return (end - start).manhattanLength() >= kDragThreshold; }

// ---- drop target ------------------------------------------------------------------------------
// The tile under `p` for a drop of `w`, from a FRESH arrangement of that workspace + monitor.
// Remembered rects go stale (a maximized or full-screen window keeps the rect of the tile it had
// before; a split it no longer owns would swallow the drop), so they are never used. Full-screen
// and floating windows are no drop targets.
inline WinId dropTarget(const QList<Placement>& fresh, const QPoint& p, WinId except, QRect* rect = nullptr) {
	for (const auto& pl: fresh) {
		if (!pl.tiled || pl.floating || pl.fullscreen >= 0 || pl.id == except) continue;
		if (!pl.rect.contains(p)) continue;
		if (rect) *rect = pl.rect;
		return pl.id;
	}
	return 0;
}

// ---- monitor of a tiled window --------------------------------------------------------------
// A tiled window found on another monitor than its tile moves there in the tree only for a
// workspace (virtual desktop) move, a user move (Windows' own Win+Shift+arrow while Win is held)
// or when its monitor is gone (unplugged). An app that moves itself is put back.
inline bool followMonitor(bool workspaceChanged, bool userMove, bool oldMonitorGone) {
	return workspaceChanged || userMove || oldMonitorGone;
}

// A parked tile coming back (borderless full screen ended, restored, shown again, desktop switched
// back) returns to its kept slot on the monitor it was parked on, even when the window is found on
// another monitor at that moment (a browser leaving full screen on a secondary monitor briefly
// restores at the primary monitor's DPI / position): `now` is where it is seen, `kept` the slot.
// Only a desktop move, a user move (Win held) or an unplugged monitor take it elsewhere.
inline WsKey returnKey(const WsKey& kept, const WsKey& now, bool userMove, bool keptMonitorGone) {
	if (kept.workspace != now.workspace || kept.monitor == now.monitor) return now;
	return followMonitor(false, userMove, keptMonitorGone) ? now : kept;
}

// Monitor moves when unplugged or switching desktops always follow immediately (bypassing
// busy / grace); only user-held Win moves wait for animations/grace to settle.
inline bool shouldFollowMonitorChange(bool wsChanged, bool monitorGone, bool busy, bool grace, bool userMove) {
	if (wsChanged || monitorGone) return true;
	if (busy || grace) return false;
	return followMonitor(false, userMove, false);
}

// Clamps a floating window's visible rect into `work` (used on monitor unplug and movewindow mon:).
inline QRect clampFloatRect(const QRect& r, const QRect& work) {
	if (!work.isValid()) return r;
	if (!r.isValid() || r.isEmpty()) {
		QSize sz(std::min(640, work.width()), std::min(480, work.height()));
		QRect centered(QPoint(0, 0), sz);
		centered.moveCenter(work.center());
		return centered;
	}
	int w = std::min(r.width(), work.width());
	int h = std::min(r.height(), work.height());
	int x = std::clamp(r.x(), work.x(), work.x() + std::max(0, work.width() - w));
	int y = std::clamp(r.y(), work.y(), work.y() + std::max(0, work.height() - h));
	return QRect(x, y, w, h);
}

inline int scaleBorderPx(int px, double srcScale, double dstScale) {
	double ratio = (srcScale > 0.0 && dstScale > 0.0) ? (dstScale / srcScale) : 1.0;
	return std::clamp(static_cast<int>(std::lround(px * ratio)), 0, 80);
}

// ---- multi-monitor targeting, directional move, and fullscreen focus filtering -----------------
struct MonitorArea {
	int id = 0;
	QString name;
	QString description;
	QRect monitor;
	QRect work;
	double scale = 1.0;
};

inline QString adjacentMonitor(const QString& currentName, Dir d, const QList<MonitorArea>& monitors, int* idOut = nullptr) {
	QList<Placement> mons;
	WinId self = 0;
	for (qsizetype i = 0; i < monitors.size(); i++) {
		mons.append(Placement {static_cast<WinId>(i + 1), monitors[i].monitor});
		if (monitors[i].name == currentName) self = static_cast<WinId>(i + 1);
	}
	WinId target = self ? neighbour(self, d, mons) : 0;
	if (!target) return {};
	const auto& g = monitors[static_cast<qsizetype>(target - 1)];
	if (g.name == currentName) return {};
	if (idOut) *idOut = g.id;
	return g.name;
}

inline QString resolveMonitorTarget(const QString& targetIn, const QString& currentName, const QList<MonitorArea>& monitors,
                                    int* idOut = nullptr) {
	if (monitors.isEmpty()) return {};
	QString t = targetIn.trimmed();
	if (t.isEmpty()) return {};
	auto pick = [&](const MonitorArea& m) {
		if (idOut) *idOut = m.id;
		return m.name;
	};
	if (t.compare("current", Qt::CaseInsensitive) == 0) {
		for (const auto& m: monitors)
			if (m.name == currentName) return pick(m);
		return pick(monitors.first());
	}
	Dir d {};
	if (parseDir(t, &d)) return adjacentMonitor(currentName, d, monitors, idOut);
	if (t.startsWith('+') || t.startsWith('-')) {
		bool ok = false;
		int delta = t.toInt(&ok);
		if (ok) {
			qsizetype curIdx = 0;
			for (qsizetype i = 0; i < monitors.size(); i++) {
				if (monitors[i].name == currentName) {
					curIdx = i;
					break;
				}
			}
			qsizetype n = monitors.size();
			qsizetype idx = ((curIdx + delta) % n + n) % n;
			return pick(monitors[idx]);
		}
	}
	for (const auto& m: monitors) {
		if (m.name.compare(t, Qt::CaseInsensitive) == 0
		    || (!m.description.isEmpty() && m.description.compare(t, Qt::CaseInsensitive) == 0))
		{
			return pick(m);
		}
	}
	bool ok = false;
	int num = t.toInt(&ok);
	if (ok) {
		for (const auto& m: monitors)
			if (m.id == num) return pick(m);
		if (num >= 0 && num < monitors.size()) return pick(monitors[num]);
	}
	return {};
}

inline bool moveTiledDir(TilingEngine& engine, WinId w, Dir d, bool swapOnly, const QList<MonitorArea>& monitors,
                         WsKey* oldKeyOut = nullptr, WsKey* newKeyOut = nullptr) {
	const auto* st = engine.window(w);
	if (!st || st->floating) return false;
	auto key = st->key;
	auto findMonitor = [&](const QString& name) -> MonitorArea {
		for (const auto& m: monitors)
			if (m.name == name) return m;
		return monitors.isEmpty() ? MonitorArea {} : monitors.first();
	};
	auto gSelf = findMonitor(key.monitor);
	auto samePl = engine.arrange(key, gSelf.work, gSelf.monitor, gSelf.scale);
	QList<Placement> sameTiled;
	for (const auto& p: samePl)
		if (p.tiled) sameTiled.append(p);
	if (WinId n = neighbour(w, d, sameTiled)) {
		engine.swap(w, n);
		if (oldKeyOut) *oldKeyOut = key;
		if (newKeyOut) *newKeyOut = key;
		return true;
	}
	if (swapOnly) {
		QList<Placement> allTiled;
		for (const auto& g: monitors) {
			auto pl = engine.arrange(WsKey {key.workspace, g.name}, g.work, g.monitor, g.scale);
			for (const auto& p: pl)
				if (p.tiled) allTiled.append(p);
		}
		if (WinId n = neighbour(w, d, allTiled)) {
			const auto* sn = engine.window(n);
			auto other = sn ? sn->key : key;
			engine.swap(w, n);
			if (oldKeyOut) *oldKeyOut = key;
			if (newKeyOut) *newKeyOut = other;
			return true;
		}
		return false;
	}
	QString targetMon = adjacentMonitor(key.monitor, d, monitors);
	if (targetMon.isEmpty() || targetMon == key.monitor) return false;
	WsKey targetKey {key.workspace, targetMon};
	engine.moveWindow(w, targetKey, 0);
	if (oldKeyOut) *oldKeyOut = key;
	if (newKeyOut) *newKeyOut = targetKey;
	return true;
}

inline QList<Placement> visibleMonitorPlacements(const QList<Placement>& pl) {
	int fsMode = -1;
	for (const auto& p: pl) {
		if (p.fullscreen >= 0) fsMode = (fsMode < 0) ? p.fullscreen : std::min(fsMode, p.fullscreen);
	}
	if (fsMode < 0) return pl;
	QList<Placement> visible;
	for (const auto& p: pl) {
		if (p.fullscreen >= 0 || (fsMode == 1 && p.floating)) visible.append(p);
	}
	return visible;
}

// ---- parked slots -------------------------------------------------------------------------------
// A parked window (out of the layout, slot kept) loses its slot when it is closed, or when it has
// been hidden (tray) for over a minute. A window that is still visible but not tiled for now
// (borderless full screen video, cloaked by the app) keeps its slot however long it takes.
constexpr qint64 kParkedHiddenMs = 60000;
inline bool dropParkedSlot(bool exists, bool visible, qint64 awayMs) { return !exists || (!visible && awayMs > kParkedHiddenMs); }

// ---- minimum sizes ------------------------------------------------------------------------------
// A tiled window that sits at its tile's origin but larger than the tile refuses that size: its
// minimum. Learned only from a STABLE refusal, the same oversized frame for the same target seen
// twice at least kRefusalStableMs apart (the manager puts the window back in between). A transient
// size (a browser navigating, a resize still in flight, a page going full screen and back) is just
// put back.
constexpr qint64 kRefusalStableMs = 300;

struct RefusalProbe {
	QRect target;
	QSize seen;
	qint64 at = -1;
};
enum class Refusal : unsigned char { None, Wait, Learn };

inline bool refusesTile(const QRect& target, const QRect& actual) {
	bool atTile = std::abs(actual.x() - target.x()) <= 3 && std::abs(actual.y() - target.y()) <= 3;
	bool notSmaller = actual.width() >= target.width() - 3 && actual.height() >= target.height() - 3;
	bool bigger = actual.width() > target.width() + 3 || actual.height() > target.height() + 3;
	return atTile && notSmaller && bigger;
}

inline Refusal observeRefusal(RefusalProbe& probe, const QRect& target, const QRect& actual, qint64 now) {
	if (!refusesTile(target, actual)) {
		probe = {};
		return Refusal::None;
	}
	bool same = probe.at >= 0 && probe.target == target && std::abs(probe.seen.width() - actual.width()) <= 3 &&
	            std::abs(probe.seen.height() - actual.height()) <= 3;
	if (same && now - probe.at >= kRefusalStableMs) {
		probe = {};
		return Refusal::Learn;
	}
	if (!same) probe = RefusalProbe {target, actual.size(), now};
	return Refusal::Wait;
}

// Tiles whose minimum size no split satisfies: which one floats (centred) so the rest fit. Never
// a window that already fitted its tile: the newest unfit window that never fitted, else the
// newest tiled window that never fitted (the newcomer that took the space), else none (the layout
// stays as it is rather than float an established window).
inline WinId pickUnfitToFloat(const QList<Placement>& pl, const QList<WinId>& order, const QSet<WinId>& fitted) {
	auto newer = [&](WinId a, WinId b) { return !b || order.indexOf(a) > order.indexOf(b); };
	WinId pick = 0;
	bool anyUnfit = false;
	for (const auto& p: pl) {
		if (!p.tiled || !p.unfit) continue;
		anyUnfit = true;
		if (!fitted.contains(p.id) && newer(p.id, pick)) pick = p.id;
	}
	if (pick || !anyUnfit) return pick;
	for (const auto& p: pl)
		if (p.tiled && p.fullscreen < 0 && !fitted.contains(p.id) && newer(p.id, pick)) pick = p.id;
	return pick;
}

// ---- untiled Z-order above tiled windows --------------------------------------------------------
// Given top-to-bottom Z-order `zOrder`, returns every tiled window currently sitting above the
// lowest visible untiled window on the active workspace, and sets `*lowestUntiledOut` to that
// anchor so the caller can place those tiles immediately behind it without stealing focus.
inline QList<WinId> tilesAboveLowestUntiled(const QList<WinId>& zOrder, const QSet<WinId>& tiled, const QSet<WinId>& untiled,
                                            WinId* lowestUntiledOut) {
	if (lowestUntiledOut) *lowestUntiledOut = 0;
	if (tiled.isEmpty() || untiled.isEmpty()) return {};
	int remaining = 0;
	for (WinId w: zOrder)
		if (untiled.contains(w)) ++remaining;
	if (remaining == 0) return {};
	WinId lowest = 0;
	QList<WinId> above;
	for (WinId w: zOrder) {
		if (untiled.contains(w)) {
			lowest = w;
			if (--remaining <= 0) break;
		} else if (remaining > 0 && tiled.contains(w)) {
			above.append(w);
		}
	}
	if (lowestUntiledOut) *lowestUntiledOut = lowest;
	return lowest ? above : QList<WinId> {};
}

// ---- focus follows mouse ------------------------------------------------------------------------
inline bool followMouseEnabled(int mode) { return mode == 1 || mode == 2; }

// Whether an unmanaged foreground window should suppress focus-follows-mouse when the pointer
// moves onto a managed window. Only transient shell flyouts/menus/switchers, borderless full-screen
// apps, or popups owned by the hovered window itself block hover focus; ordinary unmanaged apps
// (Studio, elevated admin windows, desktop staging/taskbar islands) never trap focus.
inline bool foregroundBlocksHover(const QString& winClass, const QString& appClass, quint32 style, bool maximized, bool coversMonitor,
                                  bool ownedByHoveredWindow) {
	if (ownedByHoveredWindow) return true;
	constexpr quint32 kCaptionBits = 0x00C00000u;
	if (coversMonitor && !(style & kCaptionBits) && !maximized) return true;
	auto cls = winClass.trimmed();
	if (cls == "#32768" || cls == "MultitaskingViewFrame" || cls == "TaskSwitcherWnd" || cls == "TaskSwitcherOverlayWnd") return true;
	auto app = appClass.trimmed().toLower();
	static const QStringList flyoutApps {"startmenuexperiencehost", "searchhost", "searchapp", "shellexperiencehost",
	                                     "lockapp", "screenclippinghost", "credentialuibroker", "consent"};
	return flyoutApps.contains(app);
}

// What the pointer rests on and what has the foreground, as checkHover() sees it.
struct HoverInput {
	bool buttonsHeld = false;
	bool dragOrMoveSize = false;
	bool nothingUnder = false;
	bool ownUnder = false;          // a QmlHost window (bar, popup) is under the pointer
	bool underIsForeground = false; // already focused
	bool underManaged = true;       // managed, in the tiling engine
	bool underMinimized = false;
	bool underNeedsHelper = false;  // elevated window and the helper is not connected
	bool underOtherWorkspace = false;
	bool ownForeground = false;     // the shell's launcher / popup / lock is in front
	bool foregroundMenuMode = false;
	bool foregroundUnmanaged = false; // unmanaged and not the desktop / taskbar
	bool foregroundFullscreen = false; // managed and full screen (mode 0)
	int quns = 0;                   // SHQueryUserNotificationState (0 = unknown)
	bool gameMode = false;          // host game mode (a full-screen app is in front)
};

// nullptr = focus the window under the pointer, else why not. QUNS_BUSY (2) is deliberately not
// a reason: the shell's own full-screen topmost layer windows (caelestia's drawers on every
// monitor) make Windows report "busy" all the time, which kept focus-follows-mouse off for good.
// Full-screen apps are covered by game mode, the managed full-screen check and QUNS_RUNNING_D3D.
inline const char* hoverSkipReason(const HoverInput& in) {
	if (in.dragOrMoveSize) return "a drag / move-size is running";
	if (in.buttonsHeld) return "a mouse button is held";
	if (in.nothingUnder) return "no window under the pointer";
	if (in.ownUnder) return "the shell's own window is under the pointer";
	if (in.underIsForeground) return "already focused";
	if (!in.underManaged) return "the window under the pointer is not tiled";
	if (in.underMinimized) return "the window under the pointer is minimized";
	if (in.underNeedsHelper) return "elevated window and no elevated helper";
	if (in.underOtherWorkspace) return "the window is on another workspace";
	if (in.ownForeground) return "the shell's launcher / popup / lock is in front";
	if (in.foregroundMenuMode) return "the foreground window has a menu open or is being moved";
	if (in.foregroundUnmanaged) return "an untiled window (dialog, popup, Start) has the focus";
	if (in.foregroundFullscreen) return "a full-screen window has the focus";
	if (in.gameMode) return "game mode (a full-screen app is in front)";
	if (in.quns == 3 /* QUNS_RUNNING_D3D_FULL_SCREEN */ || in.quns == 4 /* QUNS_PRESENTATION_MODE */) return "exclusive full screen / presentation mode";
	return nullptr;
}

} // namespace qmlhost::wm::policy
