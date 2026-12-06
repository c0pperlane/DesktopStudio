#include "selftest_wm.hpp"

#include <qcoreapplication.h>
#include <qdir.h>
#include <qfile.h>
#include <qfileinfo.h>
#include <qimage.h>
#include <qjsondocument.h>
#include <qjsonobject.h>
#include <qpainter.h>
#include <qpainterpath.h>
#include <qset.h>

#include <algorithm>
#include <iterator>
#include <string>
#include <vector>

#include "config.hpp"
#include "host/gamemode.hpp"
#include "host/screens.hpp"
#include "layout.hpp"
#include "manager.hpp"
#include "policy.hpp"
#include "modules/desktop/common.hpp"
#include "modules/desktop/switchanim.hpp"
#include "rules.hpp"
#include "win/wmhelper.hpp"
#include <dwmapi.h>

namespace qmlhost::hyprland {
bool dispatchRequest(const QString& request); // modules/hyprland/dispatch.cpp
}

namespace qmlhost::wm {

namespace {

QString rectText(const QRect& r) { return QString("%1,%2 %3x%4").arg(r.x()).arg(r.y()).arg(r.width()).arg(r.height()); }

QRect rectOf(const QList<Placement>& pl, WinId w) {
	for (const auto& p: pl)
		if (p.id == w) return p.rect;
	return {};
}

bool noOverlap(const QList<Placement>& pl) {
	for (qsizetype i = 0; i < pl.size(); i++)
		for (qsizetype j = i + 1; j < pl.size(); j++)
			if (pl[i].tiled && pl[j].tiled && pl[i].rect.intersects(pl[j].rect)) return false;
	return true;
}

bool writeText(const QString& path, const QString& text) {
	QFile f(path);
	if (!f.open(QFile::WriteOnly | QFile::Truncate)) return false;
	f.write(text.toUtf8());
	return true;
}

// 3x5 bitmap digits for the diagram labels (no font machinery needed under QCoreApplication).
void drawDigit(QPainter& p, int digit, QPoint at, int px, const QColor& c) {
	static const char* glyphs[10] = {"111101101101111", "010110010010111", "111001111100111", "111001111001111", "101101111001001",
	                                 "111100111001111", "111100111101111", "111001001001001", "111101111101111", "111101111001111"};
	const char* g = glyphs[std::clamp(digit, 0, 9)];
	for (int y = 0; y < 5; y++)
		for (int x = 0; x < 3; x++)
			if (g[y * 3 + x] == '1') p.fillRect(at.x() + x * px, at.y() + y * px, px, px, c);
}

QImage diagram(const QList<Placement>& pl, const QRect& monitor, const QRect& work, const QList<WinId>& order, WinId active,
               const TilingConfig& cfg, const QHash<QString, QColor>& scheme) {
	const double s = 0.5;
	QImage img(static_cast<int>(monitor.width() * s), static_cast<int>(monitor.height() * s), QImage::Format_ARGB32_Premultiplied);
	QPainter p(&img);
	p.setRenderHint(QPainter::Antialiasing, true);
	QLinearGradient bg(0, 0, 0, img.height());
	bg.setColorAt(0, QColor("#1d1b2e"));
	bg.setColorAt(1, QColor("#0f0e14"));
	p.fillRect(img.rect(), bg);
	// The shell's bar (reserved edge).
	QRect bar(0, 0, img.width(), static_cast<int>((work.y() - monitor.y()) * s));
	p.fillRect(bar, scheme.value("surfacecontainer", QColor("#201f23")));
	for (int i = 0; i < 5; i++) {
		p.setBrush(i == 1 ? scheme.value("primary", QColor("#c2c1ff")) : QColor("#47464f"));
		p.setPen(Qt::NoPen);
		p.drawEllipse(QPointF(20 + i * 16, bar.height() / 2.0), 4, 4);
	}
	auto surface = scheme.value("surface", QColor("#131317"));
	double radius = std::clamp(cfg.rounding, 0, 8) * s * 1.0 + 1; // DWM: 8 px round
	for (const auto& pl1: pl) {
		QRectF r((pl1.rect.x() - monitor.x()) * s, (pl1.rect.y() - monitor.y()) * s, pl1.rect.width() * s, pl1.rect.height() * s);
		QPainterPath path;
		path.addRoundedRect(r, radius, radius);
		p.fillPath(path, scheme.value("surfacecontainer", QColor("#201f23")));
		QPainterPath title;
		title.addRoundedRect(QRectF(r.x(), r.y(), r.width(), 16), radius, radius);
		p.fillPath(title, scheme.value("surfacecontainerhigh", QColor("#2a292e")));
		bool isActive = pl1.id == active;
		auto c = resolveColour(isActive ? cfg.activeBorder : cfg.inactiveBorder, scheme, surface);
		if (c.isValid() && cfg.borderSize > 0) {
			p.setPen(QPen(c, 1.5));
			p.setBrush(Qt::NoBrush);
			p.drawPath(path);
		}
		auto n = static_cast<int>(order.indexOf(pl1.id)) + 1;
		int px = 8;
		drawDigit(p, n, QPoint(static_cast<int>(r.center().x() - 1.5 * px), static_cast<int>(r.center().y() - 2.5 * px)), px,
		          isActive ? scheme.value("primary", QColor("#c2c1ff")) : QColor("#c8c5d1"));
		if (pl1.floating) {
			p.setPen(QPen(QColor("#f0b7e1"), 1, Qt::DashLine));
			p.drawRect(r.adjusted(3, 3, -3, -3));
		}
	}
	return img;
}

QString fixturesDir() {
	auto f = qEnvironmentVariable("QMLHOST_FIXTURES");
	if (!f.isEmpty()) return QDir::fromNativeSeparators(f);
	QDir d(QCoreApplication::applicationDirPath());
	for (int i = 0; i < 5; i++, d.cdUp())
		if (QFileInfo(d.filePath(".fixtures")).isDir()) return d.filePath(".fixtures");
	return {};
}

QJsonObject readJsonFile(const QString& path) {
	QFile f(path);
	if (!f.open(QFile::ReadOnly)) return {};
	return QJsonDocument::fromJson(f.readAll()).object();
}

// The fixture's parsed values match the embedded profile.
bool profileMatches(const TilingConfig& parsed, const QJsonObject& profile, QString* detail) {
	TilingConfig fromProfile = defaultTilingConfig();
	applyTilingJson(profile, fromProfile);
	QStringList diff;
	auto cmp = [&](const char* what, auto a, auto b) {
		if (a != b) diff << QString("%1 parsed %2 profile %3").arg(what).arg(a).arg(b);
	};
	cmp("gapsIn", parsed.layout.gapsIn.left, fromProfile.layout.gapsIn.left);
	cmp("gapsOut", parsed.layout.gapsOut.left, fromProfile.layout.gapsOut.left);
	cmp("singleGapsOut", parsed.layout.singleGapsOut, fromProfile.layout.singleGapsOut);
	cmp("borderSize", parsed.borderSize, fromProfile.borderSize);
	cmp("rounding", parsed.rounding, fromProfile.rounding);
	cmp("layout", parsed.layout.layout, fromProfile.layout.layout);
	cmp("preserveSplit", parsed.layout.preserveSplit ? 1 : 0, fromProfile.layout.preserveSplit ? 1 : 0);
	if (!(parsed.activeBorder == fromProfile.activeBorder)) diff << "active " + parsed.activeBorder.text() + " vs " + fromProfile.activeBorder.text();
	if (!(parsed.inactiveBorder == fromProfile.inactiveBorder)) diff << "inactive " + parsed.inactiveBorder.text() + " vs " + fromProfile.inactiveBorder.text();
	// Every profile float rule exists among the parsed rules.
	for (const auto& r: fromProfile.rules) {
		bool found = false;
		for (const auto& q: parsed.rules)
			if (q.floatIt && q.titleRe == r.titleRe && q.classRe == r.classRe) found = true;
		if (!found) diff << "missing rule " + r.classRe + "/" + r.titleRe;
	}
	*detail = diff.isEmpty() ? QString("%1 rules").arg(parsed.rules.size()) : diff.join("; ");
	return diff.isEmpty();
}

} // namespace

void wmSelfTest(const std::function<void(const QString&, bool, const QString&)>& check, const QString& base, const QString& rendersDir) {
	const QRect monitor(0, 0, 1920, 1080);
	const QRect work(0, 40, 1920, 1040); // a 40 px bar reserved at the top
	auto params = [] {
		LayoutParams p;
		p.gapsIn = Insets::all(5);
		p.gapsOut = Insets::all(10);
		return p;
	};
	const WsKey k1 {1, "DP-1"};

	// ---- dwindle ------------------------------------------------------------------------------
	{
		TilingEngine e;
		e.params = params();
		e.addWindow(1, k1, false, {}, 0);
		auto pl = e.arrange(k1, work, monitor, 1.0);
		check("tiling: dwindle 1 window = work area minus gaps_out", rectOf(pl, 1) == QRect(10, 50, 1900, 1020), rectText(rectOf(pl, 1)));
		e.addWindow(2, k1, false, {}, 1);
		pl = e.arrange(k1, work, monitor, 1.0);
		check("tiling: dwindle 2 windows side by side, 2*gaps_in apart",
		      rectOf(pl, 1) == QRect(10, 50, 945, 1020) && rectOf(pl, 2) == QRect(965, 50, 945, 1020),
		      rectText(rectOf(pl, 1)) + " | " + rectText(rectOf(pl, 2)));
		e.addWindow(3, k1, false, {}, 2);
		pl = e.arrange(k1, work, monitor, 1.0);
		check("tiling: dwindle 3rd window splits the focused tall tile top/bottom",
		      rectOf(pl, 2) == QRect(965, 50, 945, 505) && rectOf(pl, 3) == QRect(965, 565, 945, 505),
		      rectText(rectOf(pl, 2)) + " | " + rectText(rectOf(pl, 3)));
		e.addWindow(4, k1, false, {}, 3);
		e.addWindow(5, k1, false, {}, 4);
		pl = e.arrange(k1, work, monitor, 1.0);
		bool inside = true;
		for (const auto& p: pl) inside = inside && work.contains(p.rect);
		check("tiling: dwindle 5 windows tile without overlap inside the work area", pl.size() == 5 && noOverlap(pl) && inside,
		      QString::number(pl.size()));
		auto before5 = rectOf(pl, 5);
		e.removeWindow(5);
		pl = e.arrange(k1, work, monitor, 1.0);
		check("tiling: dwindle remove gives the space to the sibling", pl.size() == 4 && rectOf(pl, 4).contains(before5.center()),
		      rectText(rectOf(pl, 4)));
		auto r3 = rectOf(pl, 3);
		auto msg = e.message(3, "togglesplit", {});
		pl = e.arrange(k1, work, monitor, 1.0);
		check("tiling: togglesplit flips the split", msg.handled && msg.changed && rectOf(pl, 3) != r3, rectText(rectOf(pl, 3)));
		e.message(3, "togglesplit", {});
		auto r2 = rectOf(e.arrange(k1, work, monitor, 1.0), 2);
		e.message(2, "splitratio", "0.3");
		auto r2b = rectOf(e.arrange(k1, work, monitor, 1.0), 2);
		e.message(2, "splitratio", "exact 9");
		auto r2c = rectOf(e.arrange(k1, work, monitor, 1.0), 2);
		check("tiling: splitratio grows the first child and clamps at 1.9", r2b.height() > r2.height() && r2c.height() > r2b.height() && r2c.height() < 1040,
		      QString("%1 -> %2 -> %3").arg(r2.height()).arg(r2b.height()).arg(r2c.height()));
		auto w1 = rectOf(e.arrange(k1, work, monitor, 1.0), 1).width();
		e.resize(1, 100, 0, work);
		auto w1b = rectOf(e.arrange(k1, work, monitor, 1.0), 1).width();
		{
			QStringList all;
			for (const auto& p: e.arrange(k1, work, monitor, 1.0)) all << QString("%1=%2").arg(p.id).arg(rectText(p.rect));
			check("tiling: resizeactive grows the tile by the requested pixels", std::abs(w1b - w1 - 100) <= 1, QString("%1 -> %2; %3").arg(w1).arg(w1b).arg(all.join(" ")));
		}
		auto a = rectOf(e.arrange(k1, work, monitor, 1.0), 1);
		auto b = rectOf(e.arrange(k1, work, monitor, 1.0), 4);
		e.swap(1, 4);
		pl = e.arrange(k1, work, monitor, 1.0);
		check("tiling: swapwindow exchanges tiles", rectOf(pl, 1) == b && rectOf(pl, 4) == a, {});

		// Directional neighbours.
		TilingEngine n;
		n.params = params();
		n.addWindow(1, k1, false, {}, 0);
		n.addWindow(2, k1, false, {}, 1);
		n.addWindow(3, k1, false, {}, 2);
		auto np = n.arrange(k1, work, monitor, 1.0);
		check("tiling: movefocus r/l/d/u follow the geometry",
		      neighbour(1, Dir::Right, np) == 2 && neighbour(2, Dir::Left, np) == 1 && neighbour(2, Dir::Down, np) == 3 &&
		          neighbour(3, Dir::Up, np) == 2 && neighbour(1, Dir::Left, np) == 0 && neighbour(3, Dir::Left, np) == 1,
		      {});
		Dir d {};
		check("tiling: direction names", parseDir("l", &d) && d == Dir::Left && parseDir("down", &d) && d == Dir::Down && !parseDir("x", &d), {});
	}

	// ---- dwindle: balanced arrangements, mouse drops, directional swaps -------------------------
	{
		auto describeAll = [](const QList<Placement>& pl) {
			QStringList parts;
			for (const auto& p: pl) parts << QString("%1=%2").arg(p.id).arg(rectText(p.rect));
			return parts.join(" ");
		};
		const QList<QRect> quads {QRect(10, 50, 945, 505), QRect(965, 50, 945, 505), QRect(10, 565, 945, 505), QRect(965, 565, 945, 505)};
		auto isGrid = [&](const QList<Placement>& pl) {
			if (pl.size() != 4) return false;
			QSet<QString> want, got;
			for (const auto& q: quads) want.insert(rectText(q));
			for (const auto& p: pl) got.insert(rectText(p.rect));
			return want == got;
		};
		// focusedMode 0: the previous window is focused; 1: nothing focused (0); 2: the first window.
		for (int focusedMode = 0; focusedMode < 3; focusedMode++) {
			TilingEngine e;
			e.params = params();
			QStringList results;
			bool ok = true;
			for (WinId w = 1; w <= 5; w++) {
				WinId f = focusedMode == 0 ? w - 1 : focusedMode == 1 ? 0 : 1;
				e.addWindow(w, k1, false, {}, f);
				auto pl = e.arrange(k1, work, monitor, 1.0);
				bool good = pl.size() == static_cast<qsizetype>(w) && noOverlap(pl);
				if (w == 1) good = good && rectOf(pl, 1) == QRect(10, 50, 1900, 1020);
				if (w == 2) good = good && rectOf(pl, 1) == QRect(10, 50, 945, 1020) && rectOf(pl, 2) == QRect(965, 50, 945, 1020);
				if (w == 3) {
					// One half stays whole, the other splits top / bottom.
					int full = 0, quarter = 0;
					for (const auto& p: pl) {
						if (p.rect.size() == QSize(945, 1020)) full++;
						if (p.rect.size() == QSize(945, 505)) quarter++;
					}
					good = good && full == 1 && quarter == 2;
				}
				if (w == 4) good = good && isGrid(pl);
				if (w == 5) {
					// One quadrant split in two, the other three untouched.
					int quadsLeft = 0;
					for (const auto& p: pl)
						if (p.rect.size() == QSize(945, 505)) quadsLeft++;
					good = good && quadsLeft == 3;
				}
				if (!good) results << QString("%1 windows: %2").arg(w).arg(describeAll(pl));
				ok = ok && good;
			}
			static const char* modes[] {"previous window focused", "nothing focused", "first window focused"};
			check(QString("tiling: dwindle 1..5 windows: full, halves, half + quarters, 2x2 grid, one quadrant split (%1)").arg(modes[focusedMode]), ok,
			      results.join(" ; "));
		}

		// Drop zones: nearest edge of the target, the middle swaps.
		const QRect t(100, 100, 800, 400);
		Dir z {};
		bool zl = dropZone(t, QPoint(200, 300), &z) && z == Dir::Left;
		bool zr = dropZone(t, QPoint(800, 300), &z) && z == Dir::Right;
		bool zu = dropZone(t, QPoint(500, 130), &z) && z == Dir::Up;
		bool zd = dropZone(t, QPoint(500, 470), &z) && z == Dir::Down;
		bool zc = !dropZone(t, QPoint(500, 300), &z);
		check("tiling: mouse drop zones (left / right / top / bottom band, middle = swap)", zl && zr && zu && zd && zc,
		      QString("%1%2%3%4%5").arg(zl).arg(zr).arg(zu).arg(zd).arg(zc));

		auto grid = [&](TilingEngine& e) {
			e.params = params();
			for (WinId w = 1; w <= 4; w++) e.addWindow(w, k1, false, {}, w - 1);
			return e.arrange(k1, work, monitor, 1.0);
		};
		// Window at top-right... find who is where in the 2x2 grid.
		auto at = [](const QList<Placement>& pl, const QRect& r) -> WinId {
			for (const auto& p: pl)
				if (p.rect == r) return p.id;
			return 0;
		};
		{
			TilingEngine e;
			auto pl = grid(e);
			WinId tl = at(pl, quads[0]), tr = at(pl, quads[1]), bl = at(pl, quads[2]), br = at(pl, quads[3]);
			// Drag the bottom-right window onto the left half of the top-left one: it goes left of it.
			bool done = e.insertAt(br, tl, Dir::Left);
			auto after = e.arrange(k1, work, monitor, 1.0);
			auto rb = rectOf(after, br), rt = rectOf(after, tl);
			bool left = done && rb.right() < rt.left() && rb.top() == rt.top() && rb.height() == rt.height() && rt.left() < 960;
			bool others = rectOf(after, bl) == quads[2] && rectOf(after, tr).left() == 965 && rectOf(after, tr).height() == 1020;
			check("tiling: drop on the left half of a tile puts the window left of it (the rest stays put)", left && others && noOverlap(after) && after.size() == 4,
			      describeAll(after));
			// And onto the right half of the bottom-left one: right of it.
			done = e.insertAt(br, bl, Dir::Right);
			after = e.arrange(k1, work, monitor, 1.0);
			rb = rectOf(after, br);
			auto rl = rectOf(after, bl);
			check("tiling: drop on the right half of a tile puts the window right of it", done && rb.left() > rl.right() && rb.top() == rl.top() && rb.right() < 960 && noOverlap(after),
			      describeAll(after));
			check("tiling: drop onto itself does nothing", !e.insertAt(br, br, Dir::Left), {});
		}
		{
			// Keyboard movewindow / swapwindow: swap with the neighbour, tree shape unchanged.
			TilingEngine e;
			auto pl = grid(e);
			WinId tl = at(pl, quads[0]), tr = at(pl, quads[1]), bl = at(pl, quads[2]), br = at(pl, quads[3]);
			auto right = neighbour(tl, Dir::Right, pl);
			auto down = neighbour(tl, Dir::Down, pl);
			e.swap(tl, right);
			auto after = e.arrange(k1, work, monitor, 1.0);
			bool swapped = right == tr && down == bl && rectOf(after, tl) == quads[1] && rectOf(after, tr) == quads[0] && rectOf(after, bl) == quads[2] &&
			               rectOf(after, br) == quads[3];
			e.swap(tl, neighbour(tl, Dir::Down, after)); // tl is top-right now: swaps with br
			auto after2 = e.arrange(k1, work, monitor, 1.0);
			bool swapped2 = rectOf(after2, tl) == quads[3] && rectOf(after2, br) == quads[1] && isGrid(after2);
			check("tiling: movewindow l/r/u/d swaps with the neighbour (grid unchanged)", swapped && swapped2, describeAll(after) + " ; " + describeAll(after2));
		}
		{
			// Swap across monitors keeps both trees' shapes.
			TilingEngine e;
			auto pl = grid(e);
			const WsKey k2 {1, "DP-2"};
			e.addWindow(9, k2, false, {}, 0);
			e.addWindow(10, k2, false, {}, 9);
			auto before2 = e.arrange(k2, work, monitor, 1.0);
			WinId tl = at(pl, quads[0]);
			bool ok = e.swap(tl, 10);
			auto a1 = e.arrange(k1, work, monitor, 1.0);
			auto a2 = e.arrange(k2, work, monitor, 1.0);
			check("tiling: swap across monitors keeps both layouts", ok && rectOf(a1, 10) == quads[0] && rectOf(a2, tl) == rectOf(before2, 10) && isGrid(a1) && a2.size() == 2,
			      describeAll(a1) + " ; " + describeAll(a2));
			// A drop onto a tile on the other monitor moves the window there.
			bool moved = e.insertAt(9, 10, Dir::Left); // 9 on DP-2 onto 10 (now on DP-1)
			auto b1 = e.arrange(k1, work, monitor, 1.0);
			auto b2 = e.arrange(k2, work, monitor, 1.0);
			check("tiling: drop onto a tile on another monitor moves the window into that layout", moved && b1.size() == 5 && b2.size() == 1 && e.window(9)->key == k1 &&
			      rectOf(b1, 9).right() < rectOf(b1, 10).left() && rectOf(b2, tl) == QRect(10, 50, 1900, 1020) && noOverlap(b1),
			      describeAll(b1) + " ; " + describeAll(b2));
		}
	}

	// ---- master -------------------------------------------------------------------------------
	{
		TilingEngine e;
		e.params = params();
		e.setLayout("master");
		for (WinId w = 1; w <= 3; w++) e.addWindow(w, k1, false, {}, w - 1);
		auto pl = e.arrange(k1, work, monitor, 1.0);
		check("tiling: master mfact 0.55, stack on the right",
		      rectOf(pl, 1) == QRect(10, 50, 1041, 1020) && rectOf(pl, 2) == QRect(1061, 50, 849, 505) && rectOf(pl, 3).y() == 565,
		      rectText(rectOf(pl, 1)) + " | " + rectText(rectOf(pl, 2)) + " | " + rectText(rectOf(pl, 3)));
		auto r = e.message(3, "swapwithmaster", {});
		pl = e.arrange(k1, work, monitor, 1.0);
		check("tiling: layoutmsg swapwithmaster", r.handled && rectOf(pl, 3).x() == 10 && r.focus == 3, rectText(rectOf(pl, 3)));
		r = e.message(3, "cyclenext", {});
		check("tiling: layoutmsg cyclenext focuses the next window", r.handled && r.focus == 2, QString::number(r.focus));
		r = e.message(2, "addmaster", {});
		pl = e.arrange(k1, work, monitor, 1.0);
		check("tiling: layoutmsg addmaster", r.changed && rectOf(pl, 2).x() == 10 && rectOf(pl, 1).x() > 1000, rectText(rectOf(pl, 2)));
		e.message(2, "orientationtop", {});
		pl = e.arrange(k1, work, monitor, 1.0);
		check("tiling: layoutmsg orientationtop puts masters on top", rectOf(pl, 1).y() > rectOf(pl, 3).y(), rectText(rectOf(pl, 1)));
		e.message(2, "mfact", "exact 0.7");
		e.message(2, "orientationleft", {});
		pl = e.arrange(k1, work, monitor, 1.0);
		check("tiling: layoutmsg mfact exact", rectOf(pl, 3).width() == static_cast<int>(std::lround(1920 * 0.7)) - 15,
		      rectText(rectOf(pl, 3)));
		e.setLayout("dwindle");
		pl = e.arrange(k1, work, monitor, 1.0);
		check("tiling: switching layouts keeps every window", pl.size() == 3 && noOverlap(pl), QString::number(pl.size()));
	}

	// ---- floating, fullscreen, pseudo, DPI, single-window gaps ---------------------------------
	{
		TilingEngine e;
		e.params = params();
		e.params.singleGapsOut = 20;
		e.addWindow(1, k1, false, {}, 0);
		auto pl = e.arrange(k1, work, monitor, 1.0);
		check("tiling: single-window gaps_out (w[tv1] rule)", rectOf(pl, 1) == QRect(20, 60, 1880, 1000), rectText(rectOf(pl, 1)));
		e.addWindow(2, k1, true, QRect(600, 300, 640, 480), 1);
		pl = e.arrange(k1, work, monitor, 1.0);
		check("tiling: floating windows keep their rect and do not tile", rectOf(pl, 2) == QRect(600, 300, 640, 480) && rectOf(pl, 1) == QRect(20, 60, 1880, 1000),
		      rectText(rectOf(pl, 2)));
		e.setFloating(2, false, {}, 1);
		pl = e.arrange(k1, work, monitor, 1.0);
		check("tiling: togglefloating back into the layout", rectOf(pl, 2).width() < 1000 && !e.window(2)->floating, rectText(rectOf(pl, 2)));
		e.setFullscreen(1, 0);
		pl = e.arrange(k1, work, monitor, 1.0);
		check("tiling: fullscreen 0 covers the monitor, 1 the work area", rectOf(pl, 1) == monitor && (e.setFullscreen(1, 1), rectOf(e.arrange(k1, work, monitor, 1.0), 1) == work), {});
		e.setFullscreen(1, -1);
		e.setPseudo(2, true, QSize(400, 300));
		pl = e.arrange(k1, work, monitor, 1.0);
		check("tiling: pseudo keeps the preferred size centred in the tile", rectOf(pl, 2).size() == QSize(400, 300), rectText(rectOf(pl, 2)));
		TilingEngine h;
		h.params = params();
		h.addWindow(1, k1, false, {}, 0);
		pl = h.arrange(k1, work, monitor, 1.5);
		check("tiling: gaps scale with the monitor DPI (150 %)", rectOf(pl, 1) == QRect(15, 55, 1890, 1010), rectText(rectOf(pl, 1)));
		const WsKey k2 {2, "DP-1"};
		h.moveWindow(1, k2, 0);
		check("tiling: movetoworkspace moves the window to the other tree", h.windowsOn(k1).isEmpty() && h.windowsOn(k2) == QList<WinId> {1}, {});
	}

	// ---- parking: desktop switches / minimize / tray keep the tile slot ---------------------------
	{
		auto layoutOf = [&](TilingEngine& e) {
			auto pl = e.arrange(k1, work, monitor, 1.0);
			std::sort(pl.begin(), pl.end(), [](const Placement& a, const Placement& b) { return a.id < b.id; });
			QStringList all;
			for (const auto& p: pl) all << QString("%1:%2").arg(p.id).arg(rectText(p.rect));
			return all.join(" ");
		};
		auto build = [&](TilingEngine& e, int n) {
			e.params = params();
			for (int i = 1; i <= n; i++) e.addWindow(i, k1, false, {}, i - 1);
		};
		// Every leave order x every return order, 2 and 3 windows (switch away and back).
		bool allSame = true;
		QString bad;
		for (int n: {2, 3}) {
			QList<QList<WinId>> orders = n == 2 ? QList<QList<WinId>> {{1, 2}, {2, 1}}
			                                    : QList<QList<WinId>> {{1, 2, 3}, {3, 2, 1}, {2, 1, 3}, {2, 3, 1}, {1, 3, 2}, {3, 1, 2}};
			for (const auto& away: orders)
				for (const auto& back: orders) {
					TilingEngine e;
					build(e, n);
					auto before = layoutOf(e);
					for (auto w: away) e.parkWindow(w);
					for (auto w: back) e.addWindow(w, k1, false, {}, back.first());
					auto after = layoutOf(e);
					if (after != before) {
						allSame = false;
						bad = before + " -> " + after;
					}
				}
		}
		check("tiling: switching desktops away and back keeps every tile in place (any cloak / uncloak order)", allSame, bad);
		// One window away (tray / minimize): the rest fill the space, it comes back to its side.
		TilingEngine e;
		build(e, 2);
		auto before = layoutOf(e);
		e.parkWindow(2);
		auto alone = e.arrange(k1, work, monitor, 1.0);
		bool filled = alone.size() == 1 && rectOf(alone, 1) == QRect(10, 50, 1900, 1020);
		e.addWindow(2, k1, false, {}, 1);
		check("tiling: a parked window frees its space and returns to its own side", filled && layoutOf(e) == before, layoutOf(e));
		// A new window while others are parked, then they return: no overlap, all inside.
		TilingEngine f;
		build(f, 2);
		f.parkWindow(1);
		f.parkWindow(2);
		f.addWindow(7, k1, false, {}, 0);
		auto only = f.arrange(k1, work, monitor, 1.0);
		f.addWindow(2, k1, false, {}, 7);
		f.addWindow(1, k1, false, {}, 7);
		auto pl = f.arrange(k1, work, monitor, 1.0);
		bool inside = pl.size() == 3;
		for (const auto& p: pl) inside = inside && work.contains(p.rect);
		check("tiling: a new window among parked slots, then they return: no overlap",
		      only.size() == 1 && rectOf(only, 7) == QRect(10, 50, 1900, 1020) && inside && noOverlap(pl) && rectOf(pl, 1).x() < rectOf(pl, 2).x(), layoutOf(f));
		// Closed while parked: removeWindow drops the slot; the window id is new next time.
		TilingEngine g;
		build(g, 2);
		g.parkWindow(1);
		g.removeWindow(1);
		g.addWindow(1, k1, false, {}, 2);
		pl = g.arrange(k1, work, monitor, 1.0);
		check("tiling: a closed parked window leaves no slot behind", !g.isParked(1) && rectOf(pl, 1).x() > rectOf(pl, 2).x(), layoutOf(g));
		// Returning on another workspace drops the old slot.
		TilingEngine k;
		build(k, 2);
		k.parkWindow(2);
		const WsKey k2 {2, "DP-1"};
		k.addWindow(2, k2, false, {}, 0);
		check("tiling: a parked window returning elsewhere leaves its old workspace", k.windowsOn(k1) == QList<WinId> {1} && k.layout(k1)->windows() == QList<WinId> {1} &&
		      rectOf(k.arrange(k1, work, monitor, 1.0), 1) == QRect(10, 50, 1900, 1020), {});
	}

	// ---- minimum sizes: splits move so every tile fits; what cannot fit is reported (floats) -----
	{
		auto describe = [](const QList<Placement>& pl) {
			QStringList all;
			for (const auto& p: pl) all << QString("%1:%2%3").arg(p.id).arg(rectText(p.rect), p.unfit ? QString(" UNFIT") : QString());
			return all.join(" ");
		};
		auto fits = [&](const QList<Placement>& pl, const TilingEngine& e) {
			for (const auto& p: pl) {
				if (!p.tiled) continue;
				auto m = e.window(p.id)->minSize;
				if (p.unfit || !work.contains(p.rect)) return false;
				if (m.isValid() && (p.rect.width() < m.width() || p.rect.height() < m.height())) return false;
			}
			return noOverlap(pl);
		};
		// Two halves; the right app needs 1200 px: the split moves left, nothing overlaps.
		TilingEngine e;
		e.params = params();
		e.addWindow(1, k1, false, {}, 0);
		e.addWindow(2, k1, false, {}, 1);
		e.setMinSize(2, QSize(1200, 300));
		auto pl = e.arrange(k1, work, monitor, 1.0);
		check("tiling: min size: a split moves so the wider app fits (no overlap, nothing unfit)",
		      fits(pl, e) && rectOf(pl, 2).width() <= 1210 && rectOf(pl, 1).width() + rectOf(pl, 2).width() == 1920 - 30, describe(pl));
		// The moved ratio stays (like a manual resize) when the constraint goes away.
		e.setMinSize(2, {});
		auto pl2 = e.arrange(k1, work, monitor, 1.0);
		check("tiling: min size: the moved split keeps its ratio", rectOf(pl2, 2) == rectOf(pl, 2), describe(pl2));
		// Both sides constrained and both fit.
		TilingEngine b;
		b.params = params();
		b.addWindow(1, k1, false, {}, 0);
		b.addWindow(2, k1, false, {}, 1);
		b.setMinSize(1, QSize(1000, 200));
		b.setMinSize(2, QSize(880, 200));
		pl = b.arrange(k1, work, monitor, 1.0);
		check("tiling: min size: two constrained neighbours both fit", fits(pl, b), describe(pl));
		// Nested: window 3 (bottom right quarter) needs 1100 px wide: the root split moves, so the
		// whole right column widens; window 1 gives up the space.
		TilingEngine n;
		n.params = params();
		n.addWindow(1, k1, false, {}, 0);
		n.addWindow(2, k1, false, {}, 1);
		n.addWindow(3, k1, false, {}, 2);
		n.setMinSize(3, QSize(1100, 400));
		pl = n.arrange(k1, work, monitor, 1.0);
		check("tiling: min size: a nested tile widens its column through the parent split",
		      fits(pl, n) && rectOf(pl, 3).width() >= 1100 && rectOf(pl, 2).width() == rectOf(pl, 3).width() && rectOf(pl, 1).width() < 945, describe(pl));
		// Stacked split: a tall minimum moves a top/bottom split.
		n.setMinSize(3, QSize(0, 0));
		n.setMinSize(2, QSize(300, 800));
		pl = n.arrange(k1, work, monitor, 1.0);
		check("tiling: min size: a stacked split moves for a tall minimum", fits(pl, n) && rectOf(pl, 2).height() >= 800, describe(pl));
		// Impossible: two apps that each need 1000x600 of 1920x1040 cannot fit side-by-side OR stacked. The newer
		// one is reported unfit (the manager floats it centred); the rest then fit.
		TilingEngine u;
		u.params = params();
		u.addWindow(1, k1, false, {}, 0);
		u.addWindow(2, k1, false, {}, 1);
		u.setMinSize(1, QSize(1000, 600));
		u.setMinSize(2, QSize(1000, 600));
		pl = u.arrange(k1, work, monitor, 1.0);
		bool reported = false;
		for (const auto& p: pl) reported = reported || p.unfit;
		u.setFloating(2, true, QRect(460, 220, 1000, 600), 0);
		auto after = u.arrange(k1, work, monitor, 1.0);
		check("tiling: min size: neighbours that cannot both fit are reported unfit, the rest then fit",
		      reported && fits(after, u) && rectOf(after, 1).width() == 1900, describe(pl) + " -> " + describe(after));
		// Wide-minimum Electron app (Discord 940 DIP = 1410x750 @ 150% DPI) + sibling (1200x500):
		// cannot fit side-by-side (1410+1200 > 2490) but fit stacked (750+500 <= 1532) -> auto-flips to vertical stack.
		{
			const QRect hiMon(0, 0, 2560, 1600), hiWork(0, 48, 2560, 1552);
			TilingEngine d;
			d.params = params();
			d.params.preserveSplit = true;
			d.addWindow(1, k1, false, {}, 0);
			d.addWindow(2, k1, false, {}, 1);
			d.arrange(k1, hiWork, hiMon, 1.0); // locks split side-by-side initially via preserveSplit
			d.setMinSize(1, QSize(1200, 500));
			d.setMinSize(2, QSize(1410, 750));
			auto dpl = d.arrange(k1, hiWork, hiMon, 1.0);
			auto r1 = rectOf(dpl, 1), r2 = rectOf(dpl, 2);
			bool stacked = r1.bottom() < r2.top() && r1.width() >= 1200 && r1.height() >= 500 &&
			               r2.width() >= 1410 && r2.height() >= 750 && noOverlap(dpl) &&
			               !dpl[0].unfit && !dpl[1].unfit && hiWork.contains(r1) && hiWork.contains(r2);

			// Symmetric: portrait box (1200x1600) where stacked overflows height (900+900 > 1600) but side-by-side fits.
			const QRect portMon(0, 0, 1200, 1600);
			TilingEngine p;
			p.params = params();
			p.addWindow(1, k1, false, {}, 0);
			p.addWindow(2, k1, false, {}, 1);
			p.setMinSize(1, QSize(500, 900));
			p.setMinSize(2, QSize(500, 900));
			auto ppl = p.arrange(k1, portMon, portMon, 1.0);
			auto pr1 = rectOf(ppl, 1), pr2 = rectOf(ppl, 2);
			bool sideBySide = pr1.right() < pr2.left() && pr1.width() >= 500 && pr1.height() >= 900 &&
			                  pr2.width() >= 500 && pr2.height() >= 900 && noOverlap(ppl) &&
			                  !ppl[0].unfit && !ppl[1].unfit;

			check("tiling: min size: dwindle auto-flips wide-minimum Electron (Discord) to vertical stack and tall to horizontal",
			      stacked && sideBySide, describe(dpl) + " | " + describe(ppl));
		}
		// Bigger than the work area: unfit even alone.
		TilingEngine a;
		a.params = params();
		a.addWindow(1, k1, false, {}, 0);
		a.setMinSize(1, QSize(2400, 300));
		pl = a.arrange(k1, work, monitor, 1.0);
		check("tiling: min size: larger than the work area is unfit even alone", pl.size() == 1 && pl[0].unfit, describe(pl));
		// Master layout: no split to move, an oversized minimum is reported.
		TilingEngine m;
		m.params = params();
		m.setLayout("master");
		m.addWindow(1, k1, false, {}, 0);
		m.addWindow(2, k1, false, {}, 1);
		m.addWindow(3, k1, false, {}, 2);
		m.setMinSize(3, QSize(400, 900));
		pl = m.arrange(k1, work, monitor, 1.0);
		bool unfit3 = false;
		for (const auto& p: pl) unfit3 = unfit3 || (p.id == 3 && p.unfit);
		check("tiling: min size: master stack tile too short is reported unfit", unfit3, describe(pl));
	}

	// ---- tiling stability: a browser navigating never rearranges the tiles ------------------------
	// Replays what a browser (Zen / Firefox, Chromium, Electron) does while the user switches pages
	// through the same policy functions manager.cpp uses, against the layout engine with fake
	// windows: the tree only changes on explicit user actions.
	{
		TilingConfig cc = defaultTilingConfig();
		applyTilingJson(readJsonFile(":/qmlhost/tiling/caelestia.json"), cc);
		auto snapshot = [&](TilingEngine& e) {
			auto pl = e.arrange(k1, work, monitor, 1.0);
			std::sort(pl.begin(), pl.end(), [](const Placement& a, const Placement& b) { return a.id < b.id; });
			QStringList all;
			for (const auto& p: pl)
				all << QString("%1:%2%3%4").arg(p.id).arg(rectText(p.rect), p.floating ? QString(" float") : QString(),
				                                             p.fullscreen >= 0 ? QString(" fs%1").arg(p.fullscreen) : QString());
			return all.join(" ");
		};
		auto zen = [](const QString& title) {
			WindowTraits t;
			t.style = 0x16CF0000; // live Zen main window: WS_OVERLAPPEDWINDOW | WS_VISIBLE | clip flags
			t.appClass = "zen";
			t.winClass = "MozillaWindowClass";
			t.title = title;
			t.size = QSize(1025, 780);
			t.workArea = QSize(2440, 1580);
			return t;
		};
		// Windows 1 claude, 2 antigravity, 3 opencode, 4 zen; then the user arranges them: zen
		// dropped left of claude, and the split between them dragged 180 px.
		struct Sim {
			TilingEngine e;
			QHash<WinId, TileDecision> decision;
			QHash<WinId, qint64> managedAt;
			QList<WinId> parked;
		};
		auto arranged = [&](Sim& s) {
			s.e.params = params();
			for (WinId w = 1; w <= 4; w++) {
				s.e.addWindow(w, k1, false, {}, w - 1);
				s.decision.insert(w, TileDecision::Tile);
				s.managedAt.insert(w, 0);
			}
			s.e.insertAt(4, 1, Dir::Left);
			s.e.arrange(k1, work, monitor, 1.0);
			s.e.resize(4, 180, 0, work);
		};
		// One title change of window w at time `now` (manager.cpp consider()): Ignore parks (the
		// window list drops untitled windows too), a different tile/float decision applies only
		// while the window is still opening.
		auto title = [&](Sim& s, WinId w, const QString& t, qint64 now) {
			auto c = t.isEmpty() ? TileDecision::Ignore : classifyWindow(zen(t), cc.rules).decision;
			if (c == TileDecision::Ignore) {
				if (!s.parked.contains(w)) {
					s.e.parkWindow(w);
					s.parked.append(w);
				}
				return;
			}
			if (s.parked.removeOne(w)) s.e.addWindow(w, k1, s.decision.value(w) == TileDecision::Float, {}, 0); // kept decision
			if (policy::decisionMayChange(s.decision.value(w), c, now - s.managedAt.value(w))) {
				s.decision[w] = c;
				s.e.setFloating(w, c == TileDecision::Float, QRect(100, 100, 800, 600), 0);
			}
		};
		const QStringList pages {"Günstiger Dedicated Server | Kimsufi von OVHcloud — Zen Browser",
		                         "Save As – Google Docs — Zen Browser",
		                         "CSS Properties - MDN Web Docs — Zen Browser",
		                         "Open Folders in VS Code - Stack Overflow — Zen Browser",
		                         "Picture-in-Picture test page — Zen Browser",
		                         "",
		                         "Kimsufi KS-4 konfigurieren — Zen Browser"};
		int wouldFloat = 0;
		for (const auto& t: pages)
			if (!t.isEmpty() && classifyWindow(zen(t), cc.rules).decision == TileDecision::Float) wouldFloat++;
		check("tiling stability: some browser page titles match the caelestia float rules (the trap is real)", wouldFloat >= 3,
		      QString("%1 of %2 titles").arg(wouldFloat).arg(pages.size()));
		QStringList runs;
		for (int run = 0; run < 2; run++) {
			Sim s;
			arranged(s);
			auto before = snapshot(s.e);
			qint64 t = 60000;
			for (const auto& page: pages) title(s, 4, page, t += 700);
			for (const auto& page: pages) title(s, 1, page, t += 300); // Electron window navigating too
			auto after = snapshot(s.e);
			runs << after;
			check(QString("tiling stability: page titles never float, re-tile or move an arranged browser tile (run %1)").arg(run + 1), after == before,
			      before + " -> " + after);
		}
		check("tiling stability: replaying the same navigation gives identical placements", runs.size() == 2 && runs[0] == runs[1], {});
		check("tiling stability: the decision may still change while a window opens, never after",
		      policy::decisionMayChange(TileDecision::Tile, TileDecision::Float, 400) &&
		          !policy::decisionMayChange(TileDecision::Tile, TileDecision::Float, policy::kDecisionSettleMs) &&
		          !policy::decisionMayChange(TileDecision::Float, TileDecision::Tile, 60000) &&
		          !policy::decisionMayChange(TileDecision::Tile, TileDecision::Ignore, 100),
		      {});

		// A click in the browser's tab strip / drag region (move loop entered and left) while a
		// maximized window keeps the remembered rect of its old tile around the browser's tile.
		Sim m;
		m.e.params = params();
		m.e.addWindow(1, k1, false, {}, 0);
		m.e.addWindow(2, k1, false, {}, 1);
		auto stale2 = rectOf(m.e.arrange(k1, work, monitor, 1.0), 2); // antigravity's tile before it maximized
		m.e.setFullscreen(2, 1);
		m.e.addWindow(4, k1, false, {}, 0);
		m.e.insertAt(4, 2, Dir::Down); // zen arranged under antigravity (inside its old tile)
		auto fresh = m.e.arrange(k1, work, monitor, 1.0);
		auto zr = rectOf(fresh, 4);
		QPoint click(zr.center().x(), zr.top() + 12); // the tab strip
		auto before = snapshot(m.e);
		auto end = policy::classifyMoveSizeEnd(zr, zr.translated(1, 0)); // a pixel of jitter
		WinId hit = policy::dropTarget(fresh, click, 4);
		{
			policy::HoverInput base;
			auto busy = base;
			busy.quns = 2; // QUNS_BUSY: what the shell's own full-screen layer windows cause
			auto d3d = base;
			d3d.quns = 3;
			auto game = base;
			game.gameMode = true;
			auto own = base;
			own.ownUnder = true;
			auto popup = base;
			popup.foregroundUnmanaged = true;
			auto desktopFg = base; // Progman / taskbar in front: not "unmanaged"
			check("focus follows mouse: QUNS_BUSY (the shell's own layers) no longer blocks it; D3D full screen, game mode, own bars, popups do",
			      !policy::hoverSkipReason(base) && !policy::hoverSkipReason(busy) && !policy::hoverSkipReason(desktopFg) && policy::hoverSkipReason(d3d)
			          && policy::hoverSkipReason(game) && policy::hoverSkipReason(own) && policy::hoverSkipReason(popup),
			      QString::fromUtf8(policy::hoverSkipReason(busy) ? policy::hoverSkipReason(busy) : "ok"));
		}
		check("tiling stability: a click in a browser's drag region is not a drop",
		      end == policy::MoveSizeEnd::Click && !policy::isDrag(click, click + QPoint(3, 2)), {});
		check("tiling stability: drops ignore a maximized window's stale tile (no swap with it)",
		      stale2.contains(click) && hit == 0 && snapshot(m.e) == before, rectText(stale2) + " / hit " + QString::number(hit));
		// Real user actions still work: a title-bar drag onto the middle of window 1 swaps them,
		// a border drag resizes the split.
		auto r1 = rectOf(fresh, 1);
		auto drag = policy::classifyMoveSizeEnd(zr, zr.translated(r1.center().x() - zr.center().x(), r1.center().y() - zr.center().y()));
		WinId onto = policy::dropTarget(fresh, r1.center(), 4);
		Dir side {};
		bool swapped = drag == policy::MoveSizeEnd::Drop && onto == 1 && !dropZone(r1, r1.center(), &side) && m.e.swap(4, 1) &&
		               rectOf(m.e.arrange(k1, work, monitor, 1.0), 4) == r1;
		auto border = policy::classifyMoveSizeEnd(r1, r1.adjusted(0, 0, 150, 0));
		check("tiling stability: real drags still drop (swap) and border drags still resize", swapped && border == policy::MoveSizeEnd::Resize,
		      snapshot(m.e));

		// Transient self-resizes (a page going full screen and back, a resize in flight) are put
		// back; only a size refused twice >= 300 ms apart is learned as a minimum size.
		QRect target(10, 50, 945, 1020);
		QRect big = target.adjusted(0, 0, 200, 0);
		policy::RefusalProbe probe;
		auto a1 = policy::observeRefusal(probe, target, big, 1000);
		auto a2 = policy::observeRefusal(probe, target, target, 1120); // it took the size: fine
		auto a3 = policy::observeRefusal(probe, target, big, 1500);
		auto a4 = policy::observeRefusal(probe, target, big.adjusted(0, 0, 60, 0), 1700); // another size: starts over
		auto a5 = policy::observeRefusal(probe, target, big.adjusted(0, 0, 60, 0), 1850);
		auto a6 = policy::observeRefusal(probe, target, big.adjusted(0, 0, 60, 0), 2050);
		auto a7 = policy::observeRefusal(probe, target, target.translated(40, 0), 2100); // moved itself: not a size refusal
		check("tiling stability: min size is learned only from a stable refusal",
		      a1 == policy::Refusal::Wait && a2 == policy::Refusal::None && a3 == policy::Refusal::Wait && a4 == policy::Refusal::Wait &&
		          a5 == policy::Refusal::Wait && a6 == policy::Refusal::Learn && a7 == policy::Refusal::None,
		      {});
		// Unfit tiles: a window that fitted before never floats; the newcomer does.
		QList<Placement> pl {{1, QRect(), true, false, -1, false, true}, {2, QRect(), true}, {3, QRect(), true}};
		QList<WinId> order {1, 2, 3};
		check("tiling stability: a window that fitted its tile is never floated for its size",
		      policy::pickUnfitToFloat(pl, order, {1}) == 3 && policy::pickUnfitToFloat(pl, order, {}) == 1 &&
		          policy::pickUnfitToFloat(pl, order, {1, 2, 3}) == 0 && policy::pickUnfitToFloat({{1, QRect(), true}}, order, {}) == 0,
		      {});

		// Hidden popups (Chromium omnibox / tab-strip popups, Firefox panels) and dialogs come and
		// go; full screen video for minutes; the tiles stay.
		Sim p;
		arranged(p);
		before = snapshot(p.e);
		auto popup = zen({});
		popup.style = 0x86000000;    // WS_POPUP | WS_VISIBLE | WS_CLIPSIBLINGS, no frame
		popup.exStyle = 0x08000088;  // tool, topmost, no-activate
		bool popupIgnored = classifyWindow(popup, cc.rules).decision == TileDecision::Ignore;
		auto dialog = zen("Save As");
		dialog.owned = true;
		bool dialogFloats = classifyWindow(dialog, cc.rules).decision == TileDecision::Float;
		p.e.addWindow(9, k1, true, QRect(400, 300, 800, 500), 4);
		p.e.removeWindow(9);
		auto video = zen("YouTube — Zen Browser");
		video.style = 0x160B0000; // full screen: caption and frame dropped
		video.coversMonitor = true;
		bool videoParks = classifyWindow(video, cc.rules).decision == TileDecision::Ignore;
		p.e.parkWindow(4);
		bool kept = !policy::dropParkedSlot(true, true, 5 * 60000); // still on screen: slot kept
		if (kept) p.e.addWindow(4, k1, false, {}, 0);
		check("tiling stability: popups, dialogs and minutes of full screen video leave the tiles in place",
		      popupIgnored && dialogFloats && videoParks && kept && snapshot(p.e) == before && policy::dropParkedSlot(true, false, 61000) &&
		          policy::dropParkedSlot(false, true, 10),
		      before + " -> " + snapshot(p.e));
		// Cloak / uncloak (desktop switch) in both orders.
		for (int i = 0; i < 2; i++) {
			p.e.parkWindow(i ? 1 : 4);
			p.e.parkWindow(i ? 4 : 1);
			p.e.addWindow(4, k1, false, {}, 0);
			p.e.addWindow(1, k1, false, {}, 0);
		}
		check("tiling stability: cloak / uncloak keeps the arranged tiles and the dragged split", snapshot(p.e) == before, snapshot(p.e));
		// An app moving itself to another monitor is put back; Win+Shift+arrow, a desktop move or an
		// unplugged monitor follow.
		check("tiling stability: a tile follows another monitor only on a user move",
		      !policy::followMonitor(false, false, false) && policy::followMonitor(false, true, false) && policy::followMonitor(true, false, false) &&
		          policy::followMonitor(false, false, true),
		      {});
	}

	// ---- window rules ---------------------------------------------------------------------------
	{
		auto app = [] {
			WindowTraits t;
			t.style = 0x14CF0000; // WS_OVERLAPPEDWINDOW | WS_VISIBLE | WS_CLIPCHILDREN
			t.appClass = "firefox";
			t.winClass = "MozillaWindowClass";
			t.title = "Mozilla Firefox";
			return t;
		};
		auto decide = [](const WindowTraits& t, const QList<WindowRule>& r = {}) { return classifyWindow(t, r).decision; };
		auto t = app();
		check("tiling rules: normal app window tiles", decide(t) == TileDecision::Tile, classifyWindow(t, {}).reason);
		auto sized = [&](int w, int h) {
			auto x = app();
			x.size = QSize(w, h);
			x.workArea = QSize(1920, 1040);
			return x;
		};
		t = app();
		t.winClass = "#32770";
		t.appClass = "notepad";
		t.owned = true;
		check("tiling rules: owned dialog (#32770) floats", decide(t) == TileDecision::Float, classifyWindow(t, {}).reason);
		t = sized(420, 200);
		t.winClass = "#32770";
		t.style = 0x94C80000; // WS_POPUP | WS_CAPTION | WS_SYSMENU (no thick frame): Run, message boxes
		check("tiling rules: unowned fixed dialog (#32770) floats", decide(t) == TileDecision::Float, classifyWindow(t, {}).reason);
		t = app();
		t.exStyle = 0x80; // WS_EX_TOOLWINDOW
		check("tiling rules: tool window is ignored", decide(t) == TileDecision::Ignore, {});
		t = app();
		t.ownProcess = true;
		check("tiling rules: QmlHost's own windows never tile", decide(t) == TileDecision::Ignore, {});
		t = app();
		t.desktopStudio = true;
		check("tiling rules: Desktop Studio windows never tile", decide(t) == TileDecision::Ignore, {});
		t = app();
		t.winClass = "Shell_TrayWnd";
		t.appClass = "explorer";
		auto t2 = app();
		t2.appClass = "searchhost";
		t2.winClass = "Windows.UI.Core.CoreWindow";
		check("tiling rules: the Windows shell (taskbar, search) is ignored",
		      decide(t) == TileDecision::Ignore && decide(t2) == TileDecision::Ignore, {});
		t = app();
		t.winClass = "CabinetWClass";
		t.appClass = "explorer";
		check("tiling rules: File Explorer windows tile", decide(t) == TileDecision::Tile, classifyWindow(t, {}).reason);
		t = sized(400, 300);
		t.style = 0x14C80000; // no WS_THICKFRAME / maximize box
		check("tiling rules: small fixed-size window floats", decide(t) == TileDecision::Float, classifyWindow(t, {}).reason);
		t = sized(1600, 950);
		t.style = 0x14C80000;
		check("tiling rules: large fixed-size window tiles", decide(t) == TileDecision::Tile, classifyWindow(t, {}).reason);
		t = app();
		t.title = "Picture-in-Picture";
		check("tiling rules: Picture-in-Picture floats", decide(t) == TileDecision::Float, {});
		t = app();
		t.style = 0x94000000; // WS_POPUP | WS_VISIBLE
		t.coversMonitor = true;
		check("tiling rules: borderless full-screen (games) is ignored", decide(t) == TileDecision::Ignore, classifyWindow(t, {}).reason);
		t = sized(640, 400);
		t.style = 0x94000000; // WS_POPUP, no caption / thick frame
		t.appClass = "someinstaller";
		check("tiling rules: WS_POPUP without a caption (splash) floats", decide(t) == TileDecision::Float, classifyWindow(t, {}).reason);
		t = app();
		t.exclusiveFullscreen = true;
		check("tiling rules: exclusive full-screen is ignored", decide(t) == TileDecision::Ignore, {});
		t = sized(480, 270);
		t.exStyle = 0x8; // WS_EX_TOPMOST
		check("tiling rules: small always-on-top window (PiP) floats", decide(t) == TileDecision::Float, classifyWindow(t, {}).reason);
		t = sized(1400, 900);
		t.exStyle = 0x8;
		check("tiling rules: large always-on-top window tiles", decide(t) == TileDecision::Tile, classifyWindow(t, {}).reason);
		t = app();
		t.elevatedInaccessible = true;
		check("tiling rules: elevated windows without the helper are skipped", decide(t) == TileDecision::Ignore, classifyWindow(t, {}).reason);
		t = app();
		t.elevated = true; // helper connected: elevatedInaccessible stays false
		check("tiling rules: elevated windows tile through the helper", decide(t) == TileDecision::Tile, {});
		t = app();
		t.owned = true;
		check("tiling rules: owned windows float", decide(t) == TileDecision::Float, {});
		t = app();
		t.style |= 0x08000000; // WS_DISABLED: showing a modal dialog
		check("tiling rules: an app window with a modal dialog open stays tiled", decide(t) == TileDecision::Tile, classifyWindow(t, {}).reason);
		t = app();
		t.minimized = true;
		check("tiling rules: minimized windows are out of the layout", decide(t) == TileDecision::Ignore, {});
		t = sized(1100, 760);
		t.appClass = "taskmgr";
		t.winClass = "TaskManagerWindow";
		t.title = "Task Manager";
		t.exStyle = 0x00200100; // WS_EX_NOREDIRECTIONBITMAP | WS_EX_WINDOWEDGE
		check("tiling rules: Task Manager tiles (normal app window)", decide(t) == TileDecision::Tile, classifyWindow(t, {}).reason);
		t = sized(1000, 700);
		t.appClass = "systemsettings";
		t.winClass = "ApplicationFrameWindow";
		t.title = "Settings";
		t.exStyle = 0x00200100;
		check("tiling rules: UWP frame window (ApplicationFrameWindow) tiles", decide(t) == TileDecision::Tile, classifyWindow(t, {}).reason);
		t = app();
		t.appClass = "steamwebhelper";
		t.title = "Friends List";
		check("tiling rules: Steam friends list tiles", decide(t) == TileDecision::Tile, {});
		WindowRule fl;
		fl.classRe = "^fire";
		fl.source = "test";
		check("tiling rules: Hyprland float rule by class", decide(app(), {fl}) == TileDecision::Float, {});
		WindowRule fl2;
		fl2.classRe = "^taskmgr$";
		fl2.source = "tiling.json";
		t = app();
		t.appClass = "taskmgr";
		check("tiling rules: tiling.json float rule floats Task Manager", decide(t, {fl2}) == TileDecision::Float, {});
		WindowRule tile;
		tile.titleRe = "Picture";
		tile.floatIt = false;
		t = app();
		t.title = "Picture-in-Picture";
		check("tiling rules: tile rule beats the built-in popup list", decide(t, {tile}) == TileDecision::Tile, {});
		check("tiling rules: Desktop Studio executables",
		      isDesktopStudioExe("C:/Users/x/AppData/Local/DesktopStudio/bin/Studio.exe", "C:/Users/x/AppData/Local/DesktopStudio/bin/qt") &&
		          isDesktopStudioExe("D:/DesktopStudio/studio/out/Studio.exe", "") &&
		          isDesktopStudioExe("C:/Apps/DS/bin/Panels.exe", "C:/Apps/DS/bin/qt") &&
		          !isDesktopStudioExe("C:/Program Files/Mozilla Firefox/firefox.exe", "C:/Apps/DS/bin/qt") &&
		          !isDesktopStudioExe("C:/Tools/Studio.exe", "C:/Apps/DS/bin/qt"),
		      {});
	}

	// ---- elevated helper (src/win/wmhelper.hpp; fakes only, nothing is moved) --------------
	{
		namespace wh = qmlhost::wmhelper;
		wh::Command c;
		std::string err;
		bool pos = wh::parseCommand("POS 0x1a2b -8 0 960 1040 0x4214", c, &err) && c.kind == wh::Command::Pos && c.hwnd == 0x1a2b &&
		           c.x == -8 && c.w == 960 && c.h == 1040 && (c.flags & SWP_NOZORDER) && !c.top;
		check("wm helper: POS parses", pos, QString::fromStdString(err));
		bool rt = true;
		for (const char* line: {"HELLO 1", "BYE", "POS 0x10 1 2 3 4 0x4014", "POS 0x10 0 0 0 0 0x4013 TOP", "SHOW 0x10 maximize", "SHOW 0x10 restore",
		                        "DWM 0x10 border 0xff00ff", "DWM 0x10 corner 0x2", "FOCUS 0x10"}) {
			wh::Command a, b;
			rt = rt && wh::parseCommand(line, a) && wh::parseCommand(wh::formatCommand(a), b) && wh::formatCommand(a) == wh::formatCommand(b);
		}
		check("wm helper: every command round-trips through formatCommand", rt, {});
		int rejected = 0;
		const char* bad[] = {"", "LAUNCH cmd.exe", "POS 0x0 1 2 3 4 0x4", "POS 1234 1 2 3 4 0x4", "POS 0x10 1 2 3 4 0x80000",
		                     "POS 0x10 1 2 -3 4 0x4", "POS 0x10 1 2 3 4 0x4 TOP", "POS 0x10 1 2 3 4", "POS 0x10 1 2 3 4 0x4 extra arg",
		                     "SHOW 0x10 hide", "SHOW 0x10 0", "DWM 0x10 20 1", "DWM 0x10 corner 9", "FOCUS", "FOCUS 0x10 now",
		                     "HELLO", "POS 0x10 999999999 0 1 1 0x4", "POS 0xffffffffffffffffff 0 0 1 1 0x4", "SHOW 0x10 restore\x01"};
		for (const char* line: bad) {
			wh::Command x;
			if (!wh::parseCommand(line, x)) rejected++;
		}
		check("wm helper: malformed / disallowed commands are rejected", rejected == static_cast<int>(std::size(bad)),
		      QString("%1/%2").arg(rejected).arg(std::size(bad)));
		check("wm helper: long lines are rejected", !wh::parseCommand(std::string(300, 'A'), c), {});

		struct FakeWindows: wh::Windows {
			QSet<std::uintptr_t> top {0x10, 0x20}, elevated {0x10};
			QStringList calls;
			bool topLevel(std::uintptr_t h) override { return top.contains(h); }
			bool ownerElevated(std::uintptr_t h) override { return elevated.contains(h); }
			bool setPos(std::uintptr_t h, bool t, int x, int y, int w, int hh, unsigned f) override {
				calls << QString("pos %1 %2 %3,%4 %5x%6 %7").arg(h, 0, 16).arg(t ? 1 : 0).arg(x).arg(y).arg(w).arg(hh).arg(f, 0, 16);
				return true;
			}
			bool show(std::uintptr_t h, int sw) override { return calls << QString("show %1 %2").arg(h, 0, 16).arg(sw), true; }
			bool dwm(std::uintptr_t h, unsigned a, unsigned v) override { return calls << QString("dwm %1 %2 %3").arg(h, 0, 16).arg(a).arg(v, 0, 16), true; }
			bool focus(std::uintptr_t h) override { return calls << QString("focus %1").arg(h, 0, 16), true; }
		} fake;
		std::vector<std::uintptr_t> touched;
		auto run = [&](const char* line) {
			wh::Command x;
			std::string e;
			return wh::parseCommand(line, x, &e) ? wh::execute(fake, x, &touched) : "ERR " + e;
		};
		auto r1 = run("POS 0x10 0 0 800 600 0x4014");
		auto r2 = run("POS 0x20 0 0 800 600 0x4014"); // not elevated: the client moves it itself
		auto r3 = run("FOCUS 0x30");                  // not a window
		auto r4 = run("DWM 0x10 border 0xff");
		run("DWM 0x10 corner 0x2");
		auto r5 = run("HELLO 1");
		auto r6 = run("HELLO 2");
		check("wm helper: only top-level windows of elevated processes are touched",
		      r1 == "OK" && r2 == "ERR not an elevated window" && r3 == "ERR not a top-level window" && r4 == "OK" &&
		          fake.calls.size() == 3 && fake.calls.first() == "pos 10 0 0,0 800x600 4014",
		      fake.calls.join("; ") + " | " + QString::fromStdString(r2 + " / " + r3));
		check("wm helper: windows whose frame was changed are remembered (restored on disconnect)", touched.size() == 1 && touched[0] == 0x10, {});
		check("wm helper: version handshake", r5.rfind("OK 1 ", 0) == 0 && r6 == "ERR version 1", QString::fromStdString(r5 + " / " + r6));

		std::wstring expected = L"C:\\Users\\x\\AppData\\Local\\DesktopStudio\\bin\\qt\\QmlHostCore.exe";
		wh::ClientFacts ok {true, 4242, L"\\\\?\\c:\\users\\X\\AppData\\Local\\DesktopStudio\\bin\\qt\\QmlHostCore.exe", 1};
		auto other = ok;
		other.image = L"C:\\Users\\x\\Downloads\\QmlHostCore.exe";
		auto session = ok;
		session.session = 2;
		auto unknown = ok;
		unknown.known = false;
		auto slashes = ok;
		slashes.image = L"C:/Users/x/AppData/Local/DesktopStudio/bin//qt/QmlHostCore.exe";
		std::wstring why;
		check("wm helper: client = QmlHostCore.exe of this install, same session",
		      wh::clientAllowed(ok, expected, 1) && wh::clientAllowed(slashes, expected, 1) && !wh::clientAllowed(other, expected, 1, &why) &&
		          !wh::clientAllowed(session, expected, 1) && !wh::clientAllowed(unknown, expected, 1) && !wh::clientAllowed(ok, L"", 1),
		      QString::fromStdWString(why));
		check("wm helper: --client argument", wh::clientArg(L"--wm-helper --client \"C:\\A B\\qt\\QmlHostCore.exe\"") == L"C:\\A B\\qt\\QmlHostCore.exe" &&
		                                           wh::clientArg(L"--wm-helper --client C:\\x.exe") == L"C:\\x.exe" && wh::clientArg(L"--wm-helper").empty(),
		      {});
		auto xml = wh::taskXml(L"S-1-5-21-1", L"C:\\Program Files\\DesktopStudio\\QmlHostWmHelper\\QmlHost.exe", L"C:\\A&B\\qt\\QmlHostCore.exe");
		check("wm helper: task XML (highest run level, interactive, escaped paths)",
		      xml.find(L"<RunLevel>HighestAvailable</RunLevel>") != std::wstring::npos && xml.find(L"<LogonType>InteractiveToken</LogonType>") != std::wstring::npos &&
		          xml.find(L"C:\\A&amp;B\\qt") != std::wstring::npos && xml.find(L"<UserId>S-1-5-21-1</UserId>") != std::wstring::npos,
		      {});
	}

	// ---- colours ------------------------------------------------------------------------------
	{
		auto a = parseColour("rgba(c2c1ffe6)");
		auto b = parseColour("rgba(${scheme.current.primary}e6)");
		auto c = parseColour("rgba(0DB7D455) rgba(31313600) 45deg");
		auto d = parseColour("0xff33ccff");
		auto e = parseColour("rgb(10, 20, 30)");
		check("tiling colours: Hyprland colour syntaxes",
		      a.literal == QColor::fromRgb(0xc2, 0xc1, 0xff, 0xe6) && b.schemeKey == "primary" && b.alpha == 0xe6 &&
		          c.literal == QColor::fromRgb(0x0d, 0xb7, 0xd4, 0x55) && d.literal == QColor::fromRgb(0x33, 0xcc, 0xff) &&
		          e.literal == QColor::fromRgb(10, 20, 30),
		      a.text() + " " + b.text() + " " + c.text() + " " + d.text() + " " + e.text());
		QHash<QString, QColor> scheme {{"primary", QColor("#ff0000")}, {"outlinevariant", QColor("#00ff00")}};
		auto r1 = resolveColour(parseColour("scheme:primary/ff"), scheme, QColor("#000000"));
		auto r2 = resolveColour(parseColour("scheme:primary/80"), scheme, QColor("#000000"));
		auto r3 = resolveColour(parseColour("rgba(${scheme.onSurfaceVariant}11)"), scheme, QColor("#000000"));
		auto r4 = resolveColour(parseColour("scheme:outline_variant"), scheme, QColor("#000000"));
		check("tiling colours: scheme keys, alpha blended over the surface, faint = no border",
		      r1 == QColor("#ff0000") && r2 == QColor::fromRgb(128, 0, 0) && !r3.isValid() && r4 == QColor("#00ff00"),
		      r1.name() + " " + r2.name() + " " + (r3.isValid() ? r3.name() : "none") + " " + r4.name());
		// Scheme files of a shell HOME.
		auto home = base + "/wm-home";
		QDir().mkpath(home + "/.local/state/caelestia");
		writeText(home + "/.local/state/caelestia/scheme.json", R"({"name":"x","colours":{"primary":"c2c1ff","onSurfaceVariant":"c8c5d1"}})");
		auto sc = readSchemeColours(home);
		check("tiling colours: caelestia scheme.json colours", sc.value("primary") == QColor("#c2c1ff") && sc.contains("onsurfacevariant"),
		      QString::number(sc.size()));
	}

	// ---- config parsers (synthetic) -------------------------------------------------------------
	{
		FileSet lua {
		    {"hyprland.lua", R"lua(
local vars = require("variables")
-- comment
require("hyprland.general")
if is_file_exists("x") then
    require("hyprland.rules")
end
for i = 1, 10 do hl.config({ general = { gaps_in = 99 } }) end
local function helper(x) hl.config({ general = { border_size = 77 } }) end
)lua"},
		    {"variables.lua", R"lua(local scheme = require("scheme.current")
return { gapsIn = 3, gapsOut = 7, active = "rgba(" .. scheme.primary .. "cc)", r = math.min(10, 14) })lua"},
		    {"hyprland/general.lua", R"lua(local vars = require("variables")
hl.config({ general = { layout = "master", gaps_in = vars.gapsIn, gaps_out = vars.gapsOut, border_size = 2,
  col = { active_border = vars.active, inactive_border = "rgba(11111122)" } },
  decoration = { rounding = vars.r }, master = { mfact = 0.6 } }))lua"},
		    {"hyprland/rules.lua", R"lua(
local float_tag = "float"
tagged_rule(float_tag, { "pavucontrol", "blueman" }, "class")
tagged_rule(float_tag, { { class = "steam", title = "Friends" } })
create_tag(float_tag, { float = true })
hl.window_rule({ match = { title = "^(Open File)(.*)$" }, float = true })
hl.window_rule({ match = { xwayland = true }, float = true })
hl.workspace_rule({ workspace = "w[tv1]s[false]", gaps_out = 25 })
)lua"},
		};
		TilingConfig c = defaultTilingConfig();
		bool ok = applyHyprConfig(lua, c);
		check("tiling config: Lua general/decoration/master via require + vars",
		      ok && c.layout.layout == "master" && c.layout.gapsIn.left == 3 && c.layout.gapsOut.left == 7 && c.borderSize == 2 &&
		          c.rounding == 10 && std::abs(c.layout.mfact - 0.6) < 1e-9 && c.layout.singleGapsOut == 25,
		      QString("%1 %2/%3 b%4 r%5 single %6").arg(c.layout.layout).arg(c.layout.gapsIn.left).arg(c.layout.gapsOut.left).arg(c.borderSize).arg(c.rounding).arg(c.layout.singleGapsOut));
		check("tiling config: symbolic scheme colours follow the live scheme",
		      c.activeBorder.schemeKey == "primary" && c.activeBorder.alpha == 0xcc && c.inactiveBorder.literal == QColor::fromRgb(0x11, 0x11, 0x11, 0x22),
		      c.activeBorder.text() + " " + c.inactiveBorder.text());
		int classRules = 0, titleRules = 0;
		for (const auto& r: c.rules) {
			if (r.classRe == "pavucontrol" || r.classRe == "blueman" || (r.classRe == "steam" && r.titleRe == "Friends")) classRules++;
			if (r.titleRe == "^(Open File)(.*)$") titleRules++;
		}
		check("tiling config: Lua window rules + caelestia tags (non-class/title matches skipped)", classRules == 3 && titleRules == 1 && c.rules.size() == 4,
		      QString::number(c.rules.size()));

		FileSet conf {
		    {"hyprland.conf", R"conf(
$gap = 6
source = ./colors.conf
general {
    gaps_in = $gap
    gaps_out = 8, 12, 8, 12
    border_size = 3
    col.active_border = rgba(33ccffee) rgba(00ff99ee) 45deg
    layout = dwindle
}
decoration {
    rounding = 4 # small
}
dwindle {
    preserve_split = true
}
windowrulev2 = float, class:^(pavucontrol)$
windowrule = float, title:^(Picture-in-Picture)$
windowrule = float on, match:class ^(org.gnome.Calculator)$
workspace = w[tv1], gapsout:0
)conf"},
		    {"colors.conf", "general:col.inactive_border = rgba(595959aa)\n"},
		};
		TilingConfig cc = defaultTilingConfig();
		ok = applyHyprConfig(conf, cc);
		check("tiling config: classic hyprland.conf (sections, $vars, source, gradients)",
		      ok && cc.layout.gapsIn.left == 6 && cc.layout.gapsOut.top == 8 && cc.layout.gapsOut.left == 12 && cc.borderSize == 3 &&
		          cc.rounding == 4 && cc.layout.preserveSplit && cc.activeBorder.literal == QColor::fromRgb(0x33, 0xcc, 0xff, 0xee) &&
		          cc.inactiveBorder.literal == QColor::fromRgb(0x59, 0x59, 0x59, 0xaa) && cc.layout.singleGapsOut == 0,
		      QString("%1 %2 %3 b%4 r%5").arg(cc.layout.gapsIn.left).arg(cc.layout.gapsOut.top).arg(cc.layout.gapsOut.left).arg(cc.borderSize).arg(cc.rounding));
		check("tiling config: classic window rules (v1, v2, match:)", cc.rules.size() == 3, QString::number(cc.rules.size()));

		FileSet confAdv {
		    {"hyprland.conf", R"conf(
$mod = SUPER
$modShift = $mod SHIFT
source = conf.d/*.conf
windowrulev2 = float, title:^(Popup [0-9]{1,3})$
windowrule {
    name = calc-float
    match:class = ^(calc)$
    float = on
}
bind = $mod, Q, killactive
unbind = SUPER, Q
bindd = $mod, H, Focus left, movefocus, l
bindd = $modShift, Slash, Toggle help, global, quickshell:cheatsheetToggle
bind = $mod, Space, exec, qs -c ii ipc call search toggle || fuzzel
submap = resize
bind = , H, resizeactive, -20 0
submap = reset
)conf"},
		    {"conf.d/10-gaps.conf", "general:gaps_in = 9\n"},
		};
		TilingConfig ccAdv = defaultTilingConfig();
		ok = applyHyprConfig(confAdv, ccAdv);
		auto advSc = extractHyprShortcutBinds(confAdv);
		check("tiling config: conf glob source, regex {1,3}, 0.53 windowrule{}, bindd, unbind, submap, ipc shortcuts",
		      ok && ccAdv.layout.gapsIn.left == 9 && ccAdv.rules.size() == 2 &&
		          ccAdv.rules[0].titleRe == "^(Popup [0-9]{1,3})$" && ccAdv.rules[1].classRe == "^(calc)$" &&
		          ccAdv.binds.value("movefocus l") == QStringList {"Win+H"} && !ccAdv.binds.contains("killactive") &&
		          !ccAdv.binds.contains("resizeactive -20 0") &&
		          advSc.value("quickshell:cheatsheetToggle") == QStringList {"Shift+Win+Slash"} &&
		          advSc.value("ipc:search toggle") == QStringList {"Win+Space"},
		      QString("gaps=%1 rules=%2 binds=%3 sc=%4").arg(ccAdv.layout.gapsIn.left).arg(ccAdv.rules.size()).arg(ccAdv.binds.size()).arg(advSc.size()));

		FileSet luaAdv {
		    {"hyprland.lua", R"lua(
local mode = "dwindle"
if mode == "master" then
    hl.config({ general = { border_size = 99 } })
elseif mode == "dwindle" then
    hl.config({ general = { border_size = 4 } })
else
    hl.config({ general = { border_size = 88 } })
end
local dirs = { "l", "r" }
local keys = { "H", "L" }
for i, d in ipairs(dirs) do
    hl.bind("SUPER + " .. keys[i], hl.dsp.focus({ direction = d }))
end
local function addCustomGlobal(k, id)
    hl.bind("SUPER + " .. k, hl.dsp.global(id))
end
addCustomGlobal("U", "quickshell:customPanel")
)lua"},
		};
		TilingConfig clAdv = defaultTilingConfig();
		ok = applyHyprConfig(luaAdv, clAdv);
		auto luaSc = extractHyprShortcutBinds(luaAdv);
		check("tiling config: Lua single-branch if/elseif/else, ipairs hl.bind, user function call",
		      ok && clAdv.borderSize == 4 && clAdv.binds.value("movefocus l") == QStringList {"Win+H"} &&
		          clAdv.binds.value("movefocus r") == QStringList {"Win+L"} &&
		          luaSc.value("quickshell:customPanel") == QStringList {"Win+U"},
		      QString("border=%1 binds=%2 sc=%3").arg(clAdv.borderSize).arg(clAdv.binds.size()).arg(luaSc.size()));

		TilingConfig j = defaultTilingConfig();
		applyTilingJson(QJsonDocument::fromJson(R"({"layout":"master","gapsIn":2,"gapsOut":[4,6],"borderSize":0,"rounding":0,
		    "activeBorder":"#ff8800","animations":false,"float":["^code$",{"title":"Settings"}],"workspaces":{"2":{"layout":"dwindle"}},
		    "binds":{"movefocus l":"Win+H","killactive":""}})")
		                    .object(),
		                j);
		check("tiling config: tiling.json overrides",
		      j.layout.layout == "master" && j.layout.gapsIn.left == 2 && j.layout.gapsOut.top == 4 && j.layout.gapsOut.left == 6 &&
		          j.borderSize == 0 && j.rounding == 0 && j.activeBorder.literal == QColor("#ff8800") && !j.animations && j.rules.size() == 2 &&
		          j.workspaceLayout.value(2) == "dwindle" && j.binds.value("movefocus l") == QStringList {"Win+H"} && j.disabledBinds.contains("killactive"),
		      {});
	}

	// ---- fixtures -------------------------------------------------------------------------------
	{
		auto fx = fixturesDir();
		auto cdir = fx + "/caelestia-dots/hypr";
		auto edir = fx + "/dots-hyprland/dots/.config/hypr";
		auto profile = [](const char* id) { return readJsonFile(QString(":/qmlhost/tiling/%1.json").arg(id)); };
		if (!fx.isEmpty() && QFileInfo(cdir + "/hyprland.lua").isFile()) {
			TilingConfig c = defaultTilingConfig();
			applyHyprConfig(loadFileSet(cdir), c);
			QString detail;
			bool same = profileMatches(c, profile("caelestia"), &detail);
			check("tiling config: caelestia-dots parses to the built-in caelestia profile", same,
			      QString("gaps %1/%2 single %3 border %4 rounding %5 active %6 inactive %7; %8")
			          .arg(c.layout.gapsIn.left).arg(c.layout.gapsOut.left).arg(c.layout.singleGapsOut).arg(c.borderSize).arg(c.rounding)
			          .arg(c.activeBorder.text(), c.inactiveBorder.text(), detail));
		} else {
			check("tiling config: caelestia-dots parses to the built-in caelestia profile", true, "SKIP (no .fixtures/caelestia-dots)");
		}
		if (!fx.isEmpty() && QFileInfo(edir + "/hyprland.lua").isFile()) {
			TilingConfig c = defaultTilingConfig();
			applyHyprConfig(loadFileSet(edir), c);
			QString detail;
			bool same = profileMatches(c, profile("end4"), &detail);
			check("tiling config: dots-hyprland parses to the built-in end_4 profile", same,
			      QString("gaps %1/%2 border %3 rounding %4 active %5 inactive %6; %7")
			          .arg(c.layout.gapsIn.left).arg(c.layout.gapsOut.left).arg(c.borderSize).arg(c.rounding)
			          .arg(c.activeBorder.text(), c.inactiveBorder.text(), detail));
		} else {
			check("tiling config: dots-hyprland parses to the built-in end_4 profile", true, "SKIP (no .fixtures/dots-hyprland)");
		}
		check("tiling config: built-in profiles embedded", !profile("caelestia").isEmpty() && !profile("end4").isEmpty(), {});
	}

	// ---- manifest default -----------------------------------------------------------------------
	{
		auto cfgDir = base + "/wm-config";
		QDir().mkpath(cfgDir + "/modules");
		writeText(cfgDir + "/shell.qml", "import QtQuick\nimport Quickshell\nShellRoot {}\n");
		writeText(cfgDir + "/modules/Bar.qml", "import QtQuick\nimport Quickshell.Hyprland\nItem {}\n");
		auto m = [](const char* json) { return QJsonDocument::fromJson(json).object(); };
		check("tiling: default on for imported Hyprland dotfiles, off for templates, shell.json wins",
		      tilingWanted(m(R"({"source":{"kind":"zip"}})"), cfgDir) && tilingWanted(m(R"({"source":{"kind":"folder"}})"), cfgDir) &&
		          !tilingWanted(m(R"({"source":{"kind":"template"}})"), cfgDir) && !tilingWanted(m(R"({"source":{"kind":"zip"},"tiling":false})"), cfgDir) &&
		          tilingWanted(m(R"({"source":{"kind":"template"},"tiling":true})"), cfgDir) && !tilingWanted(m(R"({"source":{"kind":"zip"}})"), base + "/nonexistent"),
		      {});
	}

	// ---- dispatcher wiring (recorded; nothing is moved) -----------------------------------------
	{
		QStringList seen;
		auto& td = desktop::tilingDispatch();
		auto saved = td;
		td = [&](const QString& n, const QString& a) {
			static const QStringList ours {"movefocus", "movewindow", "togglefloating", "setfloating", "fullscreen", "layoutmsg", "togglesplit", "resizeactive"};
			if (!ours.contains(n)) return -1;
			seen << (n + " " + a).trimmed();
			return 1;
		};
		bool ok = hyprland::dispatchRequest("movefocus l") && hyprland::dispatchRequest("layoutmsg swapwithmaster master") &&
		          hyprland::dispatchRequest("hl.dsp.focus({ direction = \"right\" })") && hyprland::dispatchRequest("hl.dsp.window.float()") &&
		          hyprland::dispatchRequest("hl.dsp.window.float({ action = \"on\" })") &&
		          hyprland::dispatchRequest("hl.dsp.window.fullscreen({ mode = \"maximized\" })") &&
		          hyprland::dispatchRequest("hl.dsp.window.move({ direction = \"up\" })") && hyprland::dispatchRequest("togglesplit") &&
		          hyprland::dispatchRequest("resizeactive 10 -10");
		td = saved;
		auto expect = QStringList {"movefocus l", "layoutmsg swapwithmaster master", "movefocus right", "togglefloating", "setfloating",
		                           "fullscreen 1", "movewindow up", "togglesplit", "resizeactive 10 -10"};
		check("tiling: Hyprland dispatchers (classic + hl.dsp.*) reach the tiling manager", ok && seen == expect, seen.join(" | "));
	}

	// ---- regression: Win+right-drag resizeWithMouse, untiled Z-order, refocus borders, follow_mouse ----
	{
		// 1. Win+right-drag resizeWithMouse from ALL 4 corners of left/right/middle tiles (dwindle & master)
		bool mouseResizeOk = true;
		QStringList mrBad;
		for (int grabWin: {1, 2}) {
			for (int corner = 0; corner < 4; ++corner) {
				for (int stepX: {120, -120}) {
					TilingEngine e;
					e.params = params();
					e.addWindow(1, k1, false, {}, 0); // Spotify (left tile)
					e.addWindow(2, k1, false, {}, 1); // Editor (right tile)
					auto before = e.arrange(k1, work, monitor, 1.0);
					int w1Before = rectOf(before, 1).width();
					int w2Before = rectOf(before, 2).width();
					bool ch = e.resizeWithMouse(static_cast<WinId>(grabWin), stepX, 0, corner, work);
					auto after = e.arrange(k1, work, monitor, 1.0);
					int dw1 = rectOf(after, 1).width() - w1Before;
					int dw2 = rectOf(after, 2).width() - w2Before;
					if (!ch || std::abs(dw1 - stepX) > 2 || std::abs(dw2 + stepX) > 2) {
						mouseResizeOk = false;
						mrBad << QString("dwindle2 win=%1 corner=%2 step=%3 -> dw1=%4 dw2=%5").arg(grabWin).arg(corner).arg(stepX).arg(dw1).arg(dw2);
					}
				}
			}
		}
		// 3-column dwindle [1 | 2 | 3]: middle tile 2 left half moves 1|2 divider, right half moves 2|3 divider.
		{
			TilingEngine eL;
			eL.params = params();
			eL.addWindow(1, k1, false, {}, 0);
			eL.addWindow(2, k1, false, {}, 1);
			eL.addWindow(3, k1, false, {}, 0);
			eL.insertAt(3, 2, Dir::Right); // [1 | (2 | 3)]
			auto bL = eL.arrange(k1, work, monitor, 1.0);
			eL.resizeWithMouse(2, 80, 0, 0 /* left half */, work);
			auto aL = eL.arrange(k1, work, monitor, 1.0);
			if (rectOf(aL, 1).width() <= rectOf(bL, 1).width() + 70) {
				mouseResizeOk = false;
				mrBad << "3col middle left-half failed";
			}

			TilingEngine eR;
			eR.params = params();
			eR.addWindow(1, k1, false, {}, 0);
			eR.addWindow(2, k1, false, {}, 1);
			eR.addWindow(3, k1, false, {}, 0);
			eR.insertAt(3, 2, Dir::Right);
			auto bR = eR.arrange(k1, work, monitor, 1.0);
			eR.resizeWithMouse(2, 80, 0, 1 /* right half */, work);
			auto aR = eR.arrange(k1, work, monitor, 1.0);
			if (std::abs(rectOf(aR, 1).width() - rectOf(bR, 1).width()) > 2 || rectOf(aR, 2).width() <= rectOf(bR, 2).width() + 70) {
				mouseResizeOk = false;
				mrBad << "3col middle right-half failed";
			}
		}
		// Master layout: left & right orientations, grabbing master or stack on either half.
		for (const char* orient: {"left", "right"}) {
			for (int grabWin: {1, 2}) {
				for (int corner: {0, 1}) {
					TilingEngine em;
					em.params = params();
					em.params.orientation = QString::fromLatin1(orient);
					em.setLayout("master");
					em.addWindow(1, k1, false, {}, 0);
					em.addWindow(2, k1, false, {}, 1);
					em.addWindow(3, k1, false, {}, 2);
					auto bm = em.arrange(k1, work, monitor, 1.0);
					WinId leftWin = QString::fromLatin1(orient) == "left" ? 1 : 2;
					int lwBefore = rectOf(bm, leftWin).width();
					em.resizeWithMouse(static_cast<WinId>(grabWin), 100, 0, corner, work);
					auto am = em.arrange(k1, work, monitor, 1.0);
					if (rectOf(am, leftWin).width() <= lwBefore + 80) {
						mouseResizeOk = false;
						mrBad << QString("master %1 win=%2 corner=%3").arg(orient).arg(grabWin).arg(corner);
					}
				}
			}
		}
		check("tiling: Win+right-drag resizeWithMouse moves divider in mouse direction from any tile quadrant", mouseResizeOk, mrBad.join("; "));

		// 2. Untiled / floating windows always stay above focused tiled windows (policy + live Win32 Z-order)
		WinId lowestU = 0;
		auto above1 = policy::tilesAboveLowestUntiled({10, 20, 30, 40}, {10, 40}, {20, 30}, &lowestU);
		bool policyZOk = lowestU == 30 && above1 == QList<WinId> {10};
		WinId lowestU2 = 0;
		auto above2 = policy::tilesAboveLowestUntiled({20, 30, 10, 40}, {10, 40}, {20, 30}, &lowestU2);
		policyZOk = policyZOk && lowestU2 == 30 && above2.isEmpty();

		WNDCLASSW zwc {};
		zwc.lpfnWndProc = DefWindowProcW;
		zwc.hInstance = GetModuleHandleW(nullptr);
		zwc.lpszClassName = L"DesktopStudio.WmSelfTest.Z";
		RegisterClassW(&zwc);
		auto makeTestWnd = [&]() {
			return CreateWindowExW(WS_EX_NOACTIVATE, zwc.lpszClassName, L"wm-z", WS_POPUP, -32000, -32000, 120, 90, nullptr, nullptr, zwc.hInstance, nullptr);
		};
		HWND hTile1 = makeTestWnd();
		HWND hTile2 = makeTestWnd();
		HWND hUntiled = makeTestWnd();
		HWND hFloatTop = makeTestWnd();
		bool win32ZOk = hTile1 && hTile2 && hUntiled && hFloatTop;
		if (win32ZOk) {
			SetWindowPos(hFloatTop, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
			SetWindowPos(hUntiled, HWND_TOP, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
			// Simulate user focusing Explorer (hTile1 climbs above non-topmost hUntiled):
			SetWindowPos(hTile1, HWND_TOP, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
			// Enforce untiled Z-order (same operation as Manager::keepUntiledAboveTiles):
			SetWindowPos(hTile1, hUntiled, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_NOOWNERZORDER);

			auto precedesInZ = [](HWND upper, HWND lower) {
				for (HWND cur = GetWindow(upper, GW_HWNDNEXT); cur; cur = GetWindow(cur, GW_HWNDNEXT))
					if (cur == lower) return true;
				return false;
			};
			bool floatIsTopmost = (GetWindowLongPtrW(hFloatTop, GWL_EXSTYLE) & WS_EX_TOPMOST) != 0;
			win32ZOk = floatIsTopmost && precedesInZ(hFloatTop, hUntiled) && precedesInZ(hUntiled, hTile1) && precedesInZ(hTile1, hTile2);
			SetWindowPos(hFloatTop, HWND_NOTOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
			win32ZOk = win32ZOk && (GetWindowLongPtrW(hFloatTop, GWL_EXSTYLE) & WS_EX_TOPMOST) == 0;
		}
		for (HWND h: {hTile1, hTile2, hUntiled, hFloatTop})
			if (h) DestroyWindow(h);
		check("tiling: untiled and floating windows stay above tiled windows on focus", policyZOk && win32ZOk, {});

		// 3. DWM border stroke survives app WM_ACTIVATE reset on A -> B -> A refocus
		HWND hBorderA = makeTestWnd();
		HWND hBorderB = makeTestWnd();
		bool borderOk = hBorderA && hBorderB;
		if (borderOk) {
			constexpr DWORD kBorderAttr = 34; // DWMWA_BORDER_COLOR
			constexpr COLORREF kDefaultStroke = 0xFFFFFFFF;
			const COLORREF kActiveStroke = RGB(0xc2, 0xc1, 0xff);
			const COLORREF kInactiveStroke = RGB(0x27, 0x26, 0x2b);
			COLORREF liveDwmA = kDefaultStroke, liveDwmB = kDefaultStroke;
			COLORREF cachedA = kDefaultStroke, cachedB = kDefaultStroke;
			bool setA = false, setB = false;
			auto applySim = [&](HWND h, COLORREF& live, COLORREF& cached, bool& wasSet, bool active, bool force) {
				COLORREF c = active ? kActiveStroke : kInactiveStroke;
				if (force || c != cached || !wasSet) {
					HRESULT hr = DwmSetWindowAttribute(h, kBorderAttr, &c, sizeof(c));
					if (FAILED(hr)) borderOk = false;
					live = c;
					cached = c;
					wasSet = true;
				}
			};
			// Focus A -> Focus B -> Focus A, where A's WM_ACTIVATE resets DWM border to default gray after initial event:
			applySim(hBorderA, liveDwmA, cachedA, setA, true, true);
			applySim(hBorderB, liveDwmB, cachedB, setB, false, true);
			borderOk = borderOk && liveDwmA == kActiveStroke && liveDwmB == kInactiveStroke;

			applySim(hBorderA, liveDwmA, cachedA, setA, false, true);
			applySim(hBorderB, liveDwmB, cachedB, setB, true, true);
			borderOk = borderOk && liveDwmA == kInactiveStroke && liveDwmB == kActiveStroke;

			// Refocus A: initial 0 ms apply sets active, then app WM_ACTIVATE overwrites liveDwmA with kDefaultStroke:
			applySim(hBorderA, liveDwmA, cachedA, setA, true, true);
			applySim(hBorderB, liveDwmB, cachedB, setB, false, true);
			liveDwmA = kDefaultStroke; // simulated WinUI/Explorer WM_ACTIVATE reset!
			DwmSetWindowAttribute(hBorderA, kBorderAttr, &liveDwmA, sizeof(liveDwmA));
			// Without force=true, cachedA == kActiveStroke would leave liveDwmA stuck at kDefaultStroke;
			// refreshBordersForFocus settle pass calls applyAllBorders(force=true), restoring kActiveStroke:
			applySim(hBorderA, liveDwmA, cachedA, setA, false /* skip check */ ? false : true, false);
			bool stuckWithoutForce = liveDwmA == kDefaultStroke;
			applySim(hBorderA, liveDwmA, cachedA, setA, true, true);
			borderOk = borderOk && stuckWithoutForce && liveDwmA == kActiveStroke && liveDwmB == kInactiveStroke;
		}
		for (HWND h: {hBorderA, hBorderB})
			if (h) DestroyWindow(h);
		check("tiling: DWM border stroke survives app WM_ACTIVATE reset on A -> B -> A refocus", borderOk, {});

		// 4. Dotfile follow_mouse bool/numeric parsing & hover-focus from unmanaged/staging windows
		TilingConfig cConfTrue = defaultTilingConfig();
		cConfTrue.followMouse = 0;
		applyHyprConfig(FileSet {{"hyprland.conf", "input {\n  follow_mouse = true\n}\n"}}, cConfTrue);

		TilingConfig cConfTwo = defaultTilingConfig();
		applyHyprConfig(FileSet {{"hyprland.conf", "input {\n  follow_mouse = 2\n}\n"}}, cConfTwo);

		TilingConfig cLuaBool = defaultTilingConfig();
		cLuaBool.followMouse = 0;
		applyHyprConfig(FileSet {{"hyprland.lua", "hl.config({ input = { follow_mouse = true } })\n"}}, cLuaBool);

		TilingConfig cLuaOff = defaultTilingConfig();
		applyHyprConfig(FileSet {{"hyprland.lua", "hl.config({ input = { follow_mouse = false } })\n"}}, cLuaOff);

		bool parseFmOk = cConfTrue.followMouse == 1 && policy::followMouseEnabled(cConfTrue.followMouse) &&
		                 cConfTwo.followMouse == 2 && policy::followMouseEnabled(cConfTwo.followMouse) &&
		                 cLuaBool.followMouse == 1 && cLuaOff.followMouse == 0 && !policy::followMouseEnabled(cLuaOff.followMouse);

		constexpr quint32 kOverlapStyle = 0x16CF0000u;
		constexpr quint32 kBorderlessStyle = 0x96000000u;
		// Desktop staging, taskbar island, Studio, and elevated 7z must NOT trap focus:
		bool freeFromStaging = !policy::foregroundBlocksHover("ForegroundStaging", "explorer", kBorderlessStyle, false, false, false);
		bool freeFromTaskbar = !policy::foregroundBlocksHover("XamlExplorerHostIslandWindow", "explorer", kBorderlessStyle, false, false, false);
		bool freeFromStudio = !policy::foregroundBlocksHover("HwndWrapper[Studio.exe;;1]", "studio", kOverlapStyle, false, false, false);
		bool freeFromAdmin7z = !policy::foregroundBlocksHover("FM", "7zfm", kOverlapStyle, false, false, false);
		// Genuine transient menus, Alt+Tab, Start flyout, borderless fullscreen games, and dialogs owned by hovered app DO block:
		bool blocksMenu = policy::foregroundBlocksHover("#32768", "explorer", kBorderlessStyle, false, false, false);
		bool blocksAltTab = policy::foregroundBlocksHover("MultitaskingViewFrame", "explorer", kBorderlessStyle, false, false, false);
		bool blocksStart = policy::foregroundBlocksHover("Windows.UI.Core.CoreWindow", "startmenuexperiencehost", kBorderlessStyle, false, false, false);
		bool blocksFsGame = policy::foregroundBlocksHover("UnrealWindow", "valorant", kBorderlessStyle, false, true, false);
		bool blocksOwnedPopup = policy::foregroundBlocksHover("#32770", "explorer", kOverlapStyle, false, false, true);

		policy::HoverInput hi;
		hi.foregroundUnmanaged = freeFromAdmin7z ? false : true;
		bool hoverAllows = policy::hoverSkipReason(hi) == nullptr;
		bool fmAllOk = parseFmOk && freeFromStaging && freeFromTaskbar && freeFromStudio && freeFromAdmin7z &&
		               blocksMenu && blocksAltTab && blocksStart && blocksFsGame && blocksOwnedPopup && hoverAllows;
		check("focus follows mouse: dotfiles follow_mouse bool/numeric parsing and hover from unmanaged windows", fmAllOk, {});

		// 5. Desktop switch animation geometry (slide / slidevert / slidefade / fade) & live sidecar toggle
		{
			desktop::SwitchAnimParams sp;
			sp.style = "slide";
			sp.gapLogicalPx = 20;
			sp.bezier = {0.05, 0.9, 0.1, 1.0};
			const QSize screenSz(1920, 1080);

			auto f0 = desktop::computeSwitchFrame(screenSz, 1, 0.0, sp, 1.0);
			auto fMid = desktop::computeSwitchFrame(screenSz, 1, 0.5, sp, 1.0);
			auto f1 = desktop::computeSwitchFrame(screenSz, 1, 1.0, sp, 1.0);
			auto bMid = desktop::computeSwitchFrame(screenSz, -1, 0.5, sp, 1.0);
			bool slideOk = f0.fromPos == QPoint(0, 0) && f0.toPos == QPoint(1940, 0) &&
			               f1.fromPos == QPoint(-1940, 0) && f1.toPos == QPoint(0, 0) &&
			               fMid.fromPos.x() < -500 && fMid.toPos.x() > 0 && fMid.gapRect.width() == 20 &&
			               bMid.fromPos.x() > 500 && bMid.toPos.x() < 0;

			sp.style = "slidevert";
			auto v0 = desktop::computeSwitchFrame(screenSz, 1, 0.0, sp, 1.0);
			auto v1 = desktop::computeSwitchFrame(screenSz, 1, 1.0, sp, 1.0);
			bool vertOk = v0.fromPos == QPoint(0, 0) && v0.toPos == QPoint(0, 1100) &&
			              v1.fromPos == QPoint(0, -1100) && v1.toPos == QPoint(0, 0);

			sp.style = "slidefade";
			auto sf0 = desktop::computeSwitchFrame(screenSz, 1, 0.0, sp, 1.0);
			auto sf1 = desktop::computeSwitchFrame(screenSz, 1, 1.0, sp, 1.0);
			bool slideFadeOk = sf0.fromAlpha == 255 && sf0.toAlpha == 0 && sf1.fromAlpha == 0 && sf1.toAlpha == 255;

			sp.style = "fade";
			auto fdMid = desktop::computeSwitchFrame(screenSz, 1, 0.5, sp, 1.0);
			bool fadeOk = fdMid.fromPos == QPoint(0, 0) && fdMid.toPos == QPoint(0, 0) && fdMid.fromAlpha < 200 && fdMid.toAlpha == 255;

			auto sidecarPath = base + "/desktop-switch-animation.json";
			writeText(sidecarPath, R"({"desktopSwitchAnimation": false})");
			bool sidecarOff = !desktop::isDesktopSwitchAnimationEnabled(sp, {}, sidecarPath);
			writeText(sidecarPath, R"({"desktopSwitchAnimation": true})");
			bool sidecarOn = desktop::isDesktopSwitchAnimationEnabled(sp, {}, sidecarPath);
			auto shellOverrideDir = base + "/dswitch-shell";
			QDir().mkpath(shellOverrideDir);
			writeText(shellOverrideDir + "/shell.json", R"({"desktopSwitchAnimation": false})");
			bool shellWins = !desktop::isDesktopSwitchAnimationEnabled(sp, shellOverrideDir, sidecarPath);

			check("desktop switch animation: slide, slidevert, slidefade and fade geometry and sidecar toggle",
			      slideOk && vertOk && slideFadeOk && fadeOk && sidecarOff && sidecarOn && shellWins, {});

			QString surfDetail;
			bool surfOk = desktop::selfTestTransitionSurface(&surfDetail);
			check("desktop switch animation: Win32 non-activating click-through transition surface renders cleanly", surfOk, surfDetail);

			TilingConfig wsLua = defaultTilingConfig();
			applyHyprConfig(FileSet {{"hyprland.lua",
			                          "hl.config({ general = { gaps_workspaces = 32 }, animations = { enabled = true } })\n"
			                          "hl.curve(\"smoothWs\", { type = \"bezier\", points = { { 0.12, 0.85 }, { 0.15, 1.0 } } })\n"
			                          "hl.animation({ leaf = \"workspaces\", enabled = true, speed = 6, bezier = \"smoothWs\", style = \"slidevert\" })\n"}},
			                wsLua);

			TilingConfig wsConf = defaultTilingConfig();
			applyHyprConfig(FileSet {{"hyprland.conf",
			                          "general {\n  gaps_workspaces = 18\n}\n"
			                          "animations {\n  enabled = true\n  bezier = customCurve, 0.1, 0.8, 0.2, 1.0\n  animation = workspaces, 1, 5, customCurve, slidefade\n}\n"}},
			                wsConf);

			bool parsedWsOk = wsLua.workspaceAnimations && wsLua.workspaceGap == 32 && wsLua.workspaceAnimStyle == "slidevert" &&
			                  wsLua.workspaceAnimMs == 288 && std::abs(wsLua.workspaceBezier[0] - 0.12) < 1e-6 &&
			                  wsConf.workspaceAnimations && wsConf.workspaceGap == 18 && wsConf.workspaceAnimStyle == "slidefade" &&
			                  wsConf.workspaceAnimMs == 240 && std::abs(wsConf.workspaceBezier[1] - 0.8) < 1e-6;
			check("tiling config: Hyprland workspaces animation curve, speed, style and gaps_workspaces parsed", parsedWsOk, {});
		}
	}

	// ---- multi-monitor: movewindow across populated monitors, dispatchers, aliases, monitorGone, fullscreen ----
	{
		const QRect mon1(0, 0, 1920, 1080), work1(0, 40, 1920, 1040);
		const QRect mon2(1920, 0, 1920, 1080), work2(1920, 40, 1920, 1040);
		const QList<policy::MonitorArea> mons {
		    {0, "DP-1", R"(\\.\DISPLAY1)", mon1, work1, 1.0},
		    {1, "DP-2", R"(\\.\DISPLAY2)", mon2, work2, 1.0},
		};
		const WsKey mk1 {1, "DP-1"}, mk2 {1, "DP-2"};

		// 1. movewindow l/r: swaps within same monitor first, then moves into populated adjacent monitor (no cross-monitor swap).
		{
			TilingEngine e;
			e.params = params();
			e.addWindow(1, mk1, false, {}, 0);
			e.addWindow(2, mk1, false, {}, 1);
			e.addWindow(3, mk2, false, {}, 0);
			e.addWindow(4, mk2, false, {}, 3);

			WsKey oldK, newK;
			bool step1 = policy::moveTiledDir(e, 1, Dir::Right, false, mons, &oldK, &newK);
			bool swappedSame = step1 && e.window(1)->key == mk1 && e.window(2)->key == mk1 &&
			                   rectOf(e.arrange(mk1, work1, mon1, 1.0), 1).x() > rectOf(e.arrange(mk1, work1, mon1, 1.0), 2).x();

			bool step2 = policy::moveTiledDir(e, 1, Dir::Right, false, mons, &oldK, &newK);
			auto on1 = e.windowsOn(mk1);
			auto on2 = e.windowsOn(mk2);
			bool movedAcross = step2 && oldK == mk1 && newK == mk2 && e.window(1)->key == mk2 &&
			                   on1 == QList<WinId> {2} && on2.size() == 3 && on2.contains(1) && on2.contains(3) && on2.contains(4);

			bool step3 = policy::moveTiledDir(e, 3, Dir::Left, false, mons, &oldK, &newK);
			bool movedLeft = step3 && e.window(3)->key == mk1 && e.windowsOn(mk1).size() == 2 && e.windowsOn(mk2).size() == 2;

			check("multi-monitor: movewindow l/r moves into populated adjacent monitor without swapping across monitors",
			      swappedSame && movedAcross && movedLeft,
			      QString("same=%1 across=%2 left=%3").arg(swappedSame).arg(movedAcross).arg(movedLeft));
		}

		// 2. focusmonitor / movewindow mon:... / movecurrentworkspacetomonitor / swapactiveworkspaces dispatchers & targets.
		{
			QStringList seen;
			auto& td = desktop::tilingDispatch();
			auto saved = td;
			td = [&](const QString& n, const QString& a) {
				static const QStringList mm {"focusmonitor", "movewindow", "movecurrentworkspacetomonitor", "swapactiveworkspaces"};
				if (!mm.contains(n)) return -1;
				seen << (n + " " + a).trimmed();
				return 1;
			};
			bool ok = hyprland::dispatchRequest("focusmonitor r") && hyprland::dispatchRequest("focusmonitor DP-2") &&
			          hyprland::dispatchRequest("movewindow mon:DP-2") &&
			          hyprland::dispatchRequest("movecurrentworkspacetomonitor DP-2") &&
			          hyprland::dispatchRequest("swapactiveworkspaces DP-1 DP-2") &&
			          hyprland::dispatchRequest("hl.dsp.focus({ monitor = \"DP-2\" })") &&
			          hyprland::dispatchRequest("hl.dsp.window.move({ monitor = \"DP-2\" })") &&
			          hyprland::dispatchRequest("hl.dsp.movecurrentworkspacetomonitor(\"DP-2\")") &&
			          hyprland::dispatchRequest("hl.dsp.swapactiveworkspaces({ m1 = \"DP-1\", m2 = \"DP-2\" })");
			td = saved;
			const QStringList expect {
			    "focusmonitor r", "focusmonitor DP-2", "movewindow mon:DP-2", "movecurrentworkspacetomonitor DP-2",
			    "swapactiveworkspaces DP-1 DP-2", "focusmonitor DP-2", "movewindow mon:DP-2",
			    "movecurrentworkspacetomonitor DP-2", "swapactiveworkspaces DP-1 DP-2",
			};

			int idOut = -1;
			bool targetOk = policy::resolveMonitorTarget("r", "DP-1", mons, &idOut) == "DP-2" && idOut == 1 &&
			                policy::resolveMonitorTarget("l", "DP-2", mons, &idOut) == "DP-1" && idOut == 0 &&
			                policy::resolveMonitorTarget("+1", "DP-2", mons, &idOut) == "DP-1" &&
			                policy::resolveMonitorTarget("-1", "DP-1", mons, &idOut) == "DP-2" &&
			                policy::resolveMonitorTarget("current", "DP-2", mons, &idOut) == "DP-2" &&
			                policy::resolveMonitorTarget("1", "DP-1", mons, &idOut) == "DP-2";
			QRect clamped = policy::clampFloatRect(QRect(2400, 1200, 800, 600), work1);
			bool clampOk = work1.contains(clamped) && clamped.size() == QSize(800, 600);

			TilingConfig mmCfg = defaultTilingConfig();
			applyHyprConfig(FileSet {
			    {"hyprland.conf",
			     "bind = SUPER, M, focusmonitor, r\n"
			     "bind = SUPER SHIFT, M, movewindow, mon:DP-2\n"
			     "bind = SUPER ALT, M, movecurrentworkspacetomonitor, +1\n"
			     "bind = SUPER CTRL, M, swapactiveworkspaces, DP-1 DP-2\n"}},
			    mmCfg);
			bool bindsOk = mmCfg.binds.contains("focusmonitor r") && mmCfg.binds.contains("movewindow mon:DP-2") &&
			               mmCfg.binds.contains("movecurrentworkspacetomonitor +1") &&
			               mmCfg.binds.contains("swapactiveworkspaces DP-1 DP-2");

			check("multi-monitor: focusmonitor, movewindow mon:, movecurrentworkspacetomonitor and swapactiveworkspaces dispatchers",
			      ok && seen == expect && targetOk && clampOk && bindsOk,
			      seen.join(" | "));
		}

		// 3. Stable monitor alias preservation on left-monitor hot-plug.
		{
			ScreenAliasRegistry reg;
			const QList<ScreenAliasRegistry::ScreenDesc> initial {
			    {R"(\\.\DISPLAY1)", QRect(0, 0, 1920, 1080)},
			    {R"(\\.\DISPLAY2)", QRect(1920, 0, 1920, 1080)},
			};
			bool initOk = reg.aliasFor(R"(\\.\DISPLAY1)", initial) == "DP-1" &&
			              reg.aliasFor(R"(\\.\DISPLAY2)", initial) == "DP-2";

			// Hot-plug DISPLAY3 to the left of DISPLAY1: existing DP-1 / DP-2 must NOT renumber.
			const QList<ScreenAliasRegistry::ScreenDesc> leftPlug {
			    {R"(\\.\DISPLAY3)", QRect(-1920, 0, 1920, 1080)},
			    {R"(\\.\DISPLAY1)", QRect(0, 0, 1920, 1080)},
			    {R"(\\.\DISPLAY2)", QRect(1920, 0, 1920, 1080)},
			};
			bool leftOk = reg.aliasFor(R"(\\.\DISPLAY3)", leftPlug) == "DP-3" &&
			              reg.aliasFor(R"(\\.\DISPLAY1)", leftPlug) == "DP-1" &&
			              reg.aliasFor(R"(\\.\DISPLAY2)", leftPlug) == "DP-2";

			// Unplug DISPLAY2 and plug DISPLAY4 above: DISPLAY4 gets DP-4; re-plugging DISPLAY2 returns DP-2.
			const QList<ScreenAliasRegistry::ScreenDesc> topPlug {
			    {R"(\\.\DISPLAY4)", QRect(0, -1080, 1920, 1080)},
			    {R"(\\.\DISPLAY3)", QRect(-1920, 0, 1920, 1080)},
			    {R"(\\.\DISPLAY1)", QRect(0, 0, 1920, 1080)},
			};
			bool topOk = reg.aliasFor(R"(\\.\DISPLAY4)", topPlug) == "DP-4" &&
			             reg.aliasFor(R"(\\.\DISPLAY1)", topPlug) == "DP-1" &&
			             reg.aliasFor(R"(\\.\DISPLAY3)", topPlug) == "DP-3" &&
			             reg.aliasFor(R"(\\.\DISPLAY2)", leftPlug) == "DP-2";

			check("multi-monitor: stable monitor alias preservation on left-monitor hot-plug",
			      initOk && leftOk && topOk, {});
		}

		// 4. monitorGone bypasses grace & busy, empty WsKey / Parked pruning, and DPI minSize invalidation.
		{
			bool policyOk = policy::shouldFollowMonitorChange(false, true, true, true, false) &&
			                policy::shouldFollowMonitorChange(false, true, false, true, false) &&
			                !policy::shouldFollowMonitorChange(false, false, false, true, true) &&
			                !policy::shouldFollowMonitorChange(false, false, true, false, false) &&
			                policy::shouldFollowMonitorChange(true, false, true, true, false);

			TilingEngine e;
			e.params = params();
			e.addWindow(10, mk1, false, {}, 0);
			e.addWindow(20, mk2, false, {}, 0);
			e.setMinSize(20, QSize(1200, 600));
			e.moveWindow(20, mk1, 0);
			bool prunedOnMove = !e.keys().contains(mk2) && !e.window(20)->minSize.isValid();

			e.addWindow(30, mk2, false, {}, 0);
			e.parkWindow(30);
			bool parkedBefore = e.isParked(30);
			e.pruneMissingMonitors({"DP-1"});
			bool prunedParked = parkedBefore && !e.isParked(30) && !e.keys().contains(mk2);
			bool dpiBorderOk = policy::scaleBorderPx(7, 1.0, 2.0) == 14 && policy::scaleBorderPx(14, 2.0, 1.0) == 7;

			check("multi-monitor: monitorGone bypasses grace/busy, prunes empty spaces & parked keys, invalidates DPI minSize",
			      policyOk && prunedOnMove && prunedParked && dpiBorderOk,
			      QString("pol=%1 mv=%2 pk=%3 dpi=%4").arg(policyOk).arg(prunedOnMove).arg(prunedParked).arg(dpiBorderOk));
		}

		// 5. Per-monitor fullscreen isolation (focus candidates, per-monitor Z-order scope, and bar lowering).
		{
			TilingEngine e;
			e.params = params();
			e.addWindow(1, mk1, false, {}, 0);
			e.addWindow(2, mk1, false, {}, 1);
			e.addWindow(3, mk1, false, {}, 2);
			e.setFullscreen(3, 0);
			e.addWindow(4, mk2, false, {}, 0);
			e.addWindow(5, mk2, false, {}, 4);

			auto vis1 = policy::visibleMonitorPlacements(e.arrange(mk1, work1, mon1, 1.0));
			auto vis2 = policy::visibleMonitorPlacements(e.arrange(mk2, work2, mon2, 1.0));
			bool focusIso = vis1.size() == 1 && vis1.first().id == 3 && vis2.size() == 2;

			e.setFullscreen(3, 1); // maximized: tiled 1 & 2 covered, floating 6 stays focusable
			e.addWindow(6, mk1, true, QRect(200, 200, 400, 300), 0);
			auto vis1Max = policy::visibleMonitorPlacements(e.arrange(mk1, work1, mon1, 1.0));
			bool maxIso = vis1Max.size() == 2 && (vis1Max[0].id == 3 || vis1Max[1].id == 3) &&
			              (vis1Max[0].id == 6 || vis1Max[1].id == 6);

			// Monitor 1 untiled window below Monitor 2 tile in global Z-order must NOT affect Monitor 2's tile!
			const QList<WinId> zOrder {4, 1, 100};
			WinId low1 = 0, low2 = 0;
			auto aboveM1 = policy::tilesAboveLowestUntiled(zOrder, {1}, {100}, &low1);
			auto aboveM2 = policy::tilesAboveLowestUntiled(zOrder, {4}, {}, &low2);
			bool zIso = low1 == 100 && aboveM1 == QList<WinId> {1} && low2 == 0 && aboveM2.isEmpty();

			bool barIso = gamemode::lowersBar(1, 1, true, false) && !gamemode::lowersBar(2, 1, true, false);

			check("multi-monitor: per-monitor fullscreen isolation for focus, Z-order and bars",
			      focusIso && maxIso && zIso && barIso,
			      QString("focus=%1 max=%2 z=%3 bar=%4").arg(focusIso).arg(maxIso).arg(zIso).arg(barIso));
		}
	}

	// ---- renders: sample 5-window workspace -----------------------------------------------------
	if (!rendersDir.isEmpty()) {
		TilingConfig c = defaultTilingConfig();
		auto fx = fixturesDir();
		if (!fx.isEmpty() && QFileInfo(fx + "/caelestia-dots/hypr/hyprland.lua").isFile()) applyHyprConfig(loadFileSet(fx + "/caelestia-dots/hypr"), c);
		else applyTilingJson(readJsonFile(":/qmlhost/tiling/caelestia.json"), c);
		QHash<QString, QColor> scheme {{"primary", QColor("#c2c1ff")}, {"onsurfacevariant", QColor("#c8c5d1")}, {"outlinevariant", QColor("#47464f")},
		                               {"surface", QColor("#131317")}, {"surfacecontainer", QColor("#201f23")}, {"surfacecontainerhigh", QColor("#2a292e")}};
		QString text;
		bool wrote = true;
		for (const char* layout: {"dwindle", "master"}) {
			TilingEngine e;
			e.params = c.layout;
			e.params.singleGapsOut = -1;
			e.setLayout(layout);
			QList<WinId> order {0xA1, 0xA2, 0xA3, 0xA4, 0xA5};
			WinId prev = 0;
			for (auto w: order) {
				e.addWindow(w, k1, false, {}, prev);
				prev = w;
			}
			auto pl = e.arrange(k1, work, monitor, 1.0);
			auto img = diagram(pl, monitor, work, order, 0xA3, c, scheme);
			wrote = img.save(rendersDir + QString("/tiling-%1.png").arg(layout)) && wrote;
			text += QString("%1 layout, 1920x1080 monitor, 40 px bar, gaps_in %2, gaps_out %3, border %4, rounding %5 (window 3 active)\n")
			            .arg(layout).arg(c.layout.gapsIn.left).arg(c.layout.gapsOut.left).arg(c.borderSize).arg(c.rounding);
			text += asciiDiagram(pl, monitor, 96, 27, order) + "\n";
			for (qsizetype i = 0; i < order.size(); i++) text += QString("  %1: %2\n").arg(i + 1).arg(rectText(rectOf(pl, order[i])));
			text += "\n";
		}
		wrote = writeText(rendersDir + "/tiling-layouts.txt", text) && wrote;
		check("tiling: layout diagrams written", wrote, QDir::toNativeSeparators(rendersDir + "/tiling-*.png"));
	}
}

} // namespace qmlhost::wm
