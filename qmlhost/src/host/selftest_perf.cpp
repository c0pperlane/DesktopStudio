// --self-test checks for the idle governor (perf.cpp): offscreen renders with --idle-probe count
// the frames an idle scene would render. An infinite animation whose item becomes invisible must
// stop producing frames; one that drives its own opacity (a blink) must keep running; an item
// shown again must animate again. Nothing is shown on screen.
#include <functional>

#include <qcoreapplication.h>
#include <qdir.h>
#include <qfile.h>
#include <qjsonarray.h>
#include <qjsondocument.h>
#include <qjsonobject.h>
#include <qprocess.h>
#include <qrect.h>
#include <qsize.h>

#include "core/popupanchor.hpp"
#include "gamemode.hpp"
#include "perf.hpp"

QRect computePopupRepositionGeometry(
    const QRect& screenGeometry,
    const QRect& anchorRectGeometry,
    const QSize& windowSize,
    Edges::Flags anchorEdges,
    Edges::Flags anchorGravity,
    PopupAdjustment::Flags adjustment
);

namespace qmlhost::perf {
int maxRefreshRate(const QList<int>& rates);
} // namespace qmlhost::perf

namespace qmlhost {

using CheckFn = std::function<void(const QString&, bool, const QString&)>;

namespace {

void writeQml(const QString& dir, const QString& body) {
	QDir().mkpath(dir);
	QFile f(dir + "/shell.qml");
	if (f.open(QFile::WriteOnly | QFile::Truncate)) {
		f.write(QString("import QtQuick\nimport Quickshell\nShellRoot {\n  PanelWindow {\n"
		                "    anchors { top: true; left: true; right: true }\n"
		                "    implicitHeight: 60\n    color: \"transparent\"\n%1\n  }\n}\n")
		            .arg(body)
		            .toUtf8());
	}
}

struct Probe {
	bool ran = false;
	int ungoverned = -1;
	int governed = -1;
	int paused = -1;
	QString detail;
};

Probe probe(const QString& dir, int settleMs, int probeMs) {
	Probe r;
	auto json = dir + "/idle.json";
	QFile::remove(json);
	QProcess p;
	p.start(QCoreApplication::applicationFilePath(),
	        {"--render", dir, dir + "/out.png", "--size", "400x60", "--time", QString::number(settleMs), "--idle-probe",
	         QString::number(probeMs), "--idle-report", json});
	if (!p.waitForFinished(90000)) p.kill();
	QFile f(json);
	if (!f.open(QFile::ReadOnly)) {
		r.detail = QString("exit %1 %2").arg(p.exitCode()).arg(QString::fromUtf8(p.readAllStandardError()).trimmed().right(300));
		return r;
	}
	auto o = QJsonDocument::fromJson(f.readAll()).object();
	r.ran = true;
	r.ungoverned = o["ungoverned"].toObject()["frames"].toInt();
	r.governed = o["governed"].toObject()["frames"].toInt();
	r.paused = o["pausedCount"].toInt();
	QStringList dirty;
	for (const auto& w: o["governed"].toObject()["windows"].toArray())
		for (const auto& d: w.toObject()["dirty"].toArray()) dirty << d.toString();
	r.detail = QString("frames %1 -> %2, paused %3; governed dirty: %4").arg(r.ungoverned).arg(r.governed).arg(r.paused).arg(dirty.mid(0, 3).join(" | "));
	return r;
}

} // namespace

void perfSelfTest(const CheckFn& check, const QString& base) {
	// 1. A spinner hidden by a Timer and an infinite animation under opacity 0: no idle frames.
	auto hidden = base + "/perf/hidden";
	writeQml(hidden, R"(
    Rectangle {
      id: spinner; width: 20; height: 20; color: "red"
      RotationAnimation on rotation { from: 0; to: 360; duration: 1000; loops: Animation.Infinite }
      Timer { interval: 200; running: true; onTriggered: spinner.visible = false }
    }
    Item {
      opacity: 0
      Rectangle {
        x: 40; width: 20; height: 20; color: "blue"
        NumberAnimation on scale { from: 1; to: 2; duration: 500; loops: Animation.Infinite }
      }
    })");
	auto h = probe(hidden, 600, 1000);
	check("idle governor: hidden infinite animations render no frames", h.ran && h.ungoverned > 30 && h.governed == 0 && h.paused == 2, h.detail);

	// 2. An animation that drives its own item's opacity (a blink) is never paused.
	auto blink = base + "/perf/blink";
	writeQml(blink, R"(
    Rectangle {
      width: 20; height: 20; color: "green"
      SequentialAnimation on opacity {
        loops: Animation.Infinite
        NumberAnimation { to: 0; duration: 150 }
        NumberAnimation { to: 1; duration: 150 }
      }
    })");
	auto b = probe(blink, 600, 1000);
	check("idle governor: self-blinking animation keeps running", b.ran && b.governed > 30 && b.paused == 0, b.detail);

	// 3. Hidden, then shown again during the governed phase (the scene clock is deterministic:
	//    settle 600 + probe 1000 ungoverned, so 2000 ms is inside the governed phase).
	auto reshow = base + "/perf/reshow";
	writeQml(reshow, R"(
    Rectangle {
      id: spinner; width: 20; height: 20; color: "red"; visible: false
      NumberAnimation on rotation { from: 0; to: 360; duration: 1000; loops: Animation.Infinite }
      SequentialAnimation {
        running: true
        PauseAnimation { duration: 2000 }
        PropertyAction { target: spinner; property: "visible"; value: true }
      }
    })");
	auto s = probe(reshow, 600, 1000);
	check("idle governor: animation resumes when its item is shown again", s.ran && s.paused == 1 && s.governed > 20, s.detail);

	// 4. The frame-capped driver: an animation started after an idle pause plays in full
	// (it used to jump to its end: popups opened instantly).
	QString dd;
	bool dok = perf::driverRestartCheck(&dd);
	check("frame cap: animations and QML Timers after an idle pause run from the start", dok, dd);

	// 5. GPU adapter selection: igpu, dgpu, and unplug/remove forceIgpu fallback all resolve a valid DXGI adapter.
	QString gd;
	bool gok = perf::gpuAdapterCheck(&gd);
	check("gpu mode: igpu, dgpu, and unplug fallback adapter selection", gok, gd);

	// 6. DXGI adapter classification: immune to UserGpuPreferences identical-LUID poisoning and stale highIdx bug.
	{
		const QList<perf::AdapterDesc> dgpuFirst {
		    {0, 0x200u, 0, QStringLiteral("NVIDIA GeForce RTX 4060"), 8ULL * 1024 * 1024 * 1024},
		    {1, 0x100u, 0, QStringLiteral("Intel(R) UHD Graphics"), 128ULL * 1024 * 1024},
		};
		// Poisoned High-Perf preference: both MINIMUM_POWER and HIGH_PERFORMANCE return dGPU (0x200).
		const auto poisonedHigh = perf::classifyAdapters(dgpuFirst, true, 0x200u, 0, true, 0x200u, 0);
		const bool pHighOk = poisonedHigh.haveDistinctDiscrete && poisonedHigh.minIdx == 1 && poisonedHigh.minLuidLow == 0x100u &&
		                     poisonedHigh.highIdx == 0 && poisonedHigh.highLuidLow == 0x200u;

		// Poisoned Power-Saving preference: both return iGPU (0x100) with iGPU at index 0.
		const QList<perf::AdapterDesc> igpuFirst {
		    {0, 0x100u, 0, QStringLiteral("Intel(R) UHD Graphics"), 128ULL * 1024 * 1024},
		    {1, 0x200u, 0, QStringLiteral("NVIDIA GeForce RTX 4060"), 8ULL * 1024 * 1024 * 1024},
		};
		const auto poisonedLow = perf::classifyAdapters(igpuFirst, true, 0x100u, 0, true, 0x100u, 0);
		const bool pLowOk = poisonedLow.haveDistinctDiscrete && poisonedLow.minIdx == 0 && poisonedLow.minLuidLow == 0x100u &&
		                    poisonedLow.highIdx == 1 && poisonedLow.highLuidLow == 0x200u;

		// Normal unpoisoned DXGI preferences.
		const auto normal = perf::classifyAdapters(igpuFirst, true, 0x100u, 0, true, 0x200u, 0);
		const bool normOk = normal.haveDistinctDiscrete && normal.minIdx == 0 && normal.highIdx == 1;

		// Single adapter: no distinct discrete.
		const auto single = perf::classifyAdapters({igpuFirst[0]}, true, 0x100u, 0, true, 0x100u, 0);
		const bool singleOk = !single.haveDistinctDiscrete && single.minIdx == 0 && single.highIdx == 0;

		check("gpu classify: VRAM fallback immune to identical-LUID poisoning and highIdx bug",
		      pHighOk && pLowOk && normOk && singleOk,
		      QString("pHigh=%1/%2 pLow=%3/%4 norm=%5/%6 single=%7")
		          .arg(poisonedHigh.minIdx)
		          .arg(poisonedHigh.highIdx)
		          .arg(poisonedLow.minIdx)
		          .arg(poisonedLow.highIdx)
		          .arg(normal.minIdx)
		          .arg(normal.highIdx)
		          .arg(single.haveDistinctDiscrete));
	}

	// 7. FPS cap policy: 60 FPS dGPU default on AC, 30 on Battery Saver, qmlFpsCap & QMLHOST_MAX_FPS overrides.
	{
		const int dgpuAutoAc = perf::computeWantedFps(-1, -1, 144, false, true);
		const int dgpuAutoSaver = perf::computeWantedFps(-1, -1, 144, true, true);
		const int igpuAutoAc = perf::computeWantedFps(-1, -1, 144, false, false);
		const int igpuAuto48 = perf::computeWantedFps(-1, -1, 48, false, false);
		const int cap0 = perf::computeWantedFps(-1, 0, 144, false, true);
		const int cap30 = perf::computeWantedFps(-1, 30, 144, false, true);
		const int cap60 = perf::computeWantedFps(-1, 60, 144, false, true);
		const int cap120 = perf::computeWantedFps(-1, 120, 144, false, true);
		const int envWins = perf::computeWantedFps(45, 120, 144, false, true);
		const bool fpsOk = dgpuAutoAc == 60 && dgpuAutoSaver == 30 && igpuAutoAc == 60 && igpuAuto48 == 48 &&
		                   cap0 == 0 && cap30 == 30 && cap60 == 60 && cap120 == 120 && envWins == 45;
		check("frame cap: 60 FPS dGPU default and qmlFpsCap overrides", fpsOk,
		      QString("dgpuAc=%1 dgpuSaver=%2 cap0=%3 cap30=%4 cap120=%5 env=%6")
		          .arg(dgpuAutoAc)
		          .arg(dgpuAutoSaver)
		          .arg(cap0)
		          .arg(cap30)
		          .arg(cap120)
		          .arg(envWins));
	}

	// 8. noteUserInput(): marks interactive input safely with and without FramePacer installed.
	QString inputDetail;
	bool inputOk = perf::noteUserInputCheck(&inputDetail);
	check("frame cap: noteUserInput marks interactive input", inputOk, inputDetail);

	// 9. Multi-monitor maxRefreshRate(): selects max active rate across displays and clamps >= 30.
	{
		const int mixed1 = perf::maxRefreshRate({60, 144});
		const int mixed2 = perf::maxRefreshRate({240, 60, 120});
		const int clampedLow = perf::maxRefreshRate({24});
		const int ignoredLow = perf::maxRefreshRate({0, 1, -5, 48});
		const int fallback = perf::maxRefreshRate({});
		const bool hzOk = mixed1 == 144 && mixed2 == 240 && clampedLow == 30 && ignoredLow == 48 && fallback == 60;
		check("multi-monitor: maxRefreshRate picks highest display Hz and clamps >= 30", hzOk,
		      QString("mixed1=%1 mixed2=%2 clampedLow=%3 ignoredLow=%4 fallback=%5")
		          .arg(mixed1)
		          .arg(mixed2)
		          .arg(clampedLow)
		          .arg(ignoredLow)
		          .arg(fallback));
	}

	// 10. PopupPositioner clamping on secondary / negative-origin monitors (no effectiveY < left bug,
	//     exact right/bottom edge fit without 1px off-by-one, and >= 1 size clamp).
	{
		const QRect secMon(2560, 0, 1920, 1080);
		// Popup at y=50 on Monitor 2 (left=2560 > y=50): ResizeY must NOT pull y to top=0 or inflate height.
		const QRect secResize = computePopupRepositionGeometry(
		    secMon,
		    QRect(2600, 50, 40, 10),
		    QSize(200, 120),
		    Edges::Top | Edges::Left,
		    Edges::Bottom | Edges::Right,
		    PopupAdjustment::Resize
		);
		const bool secYOk = secResize == QRect(2600, 50, 200, 120);

		// Exact fit at right/bottom edge on secondary monitor: Flip must NOT trigger off-by-one.
		const QRect exactFit = computePopupRepositionGeometry(
		    secMon,
		    QRect(4280, 980, 10, 10),
		    QSize(200, 100),
		    Edges::Top | Edges::Left,
		    Edges::Bottom | Edges::Right,
		    PopupAdjustment::Flip | PopupAdjustment::Slide
		);
		const bool exactOk = exactFit == QRect(4280, 980, 200, 100);

		// Negative-origin monitor (-1920, -200, 1920x1080): clamping top-left and bottom-right without overflow.
		const QRect negMon(-1920, -200, 1920, 1080);
		const QRect negSlide = computePopupRepositionGeometry(
		    negMon,
		    QRect(-1950, -250, 10, 10),
		    QSize(300, 200),
		    Edges::Top | Edges::Left,
		    Edges::Bottom | Edges::Right,
		    PopupAdjustment::Slide
		);
		const bool negSlideOk = negSlide == QRect(-1920, -200, 300, 200);

		const QRect negOverflow = computePopupRepositionGeometry(
		    negMon,
		    QRect(-50, 830, 10, 10),
		    QSize(300, 200),
		    Edges::Top | Edges::Left,
		    Edges::Bottom | Edges::Right,
		    PopupAdjustment::Slide
		);
		const bool negOverflowOk = negOverflow == QRect(-300, 680, 300, 200);

		// Off-screen Resize clamps resulting width/height to >= 1.
		const QRect minClamp = computePopupRepositionGeometry(
		    negMon,
		    QRect(100, 1000, 10, 10),
		    QSize(200, 150),
		    Edges::Top | Edges::Left,
		    Edges::Bottom | Edges::Right,
		    PopupAdjustment::Resize
		);
		const bool minClampOk = minClamp.width() >= 1 && minClamp.height() >= 1;

		const bool gamemodeNullOk = !gamemode::isMonitorFullscreen(nullptr);

		check("multi-monitor: PopupPositioner clamps secondary & negative-origin coords cleanly",
		      secYOk && exactOk && negSlideOk && negOverflowOk && minClampOk && gamemodeNullOk,
		      QString("secY=%1 exact=%2 negSlide=%3 negOverflow=%4 minClamp=%5 gmNull=%6")
		          .arg(secYOk)
		          .arg(exactOk)
		          .arg(negSlideOk)
		          .arg(negOverflowOk)
		          .arg(minClampOk)
		          .arg(gamemodeNullOk));
	}
}

} // namespace qmlhost
