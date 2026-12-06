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

#include "perf.hpp"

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
}

} // namespace qmlhost
