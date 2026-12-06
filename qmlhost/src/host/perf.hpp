#pragma once
// GPU / idle performance (see qmlhost\README.md "Performance").
//
//  - GPU adapter: QmlHost renders on the power-saving GPU (the integrated one on hybrid laptops)
//    unless QMLHOST_GPU says otherwise; --run also records a "power saving" Windows graphics
//    preference for QmlHostCore.exe when the user has none.
//  - Idle governor: infinite animations (and FrameAnimation / AnimatedImage) whose items cannot
//    be seen (hidden, opacity 0, hidden window, covered by the shell's lock, screen off, Windows
//    locked, exclusive full-screen app) are paused at the animation-job level and resumed as soon
//    as they can be seen again. QML-visible state (running, paused) never changes, so configs
//    cannot tell. Without it Qt re-renders a whole full-screen window on every vsync because
//    of an invisible spinner.
//  - Frame report: frames rendered per window, logged under qmlhost.perf every 10 s at debug
//    level; QMLHOST_PERF_REPORT=<seconds> (or --run ... --perf-report [s]) logs it at info level
//    with the items that made each window re-render.
//  - --render ... --idle-probe <ms> [--idle-report out.json]: after the capture, steps the scene
//    offscreen and counts, per window, the frames an idle desktop would render (with and
//    without the governor) and which items caused them.

#include <functional>

#include <qjsonobject.h>
#include <qlist.h>
#include <qstring.h>

class QObject;

namespace qmlhost::perf {

struct AdapterDesc {
	int index = -1;
	quint32 luidLow = 0;
	qint32 luidHigh = 0;
	QString name;
	quint64 dedicatedVram = 0;
};

struct DxgiProbeResult {
	int minIdx = -1;
	int highIdx = -1;
	quint32 minLuidLow = 0;
	qint32 minLuidHigh = 0;
	quint32 highLuidLow = 0;
	qint32 highLuidHigh = 0;
	QString minName;
	QString highName;
	bool haveDistinctDiscrete = false;
};

// Pure adapter classification (immune to UserGpuPreferences poisoning via DedicatedVideoMemory fallback).
DxgiProbeResult classifyAdapters(
    const QList<AdapterDesc>& hwAdapters,
    bool havePrefMin,
    quint32 prefMinLow,
    qint32 prefMinHigh,
    bool havePrefHigh,
    quint32 prefHighLow,
    qint32 prefHighHigh);

// Pure FPS cap policy calculation (used by runtime and self-tests).
int computeWantedFps(
    int envFps,
    int cfgFpsCap,
    int panelRefresh,
    bool batterySaver,
    bool activeDiscrete,
    QString* why = nullptr);

// Before the QGuiApplication exists. Sets QT_D3D_ADAPTER_INDEX to the chosen adapter
// (QMLHOST_GPU override, or gpu-mode.json / layout.json "gpuMode": "igpu" | "dgpu" with automatic
// fallback to iGPU when the dGPU is disconnected). Returns a one-line description for the log.
QString selectAdapter(bool runMode);

// --run and --app, after the QGuiApplication exists: watches gpu-mode.json, charger unplug, PnP
// display adapter query-remove/arrival, and D3D11 device loss to trigger zero-crash ExitGpuSwitch handoffs.
void installGpuWatch();

// --run, after the QGuiApplication exists: frame counters, idle governor, Windows display /
// session / full-screen state. reportSeconds > 0 logs the frame report at info level.
void installRun(int reportSeconds);

// Marks recent user input so interactive animations are not throttled by FramePacer.
void noteUserInput();

// Idle governor (also used by the render probe and the self-test).
void ensureGovernor();
// Pauses what cannot be seen and resumes what can. Returns the number of paused animations.
int governorScan();
int governorPausedCount();
// Something the suppression provider reads changed (game mode): rescan and repaint what is seen.
void suppressionChanged();

// --render --idle-probe: `step(ms)` advances the scene by ms (pump, animation step, polish).
QJsonObject idleProbe(int ms, const std::function<void(int)>& step);

// Self-test: an animation started after the frame-capped driver sat idle plays from its start.
bool driverRestartCheck(QString* detail);
bool gpuAdapterCheck(QString* detail);
bool noteUserInputCheck(QString* detail);

// "Type #id @file.qml:line" for log lines.
QString describe(const QObject* o);

} // namespace qmlhost::perf
