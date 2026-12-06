#pragma once
// Pure tiling layout engine (no Win32): Hyprland's "dwindle" and "master" layouts per
// workspace (= virtual desktop) and monitor, gaps, floating / pseudo / fullscreen state and
// directional neighbours. The Win32 side (manager.cpp) feeds it window ids and work areas and
// applies the placements; --self-test feeds it fake windows.
//
// Coordinates are physical pixels. Gaps are Hyprland logical pixels multiplied by `scale`
// (the monitor's DPI scale). A tile's rect is the window's *visible* frame (DWM extended frame
// bounds); the manager compensates for the invisible resize borders.
//
// Gaps like Hyprland: a tile side that touches the work area gets gaps_out, a side next to
// another tile gets gaps_in (so two neighbours are 2 * gaps_in apart).

#include <memory>

#include <qhash.h>
#include <qlist.h>
#include <qrect.h>
#include <qset.h>
#include <qstring.h>
#include <qstringlist.h>

namespace qmlhost::wm {

using WinId = quintptr;

struct Insets {
	int left = 0, top = 0, right = 0, bottom = 0;
	static Insets all(int v) { return {v, v, v, v}; }
	bool operator==(const Insets&) const = default;
	[[nodiscard]] Insets scaled(double s) const;
};

enum class Dir : unsigned char { Left, Right, Up, Down };
// "l"/"left"/"r"/"right"/"u"/"up"/"t"/"top"/"d"/"down"/"b"/"bottom" (case-insensitive).
bool parseDir(const QString& text, Dir* out);
QString dirName(Dir d);

struct LayoutParams {
	QString layout = QStringLiteral("dwindle"); // "dwindle" | "master"
	Insets gapsIn = Insets::all(5);
	Insets gapsOut = Insets::all(20);
	int singleGapsOut = -1; // workspace rule w[tv1]: gaps_out when only one window tiles (-1 = off)
	// dwindle
	bool preserveSplit = false;
	double defaultSplitRatio = 1.0;   // Hyprland ratio: 1.0 = even, 0.1 .. 1.9
	double splitWidthMultiplier = 1.0;
	// master
	double mfact = 0.55;
	QString orientation = QStringLiteral("left"); // left | right | top | bottom | center
	QString newStatus = QStringLiteral("slave");  // slave | master | inherit
	bool newOnTop = false;
	// Per-window minimum tile box (before gaps), filled by TilingEngine::arrange from the windows'
	// minimum sizes: dwindle moves a split so both sides fit (and keeps that ratio).
	QHash<WinId, QSize> minBoxes;
	bool operator==(const LayoutParams&) const = default;
};

struct Placement {
	WinId id = 0;
	QRect rect;
	bool tiled = false;
	bool floating = false;
	int fullscreen = -1; // -1 none, 0 full monitor, 1 maximized (work area, no gaps)
	bool pseudo = false;
	// Tiled, but the window's minimum size does not fit its tile even after moving the splits:
	// the manager floats it (centred, like Hyprland) instead of letting it overlap its neighbours.
	bool unfit = false;
};

// Result of a layout message (layoutmsg / togglesplit ...).
struct LayoutResult {
	bool handled = false;
	bool changed = false;
	WinId focus = 0; // window to focus afterwards (0 = keep)
};

// One tiling layout instance (per workspace + monitor).
class TileLayout {
public:
	virtual ~TileLayout() = default;
	[[nodiscard]] virtual QString name() const = 0;
	// Adds `w`; `focused` (may be 0) is the window it splits from / goes next to. Dwindle splits
	// the largest tile (ties: `focused`, then the newest) along its longer side, so 1..4 windows
	// give full / halves / half + quarters / 2x2.
	virtual void add(WinId w, WinId focused) = 0;
	virtual void remove(WinId w) = 0;
	// Takes `w` out of the arrangement but keeps its slot (a hidden leaf): add(w) later puts it
	// back exactly there, whatever order windows come back in. False = not supported (removed).
	virtual bool park(WinId /*w*/) { return false; }
	[[nodiscard]] virtual bool contains(WinId w) const = 0;
	// Windows in layout order (dwindle: tree order; master: masters then stack).
	[[nodiscard]] virtual QList<WinId> windows() const = 0;
	// Tile boxes before gaps.
	virtual void arrange(const QRect& area, const LayoutParams& p, QHash<WinId, QRect>& out) = 0;
	virtual bool swap(WinId a, WinId b) = 0;
	// `neu` (not in the layout) takes `old`'s place; `old` leaves.
	virtual bool replace(WinId old, WinId neu) = 0;
	// Moves `w` (in the layout or not) next to `target` on `side` (mouse drop): dwindle splits
	// the target's tile, master puts it before / after the target.
	virtual bool insertAt(WinId w, WinId target, Dir side) = 0;
	// Grow `w` by dx/dy physical pixels (negative shrinks) inside `area`.
	virtual bool resize(WinId w, int dx, int dy, const QRect& area) = 0;
	// Mouse split resize (Win+right-drag): moves `w`'s split divider in screen direction (stepX, stepY)
	// regardless of which side of an edge tile was grabbed; `corner` (bit 0 = right, bit 1 = bottom)
	// disambiguates only when `w` has split dividers on both sides along that axis.
	virtual bool resizeWithMouse(WinId w, int stepX, int stepY, int /*corner*/, const QRect& area) {
		return this->resize(w, stepX, stepY, area);
	}
	// togglesplit, swapsplit, splitratio, layoutmsg ... (`arg` is the rest of the request).
	virtual LayoutResult message(const QString& msg, const QString& arg, WinId focused) = 0;
};

std::unique_ptr<TileLayout> makeLayout(const QString& name, const LayoutParams& p);

// Directional neighbour of `from` among `candidates` (rects), like Hyprland's movefocus:
// the closest window whose rect lies in that direction, preferring perpendicular overlap.
WinId neighbour(WinId from, Dir d, const QList<Placement>& candidates);

// Where a window dropped with the mouse at `p` onto tile `target` goes: true + `side` = next to
// the target on the edge nearest to the cursor (outer band); false = the middle (swap).
bool dropZone(const QRect& target, const QPoint& p, Dir* side);

struct WsKey {
	int workspace = 0;
	QString monitor;
	bool operator==(const WsKey&) const = default;
};
inline size_t qHash(const WsKey& k, size_t seed = 0) { return ::qHash(k.monitor, seed) ^ static_cast<size_t>(k.workspace * 7919); }

struct WindowState {
	WinId id = 0;
	WsKey key;
	bool floating = false;
	bool pseudo = false;
	int fullscreen = -1;
	QRect floatRect;  // where a floating window lives (visible frame)
	QSize pseudoSize; // preferred size for pseudo tiling
	QSize minSize;    // smallest visible frame the app accepts (learned or asked); invalid = none
};

// All workspaces' layouts and the per-window state.
class TilingEngine {
public:
	LayoutParams params;
	// tiling.json "workspaces": { "2": { "layout": "master" } }
	QHash<int, QString> workspaceLayout;

	void addWindow(WinId w, const WsKey& key, bool floating, const QRect& rect, WinId focused);
	void removeWindow(WinId w);
	// The window left for a while (another virtual desktop, minimized, hidden to the tray): out of
	// the layout, its tile slot kept so addWindow() restores the same place. removeWindow() drops it.
	void parkWindow(WinId w);
	[[nodiscard]] bool isParked(WinId w) const { return this->parked.contains(w); }
	[[nodiscard]] QList<WinId> parkedWindows() const { return this->parked.keys(); }
	// The workspace + monitor whose slot a parked window keeps (false: not parked).
	bool parkedKey(WinId w, WsKey* key) const {
		auto it = this->parked.constFind(w);
		if (it == this->parked.constEnd()) return false;
		if (key) *key = it->key;
		return true;
	}
	// Moves a window to another workspace/monitor (keeps floating state).
	void moveWindow(WinId w, const WsKey& key, WinId focused);
	// Clears stale Parked monitor keys and prunes empty WsKey entries when monitors are unplugged.
	void pruneMissingMonitors(const QSet<QString>& activeMonitors);
	bool setFloating(WinId w, bool floating, const QRect& rect, WinId focused);
	bool setPseudo(WinId w, bool pseudo, const QSize& size);
	// mode -1 clears. Only one fullscreen window per workspace (the previous one is cleared).
	bool setFullscreen(WinId w, int mode);
	void setFloatRect(WinId w, const QRect& rect);
	// The window's minimum visible size; arrange() moves splits so its tile is at least that big
	// and marks it `unfit` when it cannot be. Returns true when it changed.
	bool setMinSize(WinId w, const QSize& size);

	[[nodiscard]] const WindowState* window(WinId w) const;
	[[nodiscard]] bool contains(WinId w) const { return this->states.contains(w); }
	[[nodiscard]] QList<WinId> windowsOn(const WsKey& key) const;
	[[nodiscard]] QList<WsKey> keys() const;
	TileLayout* layout(const WsKey& key);
	// Switch a workspace's layout (or every one with workspace = 0); windows keep their order.
	void setLayout(const QString& name, int workspace = 0);
	[[nodiscard]] QString layoutName(const WsKey& key) const;

	// Placements for every window on `key`: tiles (with gaps), floating rects, fullscreen.
	QList<Placement> arrange(const WsKey& key, const QRect& workArea, const QRect& monitorRect, double scale);

	bool swap(WinId a, WinId b);
	// Mouse drop of tiled `w` onto tiled `target` (any workspace / monitor): next to it on `side`.
	bool insertAt(WinId w, WinId target, Dir side);
	bool resize(WinId w, int dx, int dy, const QRect& workArea);
	bool resizeWithMouse(WinId w, int stepX, int stepY, int corner, const QRect& workArea);
	LayoutResult message(WinId focused, const QString& msg, const QString& arg);

private:
	struct Ws {
		std::shared_ptr<TileLayout> layout;
		QList<WinId> floatingOrder;
	};
	Ws& ws(const WsKey& key);
	void pruneSpaceIfEmpty(const WsKey& key);
	void pruneEmptySpaces();
	QHash<WsKey, Ws> spaces;
	QHash<WinId, WindowState> states;
	QList<WinId> creation;
	struct Parked {
		WsKey key;
		QSize minSize;
	};
	QHash<WinId, Parked> parked;
};

// ASCII diagram of placements inside `area` (cols x rows characters), windows labelled
// 1..9 / A..Z in `labels` order. Deterministic; used by the self-test and the renders.
QString asciiDiagram(const QList<Placement>& placements, const QRect& area, int cols, int rows,
                     const QList<WinId>& labels);

} // namespace qmlhost::wm
