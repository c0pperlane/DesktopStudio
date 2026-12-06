#include "layout.hpp"

#include <algorithm>
#include <cmath>
#include <limits>

namespace qmlhost::wm {

Insets Insets::scaled(double s) const {
	auto r = [s](int v) { return static_cast<int>(std::lround(v * s)); };
	return {r(this->left), r(this->top), r(this->right), r(this->bottom)};
}

bool parseDir(const QString& textIn, Dir* out) {
	auto t = textIn.trimmed().toLower();
	Dir d {};
	if (t == "l" || t == "left") d = Dir::Left;
	else if (t == "r" || t == "right") d = Dir::Right;
	else if (t == "u" || t == "up" || t == "t" || t == "top") d = Dir::Up;
	else if (t == "d" || t == "down" || t == "b" || t == "bottom") d = Dir::Down;
	else return false;
	if (out) *out = d;
	return true;
}

QString dirName(Dir d) {
	switch (d) {
	case Dir::Left: return "l";
	case Dir::Right: return "r";
	case Dir::Up: return "u";
	case Dir::Down: return "d";
	}
	return {};
}

namespace {

double clampRatio(double r) { return std::clamp(r, 0.1, 1.9); }

// ---- dwindle ------------------------------------------------------------------------------
class DwindleLayout final: public TileLayout {
	struct Node {
		Node* parent = nullptr;
		std::unique_ptr<Node> a, b;
		WinId w = 0;
		bool ghost = false;    // parked window: keeps its slot, takes no space
		bool splitTop = false; // children stacked top/bottom (else side by side)
		bool locked = false;   // split direction fixed (preserve_split / togglesplit)
		double ratio = 1.0;
		QRect box;
		[[nodiscard]] bool leaf() const { return !this->a; }
	};

public:
	explicit DwindleLayout(const LayoutParams& p): defaultRatio(p.defaultSplitRatio) {}

	[[nodiscard]] QString name() const override { return "dwindle"; }

	void add(WinId w, WinId focused) override {
		if (this->contains(w)) return;
		if (Node* g = this->findAny(w)) {
			// A parked window comes back to its old slot.
			g->ghost = false;
			this->lastAdded = w;
			return;
		}
		auto leaf = std::make_unique<Node>();
		leaf->w = w;
		this->seq.insert(w, ++this->counter);
		if (!this->root) {
			this->root = std::move(leaf);
			this->lastAdded = w;
			return;
		}
		// The largest tile splits along its longer side (Hyprland's split by aspect ratio), so the
		// layout stays balanced: 1 full, 2 halves, 3 half + two quarters, 4 a 2x2 grid.
		this->refreshBoxes();
		Node* target = this->largestLeaf(focused);
		if (!target) target = this->root.get(); // only parked windows: share with all of them
		// Old window first, the new one second (new windows go right / below).
		this->splitLeaf(target, std::move(leaf), false, -1);
		this->lastAdded = w;
	}

	bool replace(WinId oldW, WinId neu) override {
		Node* n = this->find(oldW);
		if (!n || this->contains(neu)) return false;
		n->w = neu;
		this->seq.insert(neu, this->seq.take(oldW));
		if (this->lastAdded == oldW) this->lastAdded = neu;
		return true;
	}

	bool insertAt(WinId w, WinId target, Dir side) override {
		if (w == target || !this->find(target)) return false;
		if (this->findAny(w)) this->remove(w);
		Node* t = this->find(target);
		if (!t) return false;
		auto leaf = std::make_unique<Node>();
		leaf->w = w;
		this->seq.insert(w, ++this->counter);
		this->refreshBoxes();
		bool first = side == Dir::Left || side == Dir::Up;
		bool top = side == Dir::Up || side == Dir::Down;
		this->splitLeaf(t, std::move(leaf), first, top ? 1 : 0);
		this->lastAdded = w;
		return true;
	}

	bool park(WinId w) override {
		Node* n = this->find(w);
		if (!n) return false;
		n->ghost = true;
		if (this->lastAdded == w) this->lastAdded = 0;
		return true;
	}

	void remove(WinId w) override {
		Node* n = this->findAny(w);
		if (!n) return;
		if (n == this->root.get()) {
			this->root.reset();
			this->lastAdded = 0;
			this->seq.remove(w);
			return;
		}
		Node* p = n->parent;
		std::unique_ptr<Node> sibling = (p->a.get() == n) ? std::move(p->b) : std::move(p->a);
		// The sibling takes the parent's place.
		Node* gp = p->parent;
		sibling->parent = gp;
		sibling->box = p->box;
		if (!gp) {
			this->root = std::move(sibling);
		} else if (gp->a.get() == p) {
			gp->a = std::move(sibling);
		} else {
			gp->b = std::move(sibling);
		}
		if (this->lastAdded == w) this->lastAdded = 0;
		this->seq.remove(w);
	}

	[[nodiscard]] bool contains(WinId w) const override { return this->find(w) != nullptr; }

	[[nodiscard]] QList<WinId> windows() const override {
		QList<WinId> out;
		collect(this->root.get(), out);
		return out;
	}

	void arrange(const QRect& area, const LayoutParams& p, QHash<WinId, QRect>& out) override {
		this->lastArea = area;
		this->lastParams = p;
		if (!this->root) return;
		this->layoutNode(this->root.get(), area, p, out);
	}

	bool swap(WinId a, WinId b) override {
		Node* na = this->find(a);
		Node* nb = this->find(b);
		if (!na || !nb || na == nb) return false;
		std::swap(na->w, nb->w);
		return true;
	}

	bool resize(WinId w, int dx, int dy, const QRect& /*area*/) override {
		Node* n = this->find(w);
		if (!n) return false;
		bool changed = false;
		auto adjust = [&](bool wantTop, int delta) {
			if (delta == 0) return;
			Node* child = n;
			for (Node* p = n->parent; p; child = p, p = p->parent) {
				if (p->splitTop != wantTop || !live(p->a.get()) || !live(p->b.get())) continue;
				int span = wantTop ? p->box.height() : p->box.width();
				if (span <= 0) return;
				// ratio/2 of the span goes to child a: growing a moves the split towards b.
				double d = 2.0 * delta / span;
				p->ratio = clampRatio(p->ratio + (p->a.get() == child ? d : -d));
				changed = true;
				return;
			}
		};
		adjust(false, dx);
		adjust(true, dy);
		return changed;
	}

	bool resizeWithMouse(WinId w, int stepX, int stepY, int corner, const QRect& /*area*/) override {
		Node* n = this->find(w);
		if (!n) return false;
		bool changed = false;
		auto adjustMouse = [&](bool wantTop, int step) {
			if (step == 0) return;
			Node* pBefore = nullptr; // divider on left/top of `w` (`w` is inside `p->b`)
			Node* pAfter = nullptr;  // divider on right/bottom of `w` (`w` is inside `p->a`)
			Node* child = n;
			for (Node* p = n->parent; p; child = p, p = p->parent) {
				if (p->splitTop != wantTop || !live(p->a.get()) || !live(p->b.get())) continue;
				if (p->a.get() == child) {
					if (!pAfter) pAfter = p;
				} else {
					if (!pBefore) pBefore = p;
				}
			}
			bool grabAfter = wantTop ? ((corner & 2) != 0) : ((corner & 1) != 0);
			Node* target = (pBefore && pAfter) ? (grabAfter ? pAfter : pBefore) : (pAfter ? pAfter : pBefore);
			if (!target) return;
			int span = wantTop ? target->box.height() : target->box.width();
			if (span <= 0) return;
			// Child `a` is always the left/top branch, so +step (right/down) always increases `target->ratio`.
			double d = 2.0 * step / span;
			target->ratio = clampRatio(target->ratio + d);
			changed = true;
		};
		adjustMouse(false, stepX);
		adjustMouse(true, stepY);
		return changed;
	}

	LayoutResult message(const QString& msgIn, const QString& arg, WinId focused) override {
		LayoutResult r;
		auto msg = msgIn.toLower();
		Node* n = this->find(focused);
		Node* p = n ? n->parent : nullptr;
		while (p && (!live(p->a.get()) || !live(p->b.get()))) p = p->parent; // the visible split
		if (msg == "togglesplit") {
			r.handled = true;
			if (!p) return r;
			p->splitTop = !p->splitTop;
			p->locked = true;
			r.changed = true;
			return r;
		}
		if (msg == "swapsplit") {
			r.handled = true;
			if (!p) return r;
			std::swap(p->a, p->b);
			r.changed = true;
			return r;
		}
		if (msg == "splitratio") {
			r.handled = true;
			if (!p) return r;
			auto t = arg.trimmed();
			bool exact = t.startsWith("exact", Qt::CaseInsensitive);
			if (exact) t = t.mid(5).trimmed();
			bool ok = false;
			auto v = t.toDouble(&ok);
			if (!ok) return r;
			p->ratio = clampRatio(exact ? v : p->ratio + v);
			r.changed = true;
			return r;
		}
		if (msg == "preselect" || msg == "movetoroot" || msg == "pseudo") {
			r.handled = true; // accepted, no visible effect here
			return r;
		}
		return r;
	}

private:
	static void collect(const Node* n, QList<WinId>& out) {
		if (!n) return;
		if (n->leaf()) {
			if (!n->ghost) out.append(n->w);
			return;
		}
		collect(n->a.get(), out);
		collect(n->b.get(), out);
	}

	// A tiled (not parked) window's leaf.
	Node* find(WinId w) const {
		Node* n = this->findAny(w);
		return n && !n->ghost ? n : nullptr;
	}
	// Including parked windows.
	Node* findAny(WinId w) const {
		if (!w) return nullptr;
		return findIn(this->root.get(), w);
	}
	static Node* findIn(Node* n, WinId w) {
		if (!n) return nullptr;
		if (n->leaf()) return n->w == w ? n : nullptr;
		if (auto* x = findIn(n->a.get(), w)) return x;
		return findIn(n->b.get(), w);
	}
	// The subtree holds at least one tiled (not parked) window.
	static bool live(const Node* n) {
		if (!n) return false;
		if (n->leaf()) return !n->ghost;
		return live(n->a.get()) || live(n->b.get());
	}
	static void leaves(Node* n, QList<Node*>& out) {
		if (!n) return;
		if (n->leaf()) {
			if (!n->ghost) out.append(n);
			return;
		}
		leaves(n->a.get(), out);
		leaves(n->b.get(), out);
	}

	// Boxes as the next arrange will give them (the last work area; a 1920x1080 one before any).
	void refreshBoxes() {
		if (!this->root) return;
		QHash<WinId, QRect> tmp;
		this->layoutNode(this->root.get(), this->lastArea.isValid() ? this->lastArea : QRect(0, 0, 1920, 1080), this->lastParams, tmp);
	}

	// The largest leaf; within 2 % of it: `focused`, else the newest window.
	Node* largestLeaf(WinId focused) {
		QList<Node*> all;
		leaves(this->root.get(), all);
		auto area = [](const Node* n) { return n->box.isValid() ? qint64(n->box.width()) * n->box.height() : 0; };
		qint64 best = 0;
		for (auto* n: all) best = std::max(best, area(n));
		qint64 tol = best / 50 + 2;
		Node* pick = nullptr;
		for (auto* n: all) {
			if (area(n) + tol < best) continue;
			if (n->w == focused && focused) return n;
			if (!pick || this->seq.value(n->w) > this->seq.value(pick->w)) pick = n;
		}
		return pick ? pick : (all.isEmpty() ? nullptr : all.last());
	}

	// `target` (a leaf) becomes a split of its window and `leaf`. lockTop: -1 = direction from
	// the box's aspect (refreshed at arrange), 0/1 = side by side / stacked, kept.
	void splitLeaf(Node* target, std::unique_ptr<Node> leaf, bool newFirst, int lockTop) {
		// `target` may also be a split (only parked windows left): it moves down as a whole.
		auto old = std::make_unique<Node>();
		old->w = target->w;
		old->ghost = target->ghost;
		old->box = target->box;
		if (target->a) {
			old->a = std::move(target->a);
			old->b = std::move(target->b);
			old->a->parent = old.get();
			old->b->parent = old.get();
			old->splitTop = target->splitTop;
			old->locked = target->locked;
			old->ratio = target->ratio;
		}
		target->w = 0;
		target->ghost = false;
		target->ratio = clampRatio(this->defaultRatio);
		if (lockTop >= 0) {
			target->splitTop = lockTop == 1;
			target->locked = true;
		} else {
			target->locked = false;
			target->splitTop = target->box.isValid() && target->box.height() * this->lastParams.splitWidthMultiplier > target->box.width();
		}
		old->parent = target;
		leaf->parent = target;
		if (newFirst) {
			target->a = std::move(leaf);
			target->b = std::move(old);
		} else {
			target->a = std::move(old);
			target->b = std::move(leaf);
		}
	}

	// Smallest box a subtree accepts: side by side adds widths, stacked adds heights. Splits whose
	// direction is still free use the current one (the aspect check above runs first).
	static QSize minOf(const Node* n, const LayoutParams& p) {
		if (!n) return {0, 0};
		if (n->leaf()) {
			auto m = n->ghost ? QSize() : p.minBoxes.value(n->w);
			return m.isValid() ? m : QSize(0, 0);
		}
		if (!live(n->a.get())) return minOf(n->b.get(), p);
		if (!live(n->b.get())) return minOf(n->a.get(), p);
		auto a = minOf(n->a.get(), p), b = minOf(n->b.get(), p);
		if (n->splitTop) return {std::max(a.width(), b.width()), a.height() + b.height()};
		return {a.width() + b.width(), std::max(a.height(), b.height())};
	}

	void layoutNode(Node* n, const QRect& box, const LayoutParams& p, QHash<WinId, QRect>& out) {
		n->box = box;
		if (n->leaf()) {
			if (!n->ghost) out.insert(n->w, box);
			return;
		}
		if (!live(n->a.get()) || !live(n->b.get())) {
			// A parked side takes no space; the split comes back with it.
			this->layoutNode(n->a.get(), box, p, out);
			this->layoutNode(n->b.get(), box, p, out);
			return;
		}
		if (!n->locked) {
			// By aspect ratio like Hyprland, with 20 % hysteresis: resizing a near-square tile
			// (a 2x2 grid quadrant column) does not flip its split back and forth.
			double h = box.height() * p.splitWidthMultiplier, w = box.width();
			if (h > w * 1.2) n->splitTop = true;
			else if (w > h * 1.2) n->splitTop = false;
			if (p.preserveSplit) n->locked = true;
		}
		if (!p.minBoxes.isEmpty()) {
			// Wide-minimum Electron apps (e.g. Discord 940 DIP = 1410 px @ 150% DPI): flip to a
			// vertical stack when side-by-side cannot fit width-wise but stacked fits height-wise
			// (and symmetrically back to side-by-side when stacked overflows height).
			auto ma = minOf(n->a.get(), p), mb = minOf(n->b.get(), p);
			if (ma.width() + mb.width() > box.width() && ma.height() + mb.height() <= box.height() &&
			    std::max(ma.width(), mb.width()) <= box.width())
			{
				n->splitTop = true;
			} else if (ma.height() + mb.height() > box.height() && ma.width() + mb.width() <= box.width() &&
			           std::max(ma.height(), mb.height()) <= box.height())
			{
				n->splitTop = false;
			}
		}
		QRect ra, rb;
		int span = n->splitTop ? box.height() : box.width();
		int first = static_cast<int>(std::lround(span * n->ratio / 2.0));
		if (!p.minBoxes.isEmpty() && span > 0) {
			// Apps with a minimum size: move the split so both sides fit (Hyprland has no minimum
			// sizes; Windows apps do). The ratio keeps the move. When both cannot fit, the ratio is
			// left alone and arrange() reports the window as unfit.
			auto ma = minOf(n->a.get(), p), mb = minOf(n->b.get(), p);
			int lo = n->splitTop ? ma.height() : ma.width();
			int hi = span - (n->splitTop ? mb.height() : mb.width());
			if (lo <= hi && (first < lo || first > hi)) {
				first = std::clamp(first, lo, hi);
				n->ratio = 2.0 * first / span;
			}
		}
		if (n->splitTop) {
			ra = QRect(box.x(), box.y(), box.width(), first);
			rb = QRect(box.x(), box.y() + first, box.width(), box.height() - first);
		} else {
			ra = QRect(box.x(), box.y(), first, box.height());
			rb = QRect(box.x() + first, box.y(), box.width() - first, box.height());
		}
		this->layoutNode(n->a.get(), ra, p, out);
		this->layoutNode(n->b.get(), rb, p, out);
	}

	std::unique_ptr<Node> root;
	WinId lastAdded = 0;
	double defaultRatio = 1.0;
	QHash<WinId, quint64> seq; // insertion order (newest wins ties)
	quint64 counter = 0;
	QRect lastArea;
	LayoutParams lastParams;
};

// ---- master -------------------------------------------------------------------------------
class MasterLayout final: public TileLayout {
public:
	explicit MasterLayout(const LayoutParams& p)
	    : mfact(p.mfact), orientation(p.orientation.toLower()), newStatus(p.newStatus.toLower()), newOnTop(p.newOnTop) {}

	[[nodiscard]] QString name() const override { return "master"; }

	void add(WinId w, WinId focused) override {
		if (this->contains(w)) return;
		this->weights.insert(w, 1.0);
		if (this->masters.isEmpty()) {
			this->masters.append(w);
			return;
		}
		auto status = this->newStatus;
		if (status == "inherit") status = this->masters.contains(focused) ? "master" : "slave";
		if (status == "master") {
			// The new window becomes the (first) master; the old one goes on top of the stack.
			auto old = this->masters.takeFirst();
			this->stack.prepend(old);
			this->masters.prepend(w);
			return;
		}
		if (this->newOnTop) this->stack.prepend(w);
		else this->stack.append(w);
	}

	void remove(WinId w) override {
		this->weights.remove(w);
		if (this->masters.removeOne(w)) {
			if (this->masters.isEmpty() && !this->stack.isEmpty()) this->masters.append(this->stack.takeFirst());
			return;
		}
		this->stack.removeOne(w);
	}

	[[nodiscard]] bool contains(WinId w) const override { return this->masters.contains(w) || this->stack.contains(w); }

	[[nodiscard]] QList<WinId> windows() const override { return this->masters + this->stack; }

	void arrange(const QRect& area, const LayoutParams& /*p*/, QHash<WinId, QRect>& out) override {
		this->lastArea = area;
		if (this->masters.isEmpty()) return;
		const auto& o = this->orientation;
		bool horizontal = o == "left" || o == "right" || o == "center";
		if (this->stack.isEmpty()) {
			split(this->masters, area, horizontal, out);
			return;
		}
		double f = std::clamp(this->mfact, 0.05, 0.95);
		if (o == "center" && this->stack.size() >= 2) {
			int mw = static_cast<int>(std::lround(area.width() * f));
			int side = (area.width() - mw) / 2;
			QRect left(area.x(), area.y(), side, area.height());
			QRect mid(area.x() + side, area.y(), mw, area.height());
			QRect right(area.x() + side + mw, area.y(), area.width() - side - mw, area.height());
			split(this->masters, mid, true, out);
			QList<WinId> l, r;
			for (qsizetype i = 0; i < this->stack.size(); i++) (i % 2 == 0 ? r : l).append(this->stack[i]);
			this->splitWeighted(r, right, true, out);
			this->splitWeighted(l, left, true, out);
			return;
		}
		QRect m, s;
		if (o == "right") {
			int mw = static_cast<int>(std::lround(area.width() * f));
			m = QRect(area.right() + 1 - mw, area.y(), mw, area.height());
			s = QRect(area.x(), area.y(), area.width() - mw, area.height());
		} else if (o == "top") {
			int mh = static_cast<int>(std::lround(area.height() * f));
			m = QRect(area.x(), area.y(), area.width(), mh);
			s = QRect(area.x(), area.y() + mh, area.width(), area.height() - mh);
		} else if (o == "bottom") {
			int mh = static_cast<int>(std::lround(area.height() * f));
			m = QRect(area.x(), area.bottom() + 1 - mh, area.width(), mh);
			s = QRect(area.x(), area.y(), area.width(), area.height() - mh);
		} else { // left, center with a single stack window
			int mw = static_cast<int>(std::lround(area.width() * f));
			m = QRect(area.x(), area.y(), mw, area.height());
			s = QRect(area.x() + mw, area.y(), area.width() - mw, area.height());
		}
		split(this->masters, m, horizontal, out);
		this->splitWeighted(this->stack, s, horizontal, out);
	}

	bool swap(WinId a, WinId b) override {
		auto* la = this->listOf(a);
		auto* lb = this->listOf(b);
		if (!la || !lb || a == b) return false;
		auto ia = la->indexOf(a);
		auto ib = lb->indexOf(b);
		(*la)[ia] = b;
		(*lb)[ib] = a;
		return true;
	}

	bool replace(WinId oldW, WinId neu) override {
		auto* l = this->listOf(oldW);
		if (!l || this->contains(neu)) return false;
		(*l)[l->indexOf(oldW)] = neu;
		this->weights.insert(neu, this->weights.take(oldW));
		return true;
	}

	bool insertAt(WinId w, WinId target, Dir side) override {
		if (w == target || !this->contains(target)) return false;
		auto weight = this->weights.value(w, 1.0);
		this->masters.removeOne(w);
		this->stack.removeOne(w);
		auto* l = this->listOf(target);
		auto i = l->indexOf(target);
		l->insert(side == Dir::Left || side == Dir::Up ? i : i + 1, w);
		this->weights.insert(w, weight);
		if (this->masters.isEmpty() && !this->stack.isEmpty()) this->masters.append(this->stack.takeFirst());
		return true;
	}

	bool resize(WinId w, int dx, int dy, const QRect& area) override {
		if (!this->contains(w)) return false;
		bool isMaster = this->masters.contains(w);
		const auto& o = this->orientation;
		bool horizontal = o == "left" || o == "right" || o == "center";
		int along = horizontal ? dx : dy;   // across the master/stack split
		int across = horizontal ? dy : dx;  // within a column
		bool changed = false;
		int span = horizontal ? area.width() : area.height();
		if (along != 0 && span > 0 && !this->stack.isEmpty()) {
			double d = static_cast<double>(along) / span;
			bool masterFirst = o == "left" || o == "top" || o == "center";
			// Growing the master grows mfact; growing a stack window shrinks it. Moving the right
			// edge of a left master (dx > 0) grows it; for a right master dx < 0 grows it.
			double sign = masterFirst ? 1.0 : -1.0;
			if (!isMaster) sign = -sign;
			this->mfact = std::clamp(this->mfact + sign * d, 0.05, 0.95);
			changed = true;
		}
		if (across != 0 && !isMaster && this->stack.size() > 1) {
			int crossSpan = horizontal ? area.height() : area.width();
			if (crossSpan > 0) {
				double total = 0;
				for (auto s: this->stack) total += this->weights.value(s, 1.0);
				double perPx = total / crossSpan;
				auto i = this->stack.indexOf(w);
				auto other = i + 1 < this->stack.size() ? this->stack[i + 1] : this->stack[i - 1];
				double delta = across * perPx;
				double mine = this->weights.value(w, 1.0) + delta;
				double theirs = this->weights.value(other, 1.0) - delta;
				if (mine > 0.1 && theirs > 0.1) {
					this->weights[w] = mine;
					this->weights[other] = theirs;
					changed = true;
				}
			}
		}
		return changed;
	}

	bool resizeWithMouse(WinId w, int stepX, int stepY, int corner, const QRect& area) override {
		if (!this->contains(w)) return false;
		const auto& o = this->orientation;
		bool horizontal = o == "left" || o == "right" || o == "center";
		int along = horizontal ? stepX : stepY;   // screen delta across master/stack divider
		int across = horizontal ? stepY : stepX;  // screen delta within column
		bool changed = false;
		int span = horizontal ? area.width() : area.height();
		if (along != 0 && span > 0 && !this->stack.isEmpty()) {
			double d = static_cast<double>(along) / span;
			double sign = 1.0;
			if (o == "right" || o == "bottom") {
				// Stack is on left/top, master on right/bottom: moving divider right/down shrinks master.
				sign = -1.0;
			} else if (o == "center" && this->stack.size() >= 2) {
				bool grabAfter = horizontal ? ((corner & 1) != 0) : ((corner & 2) != 0);
				sign = grabAfter ? 1.0 : -1.0;
			}
			this->mfact = std::clamp(this->mfact + sign * d, 0.05, 0.95);
			changed = true;
		}
		auto* col = this->listOf(w);
		if (across != 0 && col && col->size() > 1) {
			int crossSpan = horizontal ? area.height() : area.width();
			if (crossSpan > 0) {
				double total = 0;
				for (auto s: *col) total += this->weights.value(s, 1.0);
				double perPx = total / crossSpan;
				auto i = col->indexOf(w);
				bool hasBefore = i > 0;
				bool hasAfter = i + 1 < col->size();
				bool grabAfter = horizontal ? ((corner & 2) != 0) : ((corner & 1) != 0);
				qsizetype upperIdx = (hasBefore && hasAfter) ? (grabAfter ? i : i - 1) : (hasAfter ? i : i - 1);
				WinId upper = (*col)[upperIdx];
				WinId lower = (*col)[upperIdx + 1];
				double delta = across * perPx; // +across moves divider down/right, growing `upper`
				double wUpper = this->weights.value(upper, 1.0) + delta;
				double wLower = this->weights.value(lower, 1.0) - delta;
				if (wUpper > 0.1 && wLower > 0.1) {
					this->weights[upper] = wUpper;
					this->weights[lower] = wLower;
					changed = true;
				}
			}
		}
		return changed;
	}

	LayoutResult message(const QString& msgIn, const QString& argIn, WinId focused) override {
		LayoutResult r;
		auto msg = msgIn.toLower();
		auto arg = argIn.trimmed().toLower();
		auto all = this->windows();
		if (msg == "swapwithmaster") {
			r.handled = true;
			if (this->masters.isEmpty() || !this->contains(focused)) return r;
			auto master = this->masters.first();
			// focus: "master" = the window now in the master slot, "child" = the one now in the
			// stack, "auto" (default) = the window that was focused.
			if (focused == master) {
				if (this->stack.isEmpty()) return r;
				auto child = this->stack.first();
				r.changed = this->swap(master, child);
				r.focus = arg == "master" ? child : focused;
				return r;
			}
			r.changed = this->swap(master, focused);
			r.focus = arg == "child" ? master : focused;
			return r;
		}
		if (msg == "focusmaster") {
			r.handled = true;
			if (this->masters.isEmpty()) return r;
			auto master = this->masters.first();
			if (focused == master && arg == "auto" && !this->stack.isEmpty()) r.focus = this->stack.first();
			else r.focus = master;
			return r;
		}
		if (msg == "cyclenext" || msg == "cycleprev") {
			r.handled = true;
			if (all.isEmpty()) return r;
			auto i = all.indexOf(focused);
			auto n = static_cast<int>(all.size());
			i = i < 0 ? 0 : (msg == "cyclenext" ? (i + 1) % n : (i - 1 + n) % n);
			r.focus = all[i];
			return r;
		}
		if (msg == "swapnext" || msg == "swapprev") {
			r.handled = true;
			auto i = all.indexOf(focused);
			if (i < 0 || all.size() < 2) return r;
			auto n = static_cast<int>(all.size());
			auto j = msg == "swapnext" ? (i + 1) % n : (i - 1 + n) % n;
			r.changed = this->swap(focused, all[j]);
			r.focus = focused;
			return r;
		}
		if (msg == "addmaster") {
			r.handled = true;
			if (this->stack.isEmpty()) return r;
			WinId w = this->stack.contains(focused) ? focused : this->stack.first();
			this->stack.removeOne(w);
			this->masters.append(w);
			r.changed = true;
			return r;
		}
		if (msg == "removemaster") {
			r.handled = true;
			if (this->masters.size() < 2) return r;
			WinId w = this->masters.contains(focused) ? focused : this->masters.last();
			this->masters.removeOne(w);
			this->stack.prepend(w);
			r.changed = true;
			return r;
		}
		if (msg.startsWith("orientation")) {
			r.handled = true;
			static const QStringList order {"left", "top", "right", "bottom", "center"};
			auto o = msg.mid(11);
			auto cur = order.indexOf(this->orientation);
			if (o == "next") o = order[(cur + 1) % order.size()];
			else if (o == "prev") o = order[(cur - 1 + order.size()) % order.size()];
			else if (o == "cycle") o = order[(cur + 1) % order.size()];
			if (!order.contains(o)) return r;
			r.changed = o != this->orientation;
			this->orientation = o;
			return r;
		}
		if (msg == "mfact") {
			r.handled = true;
			auto t = arg;
			bool exact = t.startsWith("exact");
			if (exact) t = t.mid(5).trimmed();
			bool ok = false;
			auto v = t.toDouble(&ok);
			if (!ok) return r;
			this->mfact = std::clamp(exact ? v : this->mfact + v, 0.05, 0.95);
			r.changed = true;
			return r;
		}
		return r;
	}

private:
	QList<WinId>* listOf(WinId w) {
		if (this->masters.contains(w)) return &this->masters;
		if (this->stack.contains(w)) return &this->stack;
		return nullptr;
	}

	// Even split; `horizontalLayout` = columns side by side => windows stack vertically inside.
	static void split(const QList<WinId>& ws, const QRect& r, bool horizontalLayout, QHash<WinId, QRect>& out) {
		if (ws.isEmpty()) return;
		auto n = static_cast<int>(ws.size());
		for (int i = 0; i < n; i++) {
			if (horizontalLayout) {
				int y0 = r.y() + r.height() * i / n;
				int y1 = r.y() + r.height() * (i + 1) / n;
				out.insert(ws[i], QRect(r.x(), y0, r.width(), y1 - y0));
			} else {
				int x0 = r.x() + r.width() * i / n;
				int x1 = r.x() + r.width() * (i + 1) / n;
				out.insert(ws[i], QRect(x0, r.y(), x1 - x0, r.height()));
			}
		}
	}

	void splitWeighted(const QList<WinId>& ws, const QRect& r, bool horizontalLayout, QHash<WinId, QRect>& out) const {
		if (ws.isEmpty()) return;
		double total = 0;
		for (auto w: ws) total += this->weights.value(w, 1.0);
		double acc = 0;
		int span = horizontalLayout ? r.height() : r.width();
		for (qsizetype i = 0; i < ws.size(); i++) {
			int s0 = static_cast<int>(std::lround(span * acc / total));
			acc += this->weights.value(ws[i], 1.0);
			int s1 = i + 1 == ws.size() ? span : static_cast<int>(std::lround(span * acc / total));
			if (horizontalLayout) out.insert(ws[i], QRect(r.x(), r.y() + s0, r.width(), s1 - s0));
			else out.insert(ws[i], QRect(r.x() + s0, r.y(), s1 - s0, r.height()));
		}
	}

	QList<WinId> masters;
	QList<WinId> stack;
	QHash<WinId, double> weights;
	double mfact = 0.55;
	QString orientation;
	QString newStatus;
	bool newOnTop = false;
	QRect lastArea;
};

} // namespace

std::unique_ptr<TileLayout> makeLayout(const QString& name, const LayoutParams& p) {
	if (name.compare("master", Qt::CaseInsensitive) == 0) return std::make_unique<MasterLayout>(p);
	return std::make_unique<DwindleLayout>(p);
}

// ---- neighbours ---------------------------------------------------------------------------
WinId neighbour(WinId from, Dir d, const QList<Placement>& candidates) {
	QRect src;
	bool found = false;
	for (const auto& c: candidates) {
		if (c.id == from) {
			src = c.rect;
			found = true;
		}
	}
	if (!found) return 0;
	const int tol = 4;
	WinId best = 0;
	long long bestDist = std::numeric_limits<long long>::max();
	long long bestOverlap = -1;
	for (const auto& c: candidates) {
		if (c.id == from || !c.rect.isValid()) continue;
		const auto& r = c.rect;
		long long dist = 0;
		long long overlap = 0;
		switch (d) {
		case Dir::Left:
			if (r.x() + r.width() > src.x() + tol || r.center().x() >= src.center().x()) continue;
			dist = src.x() - (r.x() + r.width());
			overlap = std::min(src.bottom(), r.bottom()) - std::max(src.top(), r.top());
			break;
		case Dir::Right:
			if (r.x() < src.x() + src.width() - tol || r.center().x() <= src.center().x()) continue;
			dist = r.x() - (src.x() + src.width());
			overlap = std::min(src.bottom(), r.bottom()) - std::max(src.top(), r.top());
			break;
		case Dir::Up:
			if (r.y() + r.height() > src.y() + tol || r.center().y() >= src.center().y()) continue;
			dist = src.y() - (r.y() + r.height());
			overlap = std::min(src.right(), r.right()) - std::max(src.left(), r.left());
			break;
		case Dir::Down:
			if (r.y() < src.y() + src.height() - tol || r.center().y() <= src.center().y()) continue;
			dist = r.y() - (src.y() + src.height());
			overlap = std::min(src.right(), r.right()) - std::max(src.left(), r.left());
			break;
		}
		dist = std::max(0LL, dist);
		// Without perpendicular overlap the window is only a fallback (diagonal).
		if (overlap <= 0) dist += 100000 - overlap;
		if (dist < bestDist || (dist == bestDist && overlap > bestOverlap)) {
			best = c.id;
			bestDist = dist;
			bestOverlap = overlap;
		}
	}
	return best;
}

bool dropZone(const QRect& target, const QPoint& p, Dir* side) {
	if (!target.isValid()) return false;
	double nx = std::clamp(double(p.x() - target.x()) / target.width(), 0.0, 1.0);
	double ny = std::clamp(double(p.y() - target.y()) / target.height(), 0.0, 1.0);
	// Distance to each edge as a fraction of the tile; the nearest edge wins.
	struct E {
		double d;
		Dir dir;
	} edges[] {{nx, Dir::Left}, {1 - nx, Dir::Right}, {ny, Dir::Up}, {1 - ny, Dir::Down}};
	auto best = edges[0];
	for (const auto& e: edges)
		if (e.d < best.d) best = e;
	// The middle 40 % of the tile swaps.
	if (best.d > 0.3) return false;
	if (side) *side = best.dir;
	return true;
}

// ---- engine -------------------------------------------------------------------------------
TilingEngine::Ws& TilingEngine::ws(const WsKey& key) {
	auto it = this->spaces.find(key);
	if (it == this->spaces.end()) {
		Ws w;
		auto name = this->workspaceLayout.value(key.workspace, this->params.layout);
		w.layout = makeLayout(name, this->params);
		it = this->spaces.insert(key, w);
	}
	return it.value();
}

TileLayout* TilingEngine::layout(const WsKey& key) { return this->ws(key).layout.get(); }

QString TilingEngine::layoutName(const WsKey& key) const {
	auto it = this->spaces.constFind(key);
	if (it != this->spaces.constEnd() && it->layout) return it->layout->name();
	return this->workspaceLayout.value(key.workspace, this->params.layout);
}

void TilingEngine::addWindow(WinId w, const WsKey& key, bool floating, const QRect& rect, WinId focused) {
	if (this->states.contains(w)) {
		this->moveWindow(w, key, focused);
		return;
	}
	WindowState s;
	if (this->parked.contains(w)) {
		// Back from another desktop / minimized / the tray: the same slot when it returns to the
		// same workspace and monitor as a tile; else the old slot goes.
		auto pk = this->parked.take(w);
		if (pk.key != key || floating) this->ws(pk.key).layout->remove(w);
		s.minSize = pk.minSize;
	}
	s.id = w;
	s.key = key;
	s.floating = floating;
	s.floatRect = rect;
	this->states.insert(w, s);
	this->creation.append(w);
	auto& space = this->ws(key);
	if (floating) space.floatingOrder.append(w);
	else {
		auto f = focused;
		const auto* fs = this->window(f);
		if (!fs || fs->key != key || fs->floating) f = 0;
		space.layout->add(w, f);
	}
}

void TilingEngine::pruneSpaceIfEmpty(const WsKey& key) {
	auto it = this->spaces.find(key);
	if (it == this->spaces.end()) return;
	if (!it->layout->windows().isEmpty() || !it->floatingOrder.isEmpty()) return;
	for (auto pk = this->parked.cbegin(); pk != this->parked.cend(); ++pk) {
		if (pk->key == key) return;
	}
	this->spaces.erase(it);
}

void TilingEngine::pruneEmptySpaces() {
	for (auto it = this->spaces.begin(); it != this->spaces.end();) {
		bool used = !it->layout->windows().isEmpty() || !it->floatingOrder.isEmpty();
		if (!used) {
			for (auto pk = this->parked.cbegin(); pk != this->parked.cend(); ++pk) {
				if (pk->key == it.key()) {
					used = true;
					break;
				}
			}
		}
		if (!used) it = this->spaces.erase(it);
		else ++it;
	}
}

void TilingEngine::pruneMissingMonitors(const QSet<QString>& activeMonitors) {
	if (activeMonitors.isEmpty()) return;
	for (auto it = this->parked.begin(); it != this->parked.end();) {
		if (!activeMonitors.contains(it->key.monitor)) {
			if (auto sp = this->spaces.find(it->key); sp != this->spaces.end()) {
				sp->layout->remove(it.key());
			}
			it = this->parked.erase(it);
		} else {
			++it;
		}
	}
	this->pruneEmptySpaces();
}

void TilingEngine::parkWindow(WinId w) {
	auto it = this->states.find(w);
	if (it == this->states.end()) return;
	auto key = it->key;
	auto& space = this->ws(key);
	bool kept = !it->floating && space.layout->park(w);
	if (!kept) space.layout->remove(w);
	space.floatingOrder.removeOne(w);
	if (kept) this->parked.insert(w, Parked {key, it->minSize});
	this->states.erase(it);
	this->creation.removeOne(w);
	if (!kept) this->pruneSpaceIfEmpty(key);
}

void TilingEngine::removeWindow(WinId w) {
	if (this->parked.contains(w)) {
		auto pk = this->parked.take(w);
		if (auto sp = this->spaces.find(pk.key); sp != this->spaces.end()) {
			sp->layout->remove(w);
			this->pruneSpaceIfEmpty(pk.key);
		}
	}
	auto it = this->states.find(w);
	if (it == this->states.end()) return;
	auto key = it->key;
	auto& space = this->ws(key);
	space.layout->remove(w);
	space.floatingOrder.removeOne(w);
	this->states.erase(it);
	this->creation.removeOne(w);
	this->pruneSpaceIfEmpty(key);
}

void TilingEngine::moveWindow(WinId w, const WsKey& key, WinId focused) {
	auto it = this->states.find(w);
	if (it == this->states.end() || it->key == key) return;
	auto oldKey = it->key;
	auto& from = this->ws(oldKey);
	from.layout->remove(w);
	from.floatingOrder.removeOne(w);
	if (oldKey.monitor != key.monitor) it->minSize = QSize();
	it->key = key;
	it->fullscreen = -1;
	auto& to = this->ws(key);
	if (it->floating) to.floatingOrder.append(w);
	else {
		auto f = focused;
		const auto* fs = this->window(f);
		if (!fs || fs->key != key || fs->floating || f == w) f = 0;
		to.layout->add(w, f);
	}
	this->pruneSpaceIfEmpty(oldKey);
}

bool TilingEngine::setFloating(WinId w, bool floating, const QRect& rect, WinId focused) {
	auto it = this->states.find(w);
	if (it == this->states.end() || it->floating == floating) return false;
	auto& space = this->ws(it->key);
	it->floating = floating;
	if (floating) {
		space.layout->remove(w);
		space.floatingOrder.append(w);
		if (rect.isValid()) it->floatRect = rect;
	} else {
		space.floatingOrder.removeOne(w);
		auto f = focused;
		const auto* fs = this->window(f);
		if (!fs || fs->key != it->key || fs->floating || f == w) f = 0;
		space.layout->add(w, f);
	}
	return true;
}

bool TilingEngine::setPseudo(WinId w, bool pseudo, const QSize& size) {
	auto it = this->states.find(w);
	if (it == this->states.end() || it->pseudo == pseudo) return false;
	it->pseudo = pseudo;
	if (size.isValid()) it->pseudoSize = size;
	return true;
}

bool TilingEngine::setFullscreen(WinId w, int mode) {
	auto it = this->states.find(w);
	if (it == this->states.end() || it->fullscreen == mode) return false;
	if (mode >= 0) {
		for (auto& s: this->states)
			if (s.key == it->key && s.id != w) s.fullscreen = -1;
	}
	it->fullscreen = mode;
	return true;
}

bool TilingEngine::setMinSize(WinId w, const QSize& size) {
	auto it = this->states.find(w);
	if (it == this->states.end() || it->minSize == size) return false;
	it->minSize = size;
	return true;
}

void TilingEngine::setFloatRect(WinId w, const QRect& rect) {
	auto it = this->states.find(w);
	if (it != this->states.end() && rect.isValid()) it->floatRect = rect;
}

const WindowState* TilingEngine::window(WinId w) const {
	auto it = this->states.constFind(w);
	return it == this->states.constEnd() ? nullptr : &it.value();
}

QList<WinId> TilingEngine::windowsOn(const WsKey& key) const {
	QList<WinId> out;
	for (auto w: this->creation)
		if (this->states.value(w).key == key) out.append(w);
	return out;
}

QList<WsKey> TilingEngine::keys() const { return this->spaces.keys(); }

void TilingEngine::setLayout(const QString& name, int workspace) {
	if (workspace == 0) this->params.layout = name;
	else this->workspaceLayout.insert(workspace, name);
	for (auto it = this->spaces.begin(); it != this->spaces.end(); ++it) {
		if (workspace != 0 && it.key().workspace != workspace) continue;
		auto wanted = workspace != 0 ? name : this->workspaceLayout.value(it.key().workspace, name);
		if (it->layout->name() == wanted.toLower()) continue;
		auto order = it->layout->windows();
		std::shared_ptr<TileLayout> fresh = makeLayout(wanted, this->params);
		WinId prev = 0;
		for (auto w: order) {
			fresh->add(w, prev);
			prev = w;
		}
		it->layout = std::move(fresh);
	}
}

QList<Placement> TilingEngine::arrange(const WsKey& key, const QRect& workArea, const QRect& monitorRect, double scale) {
	QList<Placement> out;
	auto& space = this->ws(key);
	QHash<WinId, QRect> boxes;
	auto tiles = space.layout->windows();
	auto gapsIn = this->params.gapsIn.scaled(scale);
	auto gapsOut = this->params.gapsOut.scaled(scale);
	if (tiles.size() == 1 && this->params.singleGapsOut >= 0) gapsOut = Insets::all(this->params.singleGapsOut).scaled(scale);
	auto lp = this->params;
	for (auto w: tiles) {
		const auto& s = this->states[w];
		if (!s.minSize.isValid() || s.minSize.isEmpty()) continue;
		// The box must hold the window plus the larger of the two gaps on every side.
		lp.minBoxes.insert(w, s.minSize + QSize(std::max(gapsIn.left, gapsOut.left) + std::max(gapsIn.right, gapsOut.right),
		                                        std::max(gapsIn.top, gapsOut.top) + std::max(gapsIn.bottom, gapsOut.bottom)));
	}
	space.layout->arrange(workArea, lp, boxes);
	const int edgeTol = 1;
	for (auto w: tiles) {
		const auto& s = this->states[w];
		Placement p;
		p.id = w;
		p.tiled = true;
		p.pseudo = s.pseudo;
		auto b = boxes.value(w);
		int l = std::abs(b.left() - workArea.left()) <= edgeTol ? gapsOut.left : gapsIn.left;
		int t = std::abs(b.top() - workArea.top()) <= edgeTol ? gapsOut.top : gapsIn.top;
		int r = std::abs(b.right() - workArea.right()) <= edgeTol ? gapsOut.right : gapsIn.right;
		int bt = std::abs(b.bottom() - workArea.bottom()) <= edgeTol ? gapsOut.bottom : gapsIn.bottom;
		QRect g = b.adjusted(l, t, -r, -bt);
		if (g.width() < 1 || g.height() < 1) g = QRect(b.center(), QSize(1, 1));
		if (s.pseudo && s.pseudoSize.isValid()) {
			QSize sz(std::min(s.pseudoSize.width(), g.width()), std::min(s.pseudoSize.height(), g.height()));
			g = QRect(g.x() + (g.width() - sz.width()) / 2, g.y() + (g.height() - sz.height()) / 2, sz.width(), sz.height());
		}
		p.rect = g;
		if (s.minSize.isValid() && !s.minSize.isEmpty() && s.fullscreen < 0 && !s.pseudo)
			p.unfit = g.width() + 2 < s.minSize.width() || g.height() + 2 < s.minSize.height();
		out.append(p);
	}
	for (auto w: space.floatingOrder) {
		const auto& s = this->states[w];
		Placement p;
		p.id = w;
		p.floating = true;
		p.rect = s.floatRect;
		out.append(p);
	}
	for (auto& p: out) {
		const auto& s = this->states[p.id];
		if (s.fullscreen < 0) continue;
		p.fullscreen = s.fullscreen;
		p.rect = s.fullscreen == 0 ? monitorRect : workArea;
	}
	return out;
}

bool TilingEngine::swap(WinId a, WinId b) {
	const auto* sa = this->window(a);
	const auto* sb = this->window(b);
	if (!sa || !sb || sa->floating || sb->floating) return false;
	if (sa->key == sb->key) return this->ws(sa->key).layout->swap(a, b);
	// Across monitors / workspaces: exchange the windows' places (both trees keep their shape).
	auto ka = sa->key;
	auto kb = sb->key;
	auto& la = *this->ws(ka).layout;
	auto& lb = *this->ws(kb).layout;
	la.replace(a, b);
	lb.replace(b, a);
	this->states[a].key = kb;
	this->states[b].key = ka;
	if (ka.monitor != kb.monitor) {
		this->states[a].minSize = QSize();
		this->states[b].minSize = QSize();
	}
	return true;
}

bool TilingEngine::insertAt(WinId w, WinId target, Dir side) {
	auto it = this->states.find(w);
	const auto* st = this->window(target);
	if (it == this->states.end() || !st || w == target || it->floating || st->floating) return false;
	auto key = st->key;
	auto oldKey = it->key;
	if (oldKey != key) {
		auto& from = this->ws(oldKey);
		from.layout->remove(w);
		from.floatingOrder.removeOne(w);
		if (oldKey.monitor != key.monitor) it->minSize = QSize();
		it->key = key;
		it->fullscreen = -1;
		this->pruneSpaceIfEmpty(oldKey);
	}
	return this->ws(key).layout->insertAt(w, target, side);
}

bool TilingEngine::resize(WinId w, int dx, int dy, const QRect& workArea) {
	const auto* s = this->window(w);
	if (!s) return false;
	if (s->floating) {
		auto r = s->floatRect;
		r.setWidth(std::max(80, r.width() + dx));
		r.setHeight(std::max(60, r.height() + dy));
		this->states[w].floatRect = r;
		return true;
	}
	return this->ws(s->key).layout->resize(w, dx, dy, workArea);
}

bool TilingEngine::resizeWithMouse(WinId w, int stepX, int stepY, int corner, const QRect& workArea) {
	const auto* s = this->window(w);
	if (!s) return false;
	if (s->floating) return this->resize(w, (corner & 1) ? stepX : -stepX, (corner & 2) ? stepY : -stepY, workArea);
	return this->ws(s->key).layout->resizeWithMouse(w, stepX, stepY, corner, workArea);
}

LayoutResult TilingEngine::message(WinId focused, const QString& msg, const QString& arg) {
	const auto* s = this->window(focused);
	if (!s) return {};
	return this->ws(s->key).layout->message(msg, arg, focused);
}

// ---- ASCII --------------------------------------------------------------------------------
QString asciiDiagram(const QList<Placement>& placements, const QRect& area, int cols, int rows, const QList<WinId>& labels) {
	QList<QString> grid(rows, QString(cols, '.'));
	auto label = [&](WinId w) -> QChar {
		auto i = labels.indexOf(w);
		if (i < 0) return '?';
		if (i < 9) return QChar('1' + static_cast<int>(i));
		return QChar('A' + static_cast<int>(i - 9));
	};
	auto cx = [&](int x) { return std::clamp(static_cast<int>(std::lround(double(x - area.x()) * cols / area.width())), 0, cols); };
	auto cy = [&](int y) { return std::clamp(static_cast<int>(std::lround(double(y - area.y()) * rows / area.height())), 0, rows); };
	for (const auto& p: placements) {
		int x0 = cx(p.rect.x()), x1 = cx(p.rect.x() + p.rect.width());
		int y0 = cy(p.rect.y()), y1 = cy(p.rect.y() + p.rect.height());
		if (x1 <= x0 || y1 <= y0) continue;
		auto ch = label(p.id);
		for (int y = y0; y < y1; y++) {
			for (int x = x0; x < x1; x++) {
				bool edge = y == y0 || y == y1 - 1 || x == x0 || x == x1 - 1;
				QChar c = edge ? ((y == y0 || y == y1 - 1) ? QChar('-') : QChar('|')) : QChar(' ');
				if ((y == y0 || y == y1 - 1) && (x == x0 || x == x1 - 1)) c = '+';
				grid[y][x] = c;
			}
		}
		int my = (y0 + y1 - 1) / 2;
		int mx = (x0 + x1 - 1) / 2;
		grid[my][mx] = ch;
		if (p.floating && mx + 1 < x1 - 1) grid[my][mx + 1] = '~';
	}
	return grid.join('\n');
}

} // namespace qmlhost::wm
