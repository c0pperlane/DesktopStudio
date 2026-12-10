// GPU adapter choice, idle governor, frame report and the --render idle probe (see perf.hpp).
#include "perf.hpp"

#include <atomic>
#include <cstddef>
#include <memory>

#include <qcoreapplication.h>
#include <qdir.h>
#include <qelapsedtimer.h>
#include <qevent.h>
#include <qeventloop.h>
#include <qfile.h>
#include <qfileinfo.h>
#include <qfilesystemwatcher.h>
#include <qguiapplication.h>
#include <qhash.h>
#include <qjsonarray.h>
#include <qjsondocument.h>
#include <qloggingcategory.h>
#include <qmutex.h>
#include <qpauseanimation.h>
#include <qpointer.h>
#include <qset.h>
#include <qqmllist.h>
#include <qqmlproperty.h>
#include <qquickgraphicsdevice.h>
#include <qquickitem.h>
#include <qquickwindow.h>
#include <qregularexpression.h>
#include <qsgrendererinterface.h>
#include <qtimer.h>
#include <qvariantanimation.h>
#include <qwindow.h>

#include <private/qabstractanimation_p.h>
#include <private/qabstractanimationjob_p.h>
#include <private/qqmlcontextdata_p.h>
#include <private/qqmldata_p.h>
#include <private/qqmlproperty_p.h>
#include <private/qquickanimatedimage_p.h>
#include <private/qquickanimation_p.h>
#include <private/qquickanimation_p_p.h>
#include <private/qquickanimator_p.h>
#include <private/qquickframeanimation_p.h>
#include <private/qquickitem_p.h>
#include <private/qquickwindow_p.h>
#include <private/qsgrenderloop_p.h>

#include <windows.h>
// windows.h first
#include <d3d11.h>
#include <dwmapi.h>
#include <dxgi1_6.h>
#include <shellapi.h>
#include <wtsapi32.h>

#include "gamemode.hpp"
#include "hostcommon.hpp"
#include "status.hpp"
#include "modules/support/idlestate.hpp"
#include "modules/support/sessionlock.hpp"
#include "window/proxywindow.hpp"

#ifndef WDA_EXCLUDEFROMCAPTURE
#define WDA_EXCLUDEFROMCAPTURE 0x00000011
#endif

namespace qmlhost::perf {

int maxRefreshRate(const QList<int>& rates);

namespace {

Q_LOGGING_CATEGORY(logPerf, "qmlhost.perf", QtInfoMsg);

// ---------------------------------------------------------------------------- descriptions

QString typeName(const QObject* o) {
	QString n = QString::fromLatin1(o->metaObject()->className());
	for (const char* suffix: {"_QMLTYPE_", "_QML_"}) {
		auto i = n.indexOf(QLatin1String(suffix));
		if (i > 0) {
			n.truncate(i);
			break;
		}
	}
	if (n.startsWith("QQuick")) n = n.mid(6);
	else if (n.startsWith("QQml")) n = n.mid(4);
	return n;
}

QString shortUrl(const QUrl& url) {
	auto s = url.toString();
	auto i = s.indexOf("@/qs/"); // Quickshell's qs:@/qs/<path> scheme
	if (i >= 0) return s.mid(i + 5);
	auto parts = s.split('/');
	return parts.mid(qMax(0, parts.size() - 3)).join('/');
}

} // namespace

QString describe(const QObject* o) {
	if (o == nullptr) return QStringLiteral("(null)");
	QString s = typeName(o);
	for (const QObject* x = o; x != nullptr; x = x->parent()) {
		auto* dd = QQmlData::get(x);
		if (dd == nullptr || dd->outerContext == nullptr) continue;
		auto id = dd->outerContext->findObjectId(x);
		if (x == o && !id.isEmpty()) s += " #" + id;
		s += QString(" @%1:%2").arg(shortUrl(dd->outerContext->url())).arg(dd->lineNumber);
		if (x != o) s += " (in " + typeName(x) + ")";
		break;
	}
	return s;
}

namespace {

QString describeWindow(QQuickWindow* w) {
	QString where;
	if (auto* pw = qobject_cast<ProxiedWindow*>(w); pw != nullptr && pw->proxy() != nullptr) {
		// The backend (WinPanelWindow) has no QML location; its interface parent does.
		QObject* p = pw->proxy();
		while (p != nullptr && (QQmlData::get(p) == nullptr || QQmlData::get(p)->outerContext == nullptr)) p = p->parent();
		where = describe(p != nullptr ? p : pw->proxy());
	}
	auto g = w->geometry();
	return QString("%1x%2+%3+%4 %5").arg(g.width()).arg(g.height()).arg(g.x()).arg(g.y()).arg(where);
}

bool windowWanted(const QWindow* w) {
	return w != nullptr && (w->isVisible() || w->property("_dsWantVisible").toBool());
}

bool windowShown(const QWindow* w) {
	return windowWanted(w) && !(w->windowStates() & Qt::WindowMinimized) && !idle::windowSuppressed(w);
}

using WindowShownCache = QHash<const QWindow*, bool>;

bool windowShownCached(const QWindow* w, WindowShownCache* cache) {
	if (w == nullptr) return false;
	if (cache == nullptr) return windowShown(w);
	auto it = cache->constFind(w);
	if (it != cache->constEnd()) return it.value();
	const bool v = windowShown(w);
	cache->insert(w, v);
	return v;
}

// ---------------------------------------------------------------------------- governor

QQuickAbstractAnimationPrivate* animPriv(QQuickAbstractAnimation* a) {
	return static_cast<QQuickAbstractAnimationPrivate*>(QObjectPrivate::get(a));
}

// What an animation tree writes to. `ok` is false when it may have effects we cannot see
// (ScriptAction, Animators on the render thread, anchor/parent/path animations, unknown targets).
struct Analysis {
	bool ok = true;
	QList<QPair<QPointer<QObject>, QStringList>> targets;

	[[nodiscard]] bool touches(const QObject* x, const QString& prop) const {
		for (const auto& [o, props]: this->targets) {
			if (o != x) continue;
			if (props.isEmpty()) return true;
			for (const auto& p: props)
				if (p == prop || p.startsWith(prop + '.')) return true;
		}
		return false;
	}
};

void collect(QQuickAbstractAnimation* a, Analysis& an) {
	if (!an.ok) return;
	if (qobject_cast<QQuickScriptAction*>(a) != nullptr || qobject_cast<QQuickAnimator*>(a) != nullptr) {
		an.ok = false;
		return;
	}
	if (auto* g = qobject_cast<QQuickAnimationGroup*>(a)) {
		for (auto* c: g->children())
			if (auto* ca = qobject_cast<QQuickAbstractAnimation*>(c)) collect(ca, an);
		return;
	}
	if (qobject_cast<QQuickPauseAnimation*>(a) != nullptr) return;
	if (qobject_cast<QQuickPropertyAnimation*>(a) == nullptr && qobject_cast<QQuickPropertyAction*>(a) == nullptr) {
		an.ok = false;
		return;
	}
	QStringList props;
	if (auto p = a->property("property").toString(); !p.isEmpty()) props << p;
	for (const auto& p: a->property("properties").toString().split(',', Qt::SkipEmptyParts)) props << p.trimmed();
	QList<QObject*> objs;
	if (auto* t = a->property("target").value<QObject*>()) objs << t;
	QQmlListReference list(a, "targets");
	for (qsizetype i = 0; list.isValid() && i < list.count(); i++)
		if (auto* t = list.at(i)) objs << t;
	auto* d = animPriv(a);
	if (d->defaultProperty.isValid()) {
		if (objs.isEmpty()) objs << d->defaultProperty.object();
		if (props.isEmpty()) props << d->defaultProperty.name();
	}
	if (objs.isEmpty()) {
		an.ok = false;
		return;
	}
	for (auto* o: objs) an.targets.append({QPointer<QObject>(o), props});
}

// A property declared in C++ (QQuickItem, Rectangle, Shape...) only affects the item itself; a
// property declared in QML may be read by something else that is visible.
bool cppProperty(const QObject* o, const QString& name) {
	auto first = name.section('.', 0, 0).toLatin1();
	const QMetaObject* mo = o->metaObject();
	while (mo != nullptr) {
		auto cls = QLatin1String(mo->className());
		if (!cls.contains(QLatin1String("_QMLTYPE_")) && !cls.contains(QLatin1String("_QML_"))) break;
		mo = mo->superClass();
	}
	return mo != nullptr && mo->indexOfProperty(first.constData()) >= 0;
}

// The item cannot be seen, for a reason the animation itself does not control.
bool hiddenNotBy(const QQuickItem* item, const Analysis& an, WindowShownCache* cache = nullptr) {
	if (item == nullptr) return true;
	if (!windowShownCached(item->window(), cache)) return true;
	for (const QQuickItem* x = item; x != nullptr; x = x->parentItem()) {
		auto* d = QQuickItemPrivate::get(const_cast<QQuickItem*>(x));
		if (!d->explicitVisible && !an.touches(x, QStringLiteral("visible"))) return true;
		if (x->opacity() <= 0.0 && !an.touches(x, QStringLiteral("opacity"))) return true;
	}
	return false;
}

bool pausable(const QQuickItem* host, const Analysis& an, WindowShownCache* cache = nullptr) {
	if (!an.ok) return false;
	for (const auto& [o, props]: an.targets) {
		if (o == nullptr) return false;
		auto* item = qobject_cast<QQuickItem*>(o.data());
		if (item == nullptr) return false; // non-visual target: its value may be read anywhere
		for (const auto& p: props)
			if (!cppProperty(item, p)) return false;
		if (!hiddenNotBy(item, an, cache)) return false;
	}
	return hiddenNotBy(host, an, cache);
}

bool hasBinding(QObject* o, const char* prop) {
	return QQmlPropertyPrivate::binding(QQmlProperty(o, QString::fromLatin1(prop))) != nullptr;
}

class Governor: public QObject {
public:
	enum Kind { Job, PausedProperty };
	struct Entry {
		QPointer<QObject> anim;
		QPointer<QQuickItem> host;
		Kind kind = Job;
		QAbstractAnimationJob* job = nullptr;
		Analysis an;
	};

	Governor() {
		this->resumeClock.start();
		this->timer.setInterval(2000);
		this->timer.setTimerType(Qt::CoarseTimer);
		QObject::connect(&this->timer, &QTimer::timeout, this, [this] { this->tick(); });
	}

	void startTimer() { this->timer.start(); }

	void tick() {
		this->ticks++;
		this->resumeCheck(nullptr);
		auto* ut = QUnifiedTimer::instance(false);
		auto running = ut != nullptr ? ut->runningAnimationCount() : 0;
		// Nothing animating: AnimatedImage (QMovie timers) is the only thing left; look rarely.
		if (running == 0 && this->ticks % 3 != 0) return;
		this->scan();
	}

	int scan() {
		QElapsedTimer t;
		t.start();
		int before = static_cast<int>(this->entries.size());
		this->scanDecorative = 0;
		for (auto* w: QGuiApplication::topLevelWindows()) {
			auto* qw = qobject_cast<QQuickWindow*>(w);
			if (qw == nullptr) continue;
			this->hook(qw);
			if (qw->contentItem() != nullptr) this->visit(qw->contentItem());
		}
		this->lastScanUs = t.nsecsElapsed() / 1000;
		this->decorative = this->scanDecorative;
		auto added = static_cast<int>(this->entries.size()) - before;
		if (added > 0) qCDebug(logPerf) << "governor: paused" << added << "hidden animation(s) in" << this->lastScanUs << "us";
		return static_cast<int>(this->entries.size());
	}

	// window == nullptr: every entry. Computes windowSuppressed(w) at most once per window.
	void resumeCheck(QQuickWindow* window) {
		WindowShownCache shownCache;
		for (auto it = this->entries.begin(); it != this->entries.end();) {
			auto& e = it.value();
			if (e.anim == nullptr) {
				it = this->entries.erase(it);
				continue;
			}
			if (window != nullptr && e.host != nullptr && e.host->window() != nullptr && e.host->window() != window) {
				++it;
				continue;
			}
			if (this->stillPaused(e, &shownCache)) {
				++it;
				continue;
			}
			it = this->entries.erase(it);
		}
	}

	// false: the entry is done (resumed, restarted elsewhere, or no longer ours).
	bool stillPaused(Entry& e, WindowShownCache* shownCache) {
		if (e.kind == Job) {
			auto* a = static_cast<QQuickAbstractAnimation*>(e.anim.data());
			auto* d = animPriv(a);
			if (d->animationInstance != e.job || e.job == nullptr) return false;
			if (e.job->state() != QAbstractAnimationJob::Paused) return false;
			if (!d->running) return false;
			if (pausable(e.host, e.an, shownCache)) return true;
			if (!d->paused) e.job->resume();
			qCDebug(logPerf) << "governor: resumed" << describe(a);
			return false;
		}
		if (!e.anim->property("paused").toBool()) return false;
		Analysis none;
		if (hiddenNotBy(e.host, none, shownCache)) return true;
		e.anim->setProperty("paused", false);
		qCDebug(logPerf) << "governor: resumed" << describe(e.anim);
		return false;
	}

	void visit(QQuickItem* item) {
		for (auto* c: item->children()) {
			if (auto* a = qobject_cast<QQuickAbstractAnimation*>(c)) this->considerAnimation(a, item);
			else if (auto* f = qobject_cast<QQuickFrameAnimation*>(c)) this->considerProperty(f, item, f->isRunning());
		}
		if (auto* ai = qobject_cast<QQuickAnimatedImage*>(item)) this->considerProperty(ai, item, ai->isPlaying());
		for (auto* ch: item->childItems()) this->visit(ch);
	}

	void considerAnimation(QQuickAbstractAnimation* a, QQuickItem* host) {
		if (this->entries.contains(a)) return;
		auto* d = animPriv(a);
		if (d->group != nullptr || !d->running || d->paused || a->loops() >= 0) return; // Animation.Infinite is stored as -1
		auto* job = d->animationInstance;
		if (job == nullptr || job->state() != QAbstractAnimationJob::Running) return;
		Entry e;
		collect(a, e.an);
		if (!pausable(host, e.an)) {
			this->scanDecorative++; // a visible endless loop (spinner, wavy line, rotating cover)
			return;
		}
		job->pause();
		e.anim = a;
		e.host = host;
		e.kind = Job;
		e.job = job;
		qCDebug(logPerf) << "governor: paused" << describe(a);
		this->entries.insert(a, e);
	}

	void considerProperty(QObject* o, QQuickItem* host, bool running) {
		if (!running || this->entries.contains(o) || o->property("paused").toBool() || hasBinding(o, "paused")) return;
		Analysis none;
		if (!hiddenNotBy(host, none)) return;
		o->setProperty("paused", true);
		Entry e;
		e.anim = o;
		e.host = host;
		e.kind = PausedProperty;
		qCDebug(logPerf) << "governor: paused" << describe(o);
		this->entries.insert(o, e);
	}

	void hook(QQuickWindow* w) {
		if (this->hooked.contains(w)) return;
		this->hooked.insert(w);
		this->lastResumeCheckMs.insert(w, -1);
		QObject::connect(w, &QObject::destroyed, this, [this, w] {
			this->hooked.remove(w);
			this->lastResumeCheckMs.remove(w);
		});
		// Every frame of this window (GUI thread): resume what became visible (throttled to <= 4 Hz per window).
		QObject::connect(w, &QQuickWindow::afterAnimating, this, [this, w] {
			if (this->entries.isEmpty()) return;
			const qint64 nowMs = this->resumeClock.elapsed();
			auto& lastMs = this->lastResumeCheckMs[w];
			if (lastMs >= 0 && nowMs - lastMs < 250) return;
			lastMs = nowMs;
			this->resumeCheck(w);
		});
		QObject::connect(w, &QWindow::visibleChanged, this, [this, w] {
			if (!this->entries.isEmpty()) this->resumeCheck(w);
		});
	}

	QHash<QObject*, Entry> entries;
	QSet<QQuickWindow*> hooked;
	QHash<QQuickWindow*, qint64> lastResumeCheckMs;
	QElapsedTimer resumeClock;
	QTimer timer;
	int ticks = 0;
	qint64 lastScanUs = 0;
	// Visible, running endless animations at the last scan. While nothing else animates, the
	// frame cap drops to the decorative rate.
	int decorative = 0;
	int scanDecorative = 0;
};

Governor* gGovernor = nullptr;

// ---------------------------------------------------------------------------- frame report

struct WinStats {
	std::atomic<int> frames {0};
	std::atomic<int> syncs {0};
	QMutex mutex;
	QHash<QString, int> dirty; // detail mode: what was dirty at each sync
	int lastFrames = 0;
	int lastSyncs = 0;
};

class Reporter: public QObject {
public:
	explicit Reporter(int seconds)
	    : detail(seconds > 0)
	    , seconds(seconds > 0 ? seconds : 10) {
		this->timer.setInterval(this->seconds * 1000);
		this->timer.setTimerType(Qt::CoarseTimer);
		QObject::connect(&this->timer, &QTimer::timeout, this, [this] { this->report(); });
		this->timer.start();
		this->attachTimer.setInterval(1000);
		this->attachTimer.setTimerType(Qt::CoarseTimer);
		QObject::connect(&this->attachTimer, &QTimer::timeout, this, [this] { this->attach(); });
		this->attachTimer.start();
	}

	void attach() {
		for (auto* w: QGuiApplication::topLevelWindows()) {
			auto* qw = qobject_cast<QQuickWindow*>(w);
			if (qw == nullptr || this->stats.contains(qw)) continue;
			auto st = std::make_shared<WinStats>();
			this->stats.insert(qw, st);
			QObject::connect(qw, &QObject::destroyed, this, [this, qw] { this->stats.remove(qw); });
			QObject::connect(qw, &QQuickWindow::frameSwapped, qw, [st] { st->frames++; }, Qt::DirectConnection);
			// Render thread, GUI thread blocked: the dirty list is stable.
			QObject::connect(qw, &QQuickWindow::beforeSynchronizing, qw, [st, qw, detail = this->detail] {
				st->syncs++;
				if (!detail) return;
				auto* wd = QQuickWindowPrivate::get(qw);
				int n = 0;
				QMutexLocker lock(&st->mutex);
				for (auto* it = wd->dirtyItemList; it != nullptr && n < 40; it = QQuickItemPrivate::get(it)->nextDirtyItem, n++) {
					st->dirty[describe(it) + " [" + QQuickItemPrivate::get(it)->dirtyToString() + "]"]++;
				}
			}, Qt::DirectConnection);
		}
	}

	void report() {
		this->attach();
		QStringList lines;
		int total = 0;
		for (auto it = this->stats.begin(); it != this->stats.end(); ++it) {
			auto* w = it.key();
			auto& st = *it.value();
			int frames = st.frames.load();
			int df = frames - st.lastFrames;
			int ds = st.syncs.load() - st.lastSyncs;
			st.lastFrames = frames;
			st.lastSyncs = st.syncs.load();
			total += df;
			if (!w->isVisible() && df == 0) continue;
			auto line = QString("  %1 fps %2 (%3 frames, %4 syncs) %5")
			                .arg(df * 1.0 / this->seconds, 0, 'f', 1)
			                .arg(idle::windowSuppressed(w) ? "suppressed" : "")
			                .arg(df)
			                .arg(ds)
			                .arg(describeWindow(w));
			if (this->detail) {
				QMutexLocker lock(&st.mutex);
				QList<QPair<int, QString>> top;
				for (auto d = st.dirty.cbegin(); d != st.dirty.cend(); ++d) top.append({d.value(), d.key()});
				st.dirty.clear();
				std::sort(top.begin(), top.end(), [](const auto& a, const auto& b) { return a.first > b.first; });
				for (int i = 0; i < qMin(6, static_cast<int>(top.size())); i++)
					line += QString("\n      %1x %2").arg(top[i].first).arg(top[i].second);
			}
			lines << line;
		}
		auto* ut = QUnifiedTimer::instance(false);
		auto head = QString("frames in %1 s: %2 total; animations running %3 (%6 decorative), paused by the idle governor %4 (scan %5 us)")
		                .arg(this->seconds)
		                .arg(total)
		                .arg(ut != nullptr ? ut->runningAnimationCount() : 0)
		                .arg(gGovernor != nullptr ? gGovernor->entries.size() : 0)
		                .arg(gGovernor != nullptr ? gGovernor->lastScanUs : 0)
		                .arg(gGovernor != nullptr ? gGovernor->decorative : 0);
		if (this->detail) qCInfo(logPerf).noquote() << head + "\n" + lines.join('\n');
		else qCDebug(logPerf).noquote() << head + "\n" + lines.join('\n');
	}

	bool detail;
	int seconds;
	QTimer timer;
	QTimer attachTimer;
	QHash<QQuickWindow*, std::shared_ptr<WinStats>> stats;
};

// ---------------------------------------------------------------------------- Windows state

struct DisplayState {
	std::atomic<bool> displayOff {false};
	std::atomic<bool> sessionLocked {false};
	std::atomic<bool> exclusiveFullscreen {false};
};
DisplayState gState;

// ---------------------------------------------------------------------------- frame cap

// Qt's threaded render loop advances animations once per vsync, so on a 144/240 Hz panel every
// animation (a drawer sliding, a wavy progress ring, a spinner) re-renders the full-screen,
// effect-heavy windows 144/240 times a second. This driver advances GUI-thread animations from a
// timer instead; frames still present on vsync, input-driven updates are not delayed.
class CappedAnimationDriver: public QAnimationDriver {
public:
	explicit CappedAnimationDriver(int fps) {
		this->clock.start();
		this->timer.setSingleShot(true);
		this->timer.setTimerType(Qt::PreciseTimer);
		QObject::connect(&this->timer, &QTimer::timeout, this, [this] {
			this->advance();
			this->ticks++;
			// Only endless decorative loops running (no transition): the slower rate.
			auto* ut = QUnifiedTimer::instance(false);
			auto running = ut != nullptr ? ut->runningAnimationCount() : 0;
			this->decorNow = this->decoFps > 0 && this->decoFps < this->fps && gGovernor != nullptr && running > 0
			                 && running <= gGovernor->decorative;
			const int activeFps = (this->decorNow && this->decoFps > 0 && this->decoFps < this->fps) ? this->decoFps : this->fps;
			this->nextTickUs += 1000000LL / qMax(1, activeFps);
			this->scheduleNext();
		});
		this->setFps(fps, fps);
	}
	void setFps(int fps, int decoFps) {
		this->fps = qMax(1, fps);
		this->decoFps = qMin(decoFps, this->fps);
		if (this->isRunning() && this->clock.isValid()) {
			const int activeFps = (this->decorNow && this->decoFps > 0 && this->decoFps < this->fps) ? this->decoFps : this->fps;
			this->nextTickUs = (this->clock.nsecsElapsed() / 1000) + (1000000LL / qMax(1, activeFps));
			this->scheduleNext();
		}
	}
	[[nodiscard]] int currentFps() const { return this->fps; }
	[[nodiscard]] int currentDecoFps() const { return this->decoFps; }
	qint64 ticks = 0;
	bool decorNow = false;
	// Time since start(), like Qt's own drivers: QUnifiedTimer adds it to the time it had when the
	// driver started, so a clock that kept running while stopped made every animation started
	// after an idle pause jump straight to its end ("opens instantly").
	[[nodiscard]] qint64 elapsed() const override { return this->isRunning() && this->clock.isValid() ? this->clock.elapsed() : 0; }

protected:
	void start() override {
		this->clock.start();
		this->nextTickUs = 1000000LL / qMax(1, this->fps);
		QAnimationDriver::start();
		this->scheduleNext();
	}
	void stop() override {
		this->timer.stop();
		QAnimationDriver::stop();
	}

private:
	void scheduleNext() {
		if (!this->isRunning() || !this->clock.isValid()) return;
		const int activeFps = (this->decorNow && this->decoFps > 0 && this->decoFps < this->fps) ? this->decoFps : this->fps;
		const qint64 stepUs = 1000000LL / qMax(1, activeFps);
		const qint64 nowUs = this->clock.nsecsElapsed() / 1000;
		if (this->nextTickUs <= nowUs - stepUs) this->nextTickUs = nowUs + stepUs;
		const qint64 remUs = this->nextTickUs - nowUs;
		const int waitMs = qMax(1, static_cast<int>((remUs + 500) / 1000));
		this->timer.start(waitMs);
	}

	QElapsedTimer clock;
	QTimer timer;
	qint64 nextTickUs = 0;
	int fps = 60;
	int decoFps = 30;
};

CappedAnimationDriver* gDriver = nullptr;
bool gDriverInstalled = false;

// The animation tick alone does not cap frames: a change under a layer (layer.enabled,
// MultiEffect, ShaderEffectSource) asks for a second frame right after the first one, which Qt's
// vsync driver would fold into the next animation frame. The pacer holds each window's update
// requests to the frame interval (the decorative one while only endless loops run and nobody is
// using the window), so both land in the same frame.
class FramePacer: public QObject {
public:
	FramePacer() { this->clock.start(); }

	void noteInput() { this->lastInput.restart(); }
	[[nodiscard]] bool isInteracting() const { return this->lastInput.isValid() && this->lastInput.elapsed() < 500; }

	bool eventFilter(QObject* o, QEvent* e) override {
		switch (e->type()) {
		case QEvent::UpdateRequest: break;
		case QEvent::MouseMove:
		case QEvent::MouseButtonPress:
		case QEvent::MouseButtonRelease:
		case QEvent::Wheel:
		case QEvent::KeyPress:
		case QEvent::KeyRelease:
		case QEvent::TouchBegin:
		case QEvent::TouchUpdate:
			if (o->isWindowType()) this->lastInput.restart();
			return false;
		default: return false;
		}
		auto* w = qobject_cast<QQuickWindow*>(o);
		if (w == nullptr || gDriver == nullptr || !gDriverInstalled) return false;
		const qint64 now = this->clock.elapsed();
		const bool interacting = this->isInteracting();
		auto it = this->last.find(w);
		if (interacting) {
			if (it == this->last.end()) {
				this->last.insert(w, now);
				QObject::connect(w, &QObject::destroyed, this, [this, w] {
					this->last.remove(w);
					this->pending.remove(w);
				});
			} else {
				it.value() = now;
			}
			return false;
		}
		int fps = gDriver->decorNow ? gDriver->currentDecoFps() : gDriver->currentFps();
		qint64 interval = 1000 / qMax(1, fps);
		if (it == this->last.end()) {
			it = this->last.insert(w, now - interval);
			QObject::connect(w, &QObject::destroyed, this, [this, w] {
				this->last.remove(w);
				this->pending.remove(w);
			});
		}
		// 4 ms slack: timers and vblank delivery are not exact; never drop CappedAnimationDriver frames.
		const int minMs = qMax(1, static_cast<int>(interval) - 4);
		if (now - it.value() >= minMs) {
			it.value() = now;
			return false;
		}
		if (!this->pending.contains(w)) {
			this->pending.insert(w);
			QPointer<QQuickWindow> pw(w);
			const int delayMs = qMax(1, static_cast<int>(interval - (now - it.value())));
			QTimer::singleShot(delayMs, Qt::PreciseTimer, this, [this, pw, w] {
				this->pending.remove(w);
				if (pw) pw->requestUpdate();
			});
		}
		return true;
	}

	QElapsedTimer lastInput;

private:
	QElapsedTimer clock;
	QHash<QQuickWindow*, qint64> last;
	QSet<QQuickWindow*> pending;
};
FramePacer* gFramePacer = nullptr;
int gFpsSetting = -1;  // QMLHOST_MAX_FPS; -1 = automatic
int gConfigFpsCap = -1; // gpu-mode.json "qmlFpsCap"; -1 = "auto"
int gDecoSetting = -1; // QMLHOST_DECOR_FPS; -1 = automatic (the cap; 20 with battery saver)
int gActiveCapFps = -1;
bool gActiveDiscrete = false;
bool gVerifiedDiscrete = false;

// Windows Battery Saver / Energy Saver (SystemStatusFlag bit 0). Only then are animations reduced.
bool batterySaverOn() {
	SYSTEM_POWER_STATUS ps {};
	return GetSystemPowerStatus(&ps) && (ps.SystemStatusFlag & 1) != 0;
}

int decorFps(int fps) {
	if (gDecoSetting >= 0) return gDecoSetting > 0 ? qMin(gDecoSetting, fps) : fps;
	// Endless loops play at the full cap; battery saver slows them.
	return batterySaverOn() ? qMin(fps, 20) : fps;
}

int refreshRate() {
	QList<int> rates;
	EnumDisplayMonitors(
	    nullptr,
	    nullptr,
	    [](HMONITOR mon, HDC, LPRECT, LPARAM lp) -> BOOL {
		    MONITORINFOEXW mi {};
		    mi.cbSize = sizeof(mi);
		    if (!GetMonitorInfoW(mon, &mi)) return TRUE;
		    DEVMODEW dm {};
		    dm.dmSize = sizeof(dm);
		    if (EnumDisplaySettingsW(mi.szDevice, ENUM_CURRENT_SETTINGS, &dm) && dm.dmDisplayFrequency > 1) {
			    reinterpret_cast<QList<int>*>(lp)->append(static_cast<int>(dm.dmDisplayFrequency));
		    }
		    return TRUE;
	    },
	    reinterpret_cast<LPARAM>(&rates)
	);
	if (rates.isEmpty()) {
		DEVMODEW dm {};
		dm.dmSize = sizeof(dm);
		if (EnumDisplaySettingsW(nullptr, ENUM_CURRENT_SETTINGS, &dm) && dm.dmDisplayFrequency > 1) {
			rates.append(static_cast<int>(dm.dmDisplayFrequency));
		}
	}
	return maxRefreshRate(rates);
}

int wantedFps(QString* why) {
	return computeWantedFps(gFpsSetting, gConfigFpsCap, refreshRate(), batterySaverOn(), gActiveDiscrete, why);
}

void applyFrameCap(int fps, const QString& why, bool logAlways = false) {
	const int clamped = fps <= 0 ? 0 : fps;
	if (clamped == 0) {
		const bool changed = gDriverInstalled || gActiveCapFps != 0;
		if (gDriver != nullptr && gDriverInstalled) {
			gDriver->uninstall();
			gDriverInstalled = false;
			if (auto* loop = QSGRenderLoop::instance()) {
				if (auto* own = loop->animationDriver(); own != nullptr && own != gDriver) own->install();
			}
		}
		gActiveCapFps = 0;
		StatusWriter::setFpsCap(0);
		if (changed || logAlways)
			qCInfo(logPerf).noquote() << "animation frame cap off (" + why + "): animations advance every vsync";
		return;
	}
	const int dFps = decorFps(clamped);
	if (gDriver == nullptr) gDriver = new CappedAnimationDriver(clamped);
	const bool changed = !gDriverInstalled || clamped != gDriver->currentFps() || dFps != gDriver->currentDecoFps();
	gDriver->setFps(clamped, dFps);
	if (!gDriverInstalled) {
		if (auto* loop = QSGRenderLoop::instance()) {
			if (auto* own = loop->animationDriver(); own != nullptr && own != gDriver) own->uninstall();
		}
		gDriver->install();
		gDriverInstalled = true;
	}
	gActiveCapFps = clamped;
	StatusWriter::setFpsCap(clamped);
	if (changed || logAlways) {
		qCInfo(logPerf).noquote()
		    << QString("animation frame cap %1 fps, %2 fps for endless decorative loops (%3)").arg(clamped).arg(dFps).arg(why);
	}
}

void updateFrameCap() {
	if (gActiveCapFps < 0) return;
	QString why;
	auto fps = wantedFps(&why);
	applyFrameCap(fps, why, false);
}

void stateChanged() {
	if (gGovernor == nullptr) return;
	QMetaObject::invokeMethod(gGovernor, [] {
		gGovernor->resumeCheck(nullptr);
		gGovernor->scan();
		// Windows that come back into view: show their current state.
		for (auto* w: QGuiApplication::topLevelWindows())
			if (auto* qw = qobject_cast<QQuickWindow*>(w); qw != nullptr && qw->isVisible() && !idle::windowSuppressed(qw)) qw->update();
	}, Qt::QueuedConnection);
}

#ifndef DBT_DEVNODES_CHANGED
#define DBT_DEVNODES_CHANGED 0x0007
#endif
#ifndef DBT_DEVICEARRIVAL
#define DBT_DEVICEARRIVAL 0x8000
#endif
#ifndef DBT_DEVICEQUERYREMOVE
#define DBT_DEVICEQUERYREMOVE 0x8001
#endif
#ifndef DBT_DEVICEREMOVEPENDING
#define DBT_DEVICEREMOVEPENDING 0x8003
#endif
#ifndef DBT_DEVICEREMOVECOMPLETE
#define DBT_DEVICEREMOVECOMPLETE 0x8004
#endif
#ifndef DBT_DEVTYP_VOLUME
#define DBT_DEVTYP_VOLUME 0x00000002
#endif
#ifndef DBT_DEVTYP_DEVICEINTERFACE
#define DBT_DEVTYP_DEVICEINTERFACE 0x00000005
#endif

struct QmlHostDevBroadcastHdr {
	DWORD dbch_size;
	DWORD dbch_devicetype;
	DWORD dbch_reserved;
};

struct QmlHostDevBroadcastInterfaceW {
	DWORD dbcc_size;
	DWORD dbcc_devicetype;
	DWORD dbcc_reserved;
	GUID dbcc_classguid;
	wchar_t dbcc_name[1];
};

const GUID kDisplayAdapterGuid = {0x5b45201d, 0xf2f2, 0x4f3b, {0x85, 0xbb, 0x30, 0xff, 0x1f, 0x95, 0x35, 0x99}};

struct GpuConfigState {
	QString gpuMode = QStringLiteral("dgpu");
	bool forceIgpu = false;
	bool managedGpuPref = false;
	int qmlFpsCap = -1; // -1 = "auto", >= 0 = explicit cap (0 = uncapped/vsync)
};

int parseQmlFpsCap(const QJsonValue& v) {
	if (v.isDouble()) {
		const int n = qRound(v.toDouble(-1));
		return n >= 0 ? n : -1;
	}
	if (v.isString()) {
		const auto s = v.toString().trimmed().toLower();
		if (s.isEmpty() || s == QStringLiteral("auto")) return -1;
		bool ok = false;
		const int n = s.toInt(&ok);
		return (ok && n >= 0) ? n : -1;
	}
	return -1;
}

QString gpuCooldownPath() {
	auto id = qEnvironmentVariable("QMLHOST_SHELL_ID", QStringLiteral("global"));
	id.replace(QRegularExpression(QStringLiteral("[^A-Za-z0-9._-]")), QStringLiteral("_"));
	return QDir::temp().filePath(QStringLiteral("qmlhost-gpu-cooldown-%1.txt").arg(id));
}

void writeGpuCooldown(quint64 durationMs) {
	QFile f(gpuCooldownPath());
	if (f.open(QFile::WriteOnly | QFile::Truncate)) {
		f.write(QByteArray::number(GetTickCount64() + durationMs));
	}
}

bool hasActiveGpuCooldown() {
	QFile f(gpuCooldownPath());
	if (!f.open(QFile::ReadOnly)) return false;
	bool ok = false;
	auto until = f.readAll().trimmed().toULongLong(&ok);
	f.close();
	if (!ok || GetTickCount64() >= until) {
		QFile::remove(gpuCooldownPath());
		return false;
	}
	return true;
}

QString defaultGpuStateFilePath() {
	if (auto custom = qEnvironmentVariable("QMLHOST_GPU_STATE_FILE"); !custom.isEmpty()) return custom;
	auto local = qEnvironmentVariable("LOCALAPPDATA");
	if (local.isEmpty()) return {};
	return QDir::fromNativeSeparators(local) + QStringLiteral("/DesktopStudio/gpu-mode.json");
}

GpuConfigState readGpuConfig() {
	GpuConfigState st;
	auto sidecar = defaultGpuStateFilePath();
	if (!sidecar.isEmpty()) {
		QFile f(sidecar);
		if (f.open(QFile::ReadOnly)) {
			auto o = QJsonDocument::fromJson(f.readAll()).object();
			if (o.value(QStringLiteral("gpuMode")).toString() == QStringLiteral("igpu")) st.gpuMode = QStringLiteral("igpu");
			st.forceIgpu = o.value(QStringLiteral("forceIgpu")).toBool(false);
			st.managedGpuPref = o.value(QStringLiteral("managedGpuPref")).toBool(false);
			st.qmlFpsCap = parseQmlFpsCap(o.value(QStringLiteral("qmlFpsCap")));
			return st;
		}
	}
	// Fallback to layout.json when gpu-mode.json has not been written yet (unless QMLHOST_GPU_STATE_FILE was explicitly pointed elsewhere).
	if (!qEnvironmentVariableIsSet("QMLHOST_GPU_STATE_FILE")) {
		auto local = qEnvironmentVariable("LOCALAPPDATA");
		if (!local.isEmpty()) {
			QFile lf(QDir::fromNativeSeparators(local) + QStringLiteral("/DesktopStudio/layout.json"));
			if (lf.open(QFile::ReadOnly)) {
				auto o = QJsonDocument::fromJson(lf.readAll()).object();
				if (o.value(QStringLiteral("gpuMode")).toString() == QStringLiteral("igpu")) st.gpuMode = QStringLiteral("igpu");
				st.qmlFpsCap = parseQmlFpsCap(o.value(QStringLiteral("qmlFpsCap")));
			}
		}
	}
	return st;
}

bool sameLuid(const LUID& a, const LUID& b) {
	return a.LowPart == b.LowPart && a.HighPart == b.HighPart;
}

DxgiProbeResult probeDxgiAdapters(IDXGIFactory6* f6) {
	if (f6 == nullptr) return {};
	auto findByPref = [&](DXGI_GPU_PREFERENCE pref, quint32& outLow, qint32& outHigh, bool& ok) {
		ok = false;
		for (UINT i = 0; i < 8; ++i) {
			IDXGIAdapter1* a = nullptr;
			if (FAILED(f6->EnumAdapterByGpuPreference(i, pref, __uuidof(IDXGIAdapter1), reinterpret_cast<void**>(&a))) || a == nullptr)
				break;
			DXGI_ADAPTER_DESC1 d {};
			bool hw = SUCCEEDED(a->GetDesc1(&d)) && !(d.Flags & DXGI_ADAPTER_FLAG_SOFTWARE);
			a->Release();
			if (hw) {
				outLow = d.AdapterLuid.LowPart;
				outHigh = d.AdapterLuid.HighPart;
				ok = true;
				break;
			}
		}
	};
	bool havePrefMin = false;
	bool havePrefHigh = false;
	quint32 prefMinLow = 0, prefHighLow = 0;
	qint32 prefMinHigh = 0, prefHighHigh = 0;
	findByPref(DXGI_GPU_PREFERENCE_MINIMUM_POWER, prefMinLow, prefMinHigh, havePrefMin);
	findByPref(DXGI_GPU_PREFERENCE_HIGH_PERFORMANCE, prefHighLow, prefHighHigh, havePrefHigh);

	QList<AdapterDesc> hwAdapters;
	IDXGIAdapter1* a = nullptr;
	for (UINT i = 0; f6->EnumAdapters1(i, &a) != DXGI_ERROR_NOT_FOUND; ++i) {
		DXGI_ADAPTER_DESC1 d {};
		bool hw = SUCCEEDED(a->GetDesc1(&d)) && !(d.Flags & DXGI_ADAPTER_FLAG_SOFTWARE);
		a->Release();
		if (!hw) continue;
		hwAdapters.append({
		    static_cast<int>(i),
		    d.AdapterLuid.LowPart,
		    d.AdapterLuid.HighPart,
		    QString::fromWCharArray(d.Description),
		    static_cast<quint64>(d.DedicatedVideoMemory),
		});
	}
	return classifyAdapters(hwAdapters, havePrefMin, prefMinLow, prefMinHigh, havePrefHigh, prefHighLow, prefHighHigh);
}

bool canOpenAdapterIndex(IDXGIFactory6* f6, int index) {
	if (f6 == nullptr || index < 0) return false;
	IDXGIAdapter1* a = nullptr;
	if (FAILED(f6->EnumAdapters1(static_cast<UINT>(index), &a)) || a == nullptr) return false;
	ID3D11Device* dev = nullptr;
	HRESULT hr = D3D11CreateDevice(a, D3D_DRIVER_TYPE_UNKNOWN, nullptr, D3D11_CREATE_DEVICE_BGRA_SUPPORT,
	                               nullptr, 0, D3D11_SDK_VERSION, &dev, nullptr, nullptr);
	if (dev != nullptr) dev->Release();
	a->Release();
	return SUCCEEDED(hr);
}

bool currentAcPower();
extern bool gHasExplicitGpuEnv;

bool hasHealthyDiscreteAdapter() {
	// Keep the hybrid dGPU asleep on battery (see selectAdapter): probing it opens a D3D11
	// device, and RTX 50 laptop drivers can bugcheck during that device's deferred destruction.
	if (!gHasExplicitGpuEnv && !currentAcPower()) return false;
	IDXGIFactory6* f6 = nullptr;
	if (FAILED(CreateDXGIFactory1(__uuidof(IDXGIFactory6), reinterpret_cast<void**>(&f6))) || f6 == nullptr)
		return false;
	auto p = probeDxgiAdapters(f6);
	bool ok = p.haveDistinctDiscrete && canOpenAdapterIndex(f6, p.highIdx);
	f6->Release();
	return ok;
}

bool currentAcPower() {
	SYSTEM_POWER_STATUS ps {};
	return !GetSystemPowerStatus(&ps) || ps.ACLineStatus != 0;
}

QString gBootGpuMode = QStringLiteral("dgpu");
bool gBootForceIgpu = false;
bool gHasExplicitGpuEnv = false;
bool gLastDiscretePresent = false;
LUID gSelectedLuid {};
bool gHaveSelectedLuid = false;
LUID gProbedHighLuid {};
bool gHaveProbedDistinctDiscrete = false;
std::atomic<bool> gGpuHandoffRequested {false};
std::atomic<bool> gOnAcPower {true};
HWND gStateHwnd = nullptr;
HDEVNOTIFY gGpuDevNotify = nullptr;

void onD3d11AdapterVerified(const QString& actualName, LUID actualLuid) {
	static LUID lastLoggedLuid {};
	static bool haveLogged = false;
	const bool discrete = gHaveProbedDistinctDiscrete && sameLuid(actualLuid, gProbedHighLuid);
	gVerifiedDiscrete = discrete;
	gActiveDiscrete = discrete;
	if (!haveLogged || !sameLuid(lastLoggedLuid, actualLuid)) {
		haveLogged = true;
		lastLoggedLuid = actualLuid;
		qCInfo(logPerf).noquote()
		    << QString("D3D11 scenegraph verified adapter \"%1\" (luid 0x%2_0x%3, discrete=%4)")
		           .arg(actualName)
		           .arg(static_cast<quint32>(actualLuid.HighPart), 8, 16, QChar('0'))
		           .arg(actualLuid.LowPart, 8, 16, QChar('0'))
		           .arg(discrete ? QStringLiteral("true") : QStringLiteral("false"));
		if (gHaveSelectedLuid && !sameLuid(actualLuid, gSelectedLuid)) {
			qCWarning(logPerf).noquote()
			    << QString("D3D11 adapter mismatch: expected luid 0x%1_0x%2, got 0x%3_0x%4")
			           .arg(static_cast<quint32>(gSelectedLuid.HighPart), 8, 16, QChar('0'))
			           .arg(gSelectedLuid.LowPart, 8, 16, QChar('0'))
			           .arg(static_cast<quint32>(actualLuid.HighPart), 8, 16, QChar('0'))
			           .arg(actualLuid.LowPart, 8, 16, QChar('0'));
		}
	}
	updateFrameCap();
	StatusWriter::setGpuInfo(actualName, discrete, gActiveCapFps);
}

void requestGpuHandoff(const QString& why) {
	if (QCoreApplication::instance() == nullptr) return;
	if (gGpuHandoffRequested.exchange(true)) return;
	qCInfo(logPerf).noquote() << "GPU handoff requested (" + why + ") -> restarting core cleanly on updated adapter";
	QMetaObject::invokeMethod(QCoreApplication::instance(), [] {
		QCoreApplication::exit(ExitGpuSwitch);
	}, Qt::QueuedConnection);
}

void scheduleDiscreteReconnectCheck(int delayMs) {
	if (QCoreApplication::instance() == nullptr || gGpuHandoffRequested.load()) return;
	QMetaObject::invokeMethod(QCoreApplication::instance(), [delayMs] {
		for (int waitMs: {delayMs, delayMs + 3000}) {
			QTimer::singleShot(waitMs, QCoreApplication::instance(), [] {
				if (gGpuHandoffRequested.load() || gHasExplicitGpuEnv) return;
				auto cfg = readGpuConfig();
				if (cfg.gpuMode == QStringLiteral("dgpu") && !cfg.forceIgpu && !hasActiveGpuCooldown() &&
				    !gActiveDiscrete && hasHealthyDiscreteAdapter()) {
					requestGpuHandoff(QStringLiteral("discrete GPU became available"));
				}
			});
		}
	}, Qt::QueuedConnection);
}

LRESULT CALLBACK stateWndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
	if (msg == WM_DEVICECHANGE) {
		if (wp == DBT_DEVICEQUERYREMOVE || wp == DBT_DEVICEREMOVEPENDING || wp == DBT_DEVICEREMOVECOMPLETE ||
		    wp == DBT_DEVICEARRIVAL) {
			const auto* hdr = reinterpret_cast<const QmlHostDevBroadcastHdr*>(lp);
			if (hdr == nullptr || hdr->dbch_devicetype != DBT_DEVTYP_DEVICEINTERFACE ||
			    hdr->dbch_size < offsetof(QmlHostDevBroadcastInterfaceW, dbcc_name)) {
				return TRUE;
			}
			const auto* iface = reinterpret_cast<const QmlHostDevBroadcastInterfaceW*>(lp);
			if (!IsEqualGUID(iface->dbcc_classguid, kDisplayAdapterGuid)) {
				return TRUE;
			}
			if (wp == DBT_DEVICEARRIVAL) {
				scheduleDiscreteReconnectCheck(1400);
			} else {
				gLastDiscretePresent = false;
				writeGpuCooldown(5500);
				if (gActiveDiscrete) requestGpuHandoff(QStringLiteral("PnP display adapter remove"));
			}
		} else if (wp == DBT_DEVNODES_CHANGED) {
			const bool nowDiscrete = hasHealthyDiscreteAdapter();
			if (gActiveDiscrete && !nowDiscrete) {
				gLastDiscretePresent = false;
				writeGpuCooldown(5500);
				requestGpuHandoff(QStringLiteral("display adapter lost"));
			} else if (nowDiscrete != gLastDiscretePresent) {
				gLastDiscretePresent = nowDiscrete;
				if (nowDiscrete && !gActiveDiscrete) scheduleDiscreteReconnectCheck(1400);
			}
		}
		return TRUE;
	}
	if (msg == WM_QUERYENDSESSION) {
		if ((lp & ENDSESSION_CLOSEAPP) && gActiveDiscrete) {
			writeGpuCooldown(5500);
			requestGpuHandoff(QStringLiteral("Restart Manager GPU release"));
		}
		return TRUE;
	}
	if (msg == WM_POWERBROADCAST && wp == PBT_POWERSETTINGCHANGE) {
		auto* ps = reinterpret_cast<POWERBROADCAST_SETTING*>(lp);
		if (ps != nullptr && IsEqualGUID(ps->PowerSetting, GUID_CONSOLE_DISPLAY_STATE) && ps->DataLength >= sizeof(DWORD)) {
			auto v = *reinterpret_cast<const DWORD*>(ps->Data); // 0 off, 1 on, 2 dimmed
			bool off = v == 0;
			if (gState.displayOff.exchange(off) != off) {
				qCInfo(logPerf) << "display" << (off ? "off: pausing hidden animations" : "on");
				stateChanged();
			}
		}
		bool nowAc = currentAcPower();
		if (gOnAcPower.exchange(nowAc) != nowAc) {
			if (!nowAc) {
				writeGpuCooldown(5500);
				if (gActiveDiscrete) requestGpuHandoff(QStringLiteral("charger unplugged"));
			} else {
				scheduleDiscreteReconnectCheck(1800);
			}
		}
		QMetaObject::invokeMethod(QCoreApplication::instance(), [] { updateFrameCap(); }, Qt::QueuedConnection);
		return TRUE;
	}
	if (msg == WM_POWERBROADCAST && wp == PBT_APMPOWERSTATUSCHANGE) {
		bool nowAc = currentAcPower();
		if (gOnAcPower.exchange(nowAc) != nowAc) {
			if (!nowAc) {
				writeGpuCooldown(5500);
				if (gActiveDiscrete) requestGpuHandoff(QStringLiteral("charger unplugged"));
			} else {
				scheduleDiscreteReconnectCheck(1800);
			}
		}
		QMetaObject::invokeMethod(QCoreApplication::instance(), [] { updateFrameCap(); }, Qt::QueuedConnection);
		return TRUE;
	}
	if (msg == WM_SETTINGCHANGE || msg == WM_DISPLAYCHANGE) {
		if (msg == WM_DISPLAYCHANGE) scheduleDiscreteReconnectCheck(1400);
		QMetaObject::invokeMethod(QCoreApplication::instance(), [] { updateFrameCap(); }, Qt::QueuedConnection);
		return DefWindowProcW(hwnd, msg, wp, lp);
	}
	if (msg == WM_WTSSESSION_CHANGE) {
		bool locked = gState.sessionLocked.load();
		if (wp == WTS_SESSION_LOCK) locked = true;
		else if (wp == WTS_SESSION_UNLOCK) locked = false;
		if (gState.sessionLocked.exchange(locked) != locked) {
			qCInfo(logPerf) << "Windows session" << (locked ? "locked: pausing hidden animations" : "unlocked");
			stateChanged();
		}
		return 0;
	}
	return DefWindowProcW(hwnd, msg, wp, lp);
}

void installStateWindow() {
	if (gStateHwnd != nullptr) return;
	gOnAcPower.store(currentAcPower());
	WNDCLASSW wc {};
	wc.lpfnWndProc = stateWndProc;
	wc.hInstance = GetModuleHandleW(nullptr);
	wc.lpszClassName = L"QmlHostPerfState";
	RegisterClassW(&wc);
	// A hidden top-level window (not HWND_MESSAGE): WM_SETTINGCHANGE / WM_DISPLAYCHANGE are only
	// broadcast to top-level windows.
	auto* hwnd = CreateWindowExW(WS_EX_TOOLWINDOW, wc.lpszClassName, L"", WS_POPUP, 0, 0, 0, 0, nullptr, nullptr, wc.hInstance, nullptr);
	if (hwnd == nullptr) return;
	gStateHwnd = hwnd;
	RegisterPowerSettingNotification(hwnd, &GUID_CONSOLE_DISPLAY_STATE, DEVICE_NOTIFY_WINDOW_HANDLE);
	RegisterPowerSettingNotification(hwnd, &GUID_POWER_SAVING_STATUS, DEVICE_NOTIFY_WINDOW_HANDLE);
	RegisterPowerSettingNotification(hwnd, &GUID_ACDC_POWER_SOURCE, DEVICE_NOTIFY_WINDOW_HANDLE);
	{
		QmlHostDevBroadcastInterfaceW dbi {};
		dbi.dbcc_size = sizeof(dbi);
		dbi.dbcc_devicetype = DBT_DEVTYP_DEVICEINTERFACE;
		dbi.dbcc_classguid = kDisplayAdapterGuid;
		gGpuDevNotify = RegisterDeviceNotificationW(hwnd, &dbi, DEVICE_NOTIFY_WINDOW_HANDLE);
	}
	WTSRegisterSessionNotification(hwnd, NOTIFY_FOR_THIS_SESSION);
	// Started while Windows is locked: the notification only reports changes.
	WTSINFOEXW* info = nullptr;
	DWORD bytes = 0;
	if (WTSQuerySessionInformationW(WTS_CURRENT_SERVER_HANDLE, WTS_CURRENT_SESSION, WTSSessionInfoEx, reinterpret_cast<LPWSTR*>(&info), &bytes)
	    && info != nullptr) {
		if (info->Level == 1) gState.sessionLocked = info->Data.WTSInfoExLevel1.SessionFlags == WTS_SESSIONSTATE_LOCK;
		WTSFreeMemory(info);
	}
}

bool suppressedImpl(const QWindow* w) {
	if (gState.displayOff || gState.sessionLocked) return true;
	if (w->handle() == nullptr) return false;
	auto* hwnd = reinterpret_cast<HWND>(w->winId());
	// Game mode (gamemode.hpp): a full-screen app (borderless or exclusive) covers this window's monitor.
	if (gamemode::isMonitorFullscreen(MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST)))
		return true;
	// The shell's lock covers every screen; only its own surfaces (excluded from capture) show.
	if (sessionLockEngaged()) {
		DWORD affinity = 0;
		if (!GetWindowDisplayAffinity(hwnd, &affinity) || affinity != WDA_EXCLUDEFROMCAPTURE) return true;
	}
	BOOL cloaked = FALSE;
	if (SUCCEEDED(DwmGetWindowAttribute(hwnd, DWMWA_CLOAKED, &cloaked, sizeof(cloaked))) && cloaked) return true;
	return false;
}

} // namespace

// ---------------------------------------------------------------------------- public

int maxRefreshRate(const QList<int>& rates) {
	int maxHz = 0;
	bool found = false;
	for (int hz: rates) {
		if (hz <= 1) continue;
		if (!found || hz > maxHz) {
			maxHz = hz;
			found = true;
		}
	}
	return found ? qMax(30, maxHz) : 60;
}

QString selectAdapter(bool runMode) {
	gGpuHandoffRequested.store(false);
	gActiveDiscrete = false;
	gVerifiedDiscrete = false;
	gHaveSelectedLuid = false;
	gSelectedLuid = {};
	gHaveProbedDistinctDiscrete = false;
	gProbedHighLuid = {};
	gHasExplicitGpuEnv = qEnvironmentVariableIsSet("QMLHOST_GPU");
	auto envMode = qEnvironmentVariable("QMLHOST_GPU").trimmed().toLower();
	auto cfg = readGpuConfig();
	gConfigFpsCap = cfg.qmlFpsCap;
	bool forceIgpuOnce = qEnvironmentVariable("QMLHOST_FORCE_IGPU_ONCE") == QStringLiteral("1");
	gBootGpuMode = cfg.gpuMode;
	gBootForceIgpu = cfg.forceIgpu || forceIgpuOnce || hasActiveGpuCooldown();

	if (gHasExplicitGpuEnv && envMode == "default") {
		qunsetenv("QT_D3D_ADAPTER_INDEX");
		return "GPU: Windows default adapter (QMLHOST_GPU=default)";
	}

	IDXGIFactory6* f6 = nullptr;
	if (FAILED(CreateDXGIFactory1(__uuidof(IDXGIFactory6), reinterpret_cast<void**>(&f6))) || f6 == nullptr)
		return "GPU: DXGI 1.6 unavailable, Windows default adapter";

	bool numeric = false;
	int wantIndex = gHasExplicitGpuEnv ? envMode.toInt(&numeric) : -1;
	auto probe = probeDxgiAdapters(f6);
	gHaveProbedDistinctDiscrete = probe.haveDistinctDiscrete;
	gProbedHighLuid = LUID {static_cast<DWORD>(probe.highLuidLow), static_cast<LONG>(probe.highLuidHigh)};
	const bool wantHighMode =
	    !numeric && (gHasExplicitGpuEnv ? (envMode == "high") : (gBootGpuMode == QStringLiteral("dgpu") && !gBootForceIgpu));
	// D3D11CreateDevice on a disconnected/hybrid NVIDIA dGPU can power it up. On battery keep it
	// asleep (RTX 50 laptop drivers have a VIDEO_DXGKRNL_FATAL_ERROR 0x113/0x19 teardown bug);
	// plugging in re-checks through scheduleDiscreteReconnectCheck().
	const bool keepDgpuAsleep = !gHasExplicitGpuEnv && !currentAcPower();
	const bool mayUseDiscrete = wantHighMode && !keepDgpuAsleep;
	const bool discreteReady =
	    mayUseDiscrete && probe.haveDistinctDiscrete && canOpenAdapterIndex(f6, probe.highIdx);
	gLastDiscretePresent = discreteReady;

	int chosenIdx = -1;
	QString effectiveModeLabel;
	bool fallbackNote = false;
	if (numeric) {
		chosenIdx = wantIndex;
		effectiveModeLabel = envMode;
	} else {
		if (discreteReady) {
			chosenIdx = probe.highIdx;
			gActiveDiscrete = true;
			effectiveModeLabel = QStringLiteral("high");
		} else {
			chosenIdx = probe.minIdx;
			gActiveDiscrete = false;
			effectiveModeLabel = QStringLiteral("low");
			if (!gHasExplicitGpuEnv && gBootGpuMode == QStringLiteral("dgpu")) fallbackNote = true;
		}
	}

	// Never write HKCU\...\UserGpuPreferences for QmlHostCore.exe; clean up any stale managed/stock
	// entry so Windows never poisons DXGI EnumAdapterByGpuPreference.
	if (runMode && !qEnvironmentVariableIsSet("QMLHOST_NO_GPU_PREF")) {
		wchar_t exe[MAX_PATH] {};
		GetModuleFileNameW(nullptr, exe, MAX_PATH);
		HKEY key = nullptr;
		if (RegOpenKeyExW(HKEY_CURRENT_USER, L"Software\\Microsoft\\DirectX\\UserGpuPreferences", 0,
		                  KEY_QUERY_VALUE | KEY_SET_VALUE, &key) == ERROR_SUCCESS) {
			wchar_t existing[256] {};
			DWORD cb = sizeof(existing), type = 0;
			LONG q = RegQueryValueExW(key, exe, nullptr, &type, reinterpret_cast<BYTE*>(existing), &cb);
			if (q == ERROR_SUCCESS &&
			    (cfg.managedGpuPref || wcscmp(existing, L"GpuPreference=1;") == 0 || wcscmp(existing, L"GpuPreference=2;") == 0)) {
				RegDeleteValueW(key, exe);
			}
			RegCloseKey(key);
		}
	}

	QString result;
	if (chosenIdx >= 0) {
		IDXGIAdapter1* a = nullptr;
		if (SUCCEEDED(f6->EnumAdapters1(static_cast<UINT>(chosenIdx), &a)) && a != nullptr) {
			DXGI_ADAPTER_DESC1 d {};
			bool hw = SUCCEEDED(a->GetDesc1(&d)) && !(d.Flags & DXGI_ADAPTER_FLAG_SOFTWARE);
			a->Release();
			if (hw) {
				gSelectedLuid = d.AdapterLuid;
				gHaveSelectedLuid = true;
				if (probe.haveDistinctDiscrete && sameLuid(d.AdapterLuid, gProbedHighLuid)) gActiveDiscrete = true;
				qputenv("QT_D3D_ADAPTER_INDEX", QByteArray::number(chosenIdx));
				result = QString("GPU: adapter %1 \"%2\" (luid 0x%3_0x%4, QMLHOST_GPU=%5, gpuMode=%6%7%8)")
				             .arg(chosenIdx)
				             .arg(QString::fromWCharArray(d.Description))
				             .arg(static_cast<quint32>(d.AdapterLuid.HighPart), 8, 16, QChar('0'))
				             .arg(d.AdapterLuid.LowPart, 8, 16, QChar('0'))
				             .arg(effectiveModeLabel)
				             .arg(gBootGpuMode)
				             .arg(fallbackNote ? QStringLiteral(", fallback=igpu") : QString())
				             .arg(wantHighMode && keepDgpuAsleep ? QStringLiteral(", dGPU asleep on battery") : QString());
			}
		}
	}
	f6->Release();
	return result.isEmpty()
	           ? QString("GPU: no matching adapter for QMLHOST_GPU=%1 (gpuMode=%2), Windows default").arg(effectiveModeLabel, gBootGpuMode)
	           : result;
}

class SceneGraphErrorWatcher: public QObject {
public:
	explicit SceneGraphErrorWatcher(QObject* parent = nullptr): QObject(parent) {}
	bool eventFilter(QObject* watched, QEvent* event) override {
		const auto type = event->type();
		if (type == QEvent::PlatformSurface || type == QEvent::Show) {
			if (auto* qw = qobject_cast<QQuickWindow*>(watched); qw != nullptr) {
				if (type == QEvent::Show ||
				    static_cast<QPlatformSurfaceEvent*>(event)->surfaceEventType() == QPlatformSurfaceEvent::SurfaceCreated) {
					if (gHaveSelectedLuid && !qw->isSceneGraphInitialized() && qw->graphicsDevice().isNull()) {
						qw->setGraphicsDevice(QQuickGraphicsDevice::fromAdapter(gSelectedLuid.LowPart, gSelectedLuid.HighPart));
					}
					if (!this->hooked.contains(qw)) {
						this->hooked.insert(qw);
						QObject::connect(qw, &QObject::destroyed, this, [this, qw] { this->hooked.remove(qw); });
						QObject::connect(qw, &QQuickWindow::sceneGraphError, this, [](QQuickWindow::SceneGraphError, const QString& msg) {
							if (gActiveDiscrete) writeGpuCooldown(5500);
							requestGpuHandoff(QStringLiteral("sceneGraphError: ") + msg);
						});
						QObject::connect(qw, &QQuickWindow::sceneGraphInitialized, qw, [qw] {
							auto* ri = qw->rendererInterface();
							if (ri == nullptr || ri->graphicsApi() != QSGRendererInterface::Direct3D11) return;
							auto* dev = static_cast<ID3D11Device*>(ri->getResource(qw, QSGRendererInterface::DeviceResource));
							if (dev == nullptr) return;
							IDXGIDevice* dxgiDev = nullptr;
							if (FAILED(dev->QueryInterface(__uuidof(IDXGIDevice), reinterpret_cast<void**>(&dxgiDev))) || dxgiDev == nullptr) return;
							IDXGIAdapter* adapter = nullptr;
							if (SUCCEEDED(dxgiDev->GetAdapter(&adapter)) && adapter != nullptr) {
								DXGI_ADAPTER_DESC desc {};
								if (SUCCEEDED(adapter->GetDesc(&desc))) {
									const QString actualName = QString::fromWCharArray(desc.Description);
									const LUID actualLuid = desc.AdapterLuid;
									QMetaObject::invokeMethod(QCoreApplication::instance(), [actualName, actualLuid] {
										onD3d11AdapterVerified(actualName, actualLuid);
									}, Qt::QueuedConnection);
								}
								adapter->Release();
							}
							dxgiDev->Release();
						}, Qt::DirectConnection);
					}
				}
			}
		}
		return false;
	}

private:
	QSet<QQuickWindow*> hooked;
};

void reconcileGpuConfig() {
	if (gGpuHandoffRequested.load()) return;
	auto cfg = readGpuConfig();
	if (cfg.qmlFpsCap != gConfigFpsCap) {
		gConfigFpsCap = cfg.qmlFpsCap;
		updateFrameCap();
	}
	if (gHasExplicitGpuEnv) return;
	const bool cooldown = hasActiveGpuCooldown();
	const bool nowForce = cfg.forceIgpu || cooldown;
	if (cfg.gpuMode != gBootGpuMode) {
		requestGpuHandoff(QStringLiteral("gpuMode changed to ") + cfg.gpuMode);
		return;
	}
	if (nowForce && !gBootForceIgpu && gActiveDiscrete) {
		requestGpuHandoff(QStringLiteral("temporary iGPU fallback active"));
		return;
	}
	if (!nowForce && gBootForceIgpu) {
		gBootForceIgpu = false; // Check once when cooldown clears; subsequent reconnects are event-driven.
		if (cfg.gpuMode == QStringLiteral("dgpu") && !gActiveDiscrete && hasHealthyDiscreteAdapter()) {
			requestGpuHandoff(QStringLiteral("cooldown ended with discrete GPU online"));
		}
	}
}

void installGpuWatch() {
	if (QCoreApplication::instance() == nullptr) return;
	installStateWindow();
	QCoreApplication::instance()->installEventFilter(new SceneGraphErrorWatcher(QCoreApplication::instance()));

	// Watch gpu-mode.json / %LOCALAPPDATA%\DesktopStudio via QFileSystemWatcher (+ 3s fallback)
	// instead of polling JSON from disk every 500ms.
	const auto sidecar = defaultGpuStateFilePath();
	if (!sidecar.isEmpty()) {
		auto* watcher = new QFileSystemWatcher(QCoreApplication::instance());
		const QString dirPath = QFileInfo(sidecar).absolutePath();
		if (QFileInfo::exists(dirPath)) watcher->addPath(dirPath);
		if (QFileInfo::exists(sidecar)) watcher->addPath(sidecar);
		auto onFsChanged = [watcher, sidecar]() {
			if (QFileInfo::exists(sidecar) && !watcher->files().contains(sidecar)) watcher->addPath(sidecar);
			reconcileGpuConfig();
		};
		QObject::connect(watcher, &QFileSystemWatcher::fileChanged, QCoreApplication::instance(), onFsChanged);
		QObject::connect(watcher, &QFileSystemWatcher::directoryChanged, QCoreApplication::instance(), onFsChanged);
	}

	auto* cfgFallbackTimer = new QTimer(QCoreApplication::instance());
	cfgFallbackTimer->setInterval(3000);
	cfgFallbackTimer->setTimerType(Qt::CoarseTimer);
	QObject::connect(cfgFallbackTimer, &QTimer::timeout, [] { reconcileGpuConfig(); });
	cfgFallbackTimer->start();

	auto* watchTimer = new QTimer(QCoreApplication::instance());
	watchTimer->setInterval(1000);
	watchTimer->setTimerType(Qt::CoarseTimer);
	QObject::connect(watchTimer, &QTimer::timeout, [] {
		if (gGpuHandoffRequested.load()) return;

		// Check active QQuickWindow D3D11 devices for DXGI_ERROR_DEVICE_REMOVED / RESET.
		for (auto* w: QGuiApplication::allWindows()) {
			auto* qw = qobject_cast<QQuickWindow*>(w);
			if (qw == nullptr || !qw->isVisible()) continue;
			if (auto* ri = qw->rendererInterface(); ri != nullptr && ri->graphicsApi() == QSGRendererInterface::Direct3D11) {
				auto* dev = static_cast<ID3D11Device*>(ri->getResource(qw, QSGRendererInterface::DeviceResource));
				if (dev != nullptr && dev->GetDeviceRemovedReason() != S_OK) {
					if (gActiveDiscrete) writeGpuCooldown(5500);
					requestGpuHandoff(QStringLiteral("D3D11 device removed"));
					return;
				}
			}
		}
	});
	watchTimer->start();
}

void ensureGovernor() {
	if (gGovernor == nullptr) gGovernor = new Governor();
}

int governorScan() {
	ensureGovernor();
	gGovernor->resumeCheck(nullptr);
	return gGovernor->scan();
}

void suppressionChanged() { stateChanged(); }

int governorPausedCount() { return gGovernor != nullptr ? static_cast<int>(gGovernor->entries.size()) : 0; }

void noteUserInput() {
	if (gFramePacer != nullptr) gFramePacer->noteInput();
}

DxgiProbeResult classifyAdapters(
    const QList<AdapterDesc>& hwAdapters,
    bool havePrefMin,
    quint32 prefMinLow,
    qint32 prefMinHigh,
    bool havePrefHigh,
    quint32 prefHighLow,
    qint32 prefHighHigh) {
	DxgiProbeResult r;
	if (hwAdapters.isEmpty()) return r;

	auto assignMin = [&](const AdapterDesc& a) {
		r.minIdx = a.index;
		r.minLuidLow = a.luidLow;
		r.minLuidHigh = a.luidHigh;
		r.minName = a.name;
	};
	auto assignHigh = [&](const AdapterDesc& a) {
		r.highIdx = a.index;
		r.highLuidLow = a.luidLow;
		r.highLuidHigh = a.luidHigh;
		r.highName = a.name;
	};

	if (hwAdapters.size() == 1) {
		assignMin(hwAdapters[0]);
		assignHigh(hwAdapters[0]);
		r.haveDistinctDiscrete = false;
		return r;
	}

	auto findByLuid = [&](quint32 low, qint32 high) -> const AdapterDesc* {
		for (const auto& a: hwAdapters) {
			if (a.luidLow == low && a.luidHigh == high) return &a;
		}
		return nullptr;
	};

	const AdapterDesc* prefMin = havePrefMin ? findByLuid(prefMinLow, prefMinHigh) : nullptr;
	const AdapterDesc* prefHigh = havePrefHigh ? findByLuid(prefHighLow, prefHighHigh) : nullptr;
	const bool prefsDistinct = prefMin != nullptr && prefHigh != nullptr &&
	                           (prefMin->luidLow != prefHigh->luidLow || prefMin->luidHigh != prefHigh->luidHigh);

	if (prefsDistinct) {
		assignMin(*prefMin);
		assignHigh(*prefHigh);
		r.haveDistinctDiscrete = true;
		return r;
	}

	// UserGpuPreferences poisoning (both preferences return identical LUID) or missing/failed DXGI 1.6 query:
	// fall back to DedicatedVideoMemory ranking across all hardware adapters.
	const AdapterDesc* minAd = &hwAdapters[0];
	const AdapterDesc* maxAd = &hwAdapters[0];
	for (int k = 1; k < hwAdapters.size(); ++k) {
		if (hwAdapters[k].dedicatedVram < minAd->dedicatedVram) minAd = &hwAdapters[k];
		if (hwAdapters[k].dedicatedVram >= maxAd->dedicatedVram) maxAd = &hwAdapters[k];
	}
	assignMin(*minAd);
	assignHigh(*maxAd);
	r.haveDistinctDiscrete = (r.minIdx >= 0 && r.highIdx >= 0 && (r.minLuidLow != r.highLuidLow || r.minLuidHigh != r.highLuidHigh));
	return r;
}

int computeWantedFps(
    int envFps,
    int cfgFpsCap,
    int panelRefresh,
    bool batterySaver,
    bool activeDiscrete,
    QString* why) {
	if (envFps >= 0) {
		if (why) *why = QString("QMLHOST_MAX_FPS=%1").arg(envFps);
		return envFps;
	}
	if (cfgFpsCap >= 0) {
		if (cfgFpsCap == 0) {
			if (why) *why = QStringLiteral("qmlFpsCap=0 (uncapped)");
			return 0;
		}
		const int capped = qBound(1, cfgFpsCap, 240);
		if (why) *why = QString("qmlFpsCap=%1").arg(capped);
		return capped;
	}
	const int hz = qMax(1, panelRefresh);
	int fps = qMin(60, hz);
	if (batterySaver) fps = qMin(fps, 30);
	if (why) {
		*why = QString("%1 Hz display, %2%3")
		           .arg(hz)
		           .arg(activeDiscrete ? QStringLiteral("dGPU") : QStringLiteral("iGPU"))
		           .arg(batterySaver ? QStringLiteral(", battery saver") : QString());
	}
	return fps;
}

void installRun(int reportSeconds) {
	if (!qEnvironmentVariableIsSet("QMLHOST_NO_IDLE_SUPPRESS")) idle::setSuppressionProvider(suppressedImpl);
	installStateWindow();
	// Frame cap (QMLHOST_MAX_FPS: 0 = every vsync, as Qt does by default).
	if (qEnvironmentVariableIsSet("QMLHOST_MAX_FPS")) gFpsSetting = qEnvironmentVariableIntValue("QMLHOST_MAX_FPS");
	if (qEnvironmentVariableIsSet("QMLHOST_DECOR_FPS")) gDecoSetting = qEnvironmentVariableIntValue("QMLHOST_DECOR_FPS");
	gConfigFpsCap = readGpuConfig().qmlFpsCap;
	if (!qEnvironmentVariableIsSet("QMLHOST_NO_FRAME_PACER") && gFramePacer == nullptr) {
		gFramePacer = new FramePacer();
		QCoreApplication::instance()->installEventFilter(gFramePacer);
	}
	{
		QString why;
		const int fps = wantedFps(&why);
		applyFrameCap(fps, why, true);
	}
	ensureGovernor();
	if (!qEnvironmentVariableIsSet("QMLHOST_NO_IDLE_GOVERNOR")) gGovernor->startTimer();
	if (reportSeconds > 0 || logPerf().isDebugEnabled()) new Reporter(reportSeconds);
	// Exclusive full-screen D3D apps and presentation mode cover our windows.
	auto* fs = new QTimer(QCoreApplication::instance());
	fs->setInterval(3000);
	fs->setTimerType(Qt::CoarseTimer);
	QObject::connect(fs, &QTimer::timeout, [] {
		QUERY_USER_NOTIFICATION_STATE s {};
		if (FAILED(SHQueryUserNotificationState(&s))) return;
		bool full = s == QUNS_RUNNING_D3D_FULL_SCREEN || s == QUNS_PRESENTATION_MODE;
		if (gState.exclusiveFullscreen.exchange(full) != full) {
			qCInfo(logPerf) << "exclusive full-screen app" << (full ? "started: pausing hidden animations" : "ended");
			stateChanged();
		}
	});
	fs->start();
	// Shell lock engaged / released: other windows are covered / uncovered.
	auto* lk = new QTimer(QCoreApplication::instance());
	lk->setInterval(1000);
	lk->setTimerType(Qt::CoarseTimer);
	QObject::connect(lk, &QTimer::timeout, [last = false]() mutable {
		bool now = sessionLockEngaged();
		if (now != last) {
			last = now;
			stateChanged();
		}
	});
	lk->start();
}

QJsonObject idleProbe(int ms, const std::function<void(int)>& step) {
	const int stepMs = 16;
	auto windows = [] {
		QList<QQuickWindow*> out;
		for (auto* w: QGuiApplication::allWindows())
			if (auto* qw = qobject_cast<QQuickWindow*>(w); qw != nullptr && windowWanted(qw)) out << qw;
		return out;
	};
	auto phase = [&](bool governor) {
		QHash<QQuickWindow*, int> frames;
		QHash<QQuickWindow*, QHash<QString, int>> dirty;
		int steps = 0;
		for (int t = 0; t < ms; t += stepMs, steps++) {
			step(stepMs);
			if (governor && gGovernor != nullptr) {
				gGovernor->resumeCheck(nullptr);
				if (steps % 30 == 0) gGovernor->scan();
			}
			for (auto* w: windows()) {
				auto* wd = QQuickWindowPrivate::get(w);
				if (wd->dirtyItemList == nullptr) continue;
				frames[w]++;
				int n = 0;
				while (auto* it = wd->dirtyItemList) {
					auto* d = QQuickItemPrivate::get(it);
					if (n++ < 40) dirty[w][describe(it) + " [" + d->dirtyToString() + "]"]++;
					d->dirtyAttributes = 0;
					d->removeFromDirtyList();
				}
			}
		}
		QJsonArray out;
		int total = 0;
		for (auto* w: windows()) {
			QJsonObject o;
			o["window"] = describeWindow(w);
			o["frames"] = frames.value(w);
			o["fps"] = frames.value(w) * 1000.0 / qMax(1, ms);
			total += frames.value(w);
			QList<QPair<int, QString>> top;
			const auto& dm = dirty[w];
			for (auto d = dm.cbegin(); d != dm.cend(); ++d) top.append({d.value(), d.key()});
			std::sort(top.begin(), top.end(), [](const auto& a, const auto& b) { return a.first > b.first; });
			QJsonArray items;
			for (int i = 0; i < qMin(12, static_cast<int>(top.size())); i++) items.append(QString("%1x %2").arg(top[i].first).arg(top[i].second));
			o["dirty"] = items;
			out.append(o);
		}
		QJsonObject r;
		r["windows"] = out;
		r["frames"] = total;
		return r;
	};

	QJsonObject result;
	result["ms"] = ms;
	// Settle the post-capture state first (the capture synced every window).
	step(stepMs);
	result["ungoverned"] = phase(false);
	ensureGovernor();
	auto pausedNow = gGovernor->scan();
	QJsonArray paused;
	for (auto it = gGovernor->entries.cbegin(); it != gGovernor->entries.cend(); ++it) paused.append(describe(it.key()));
	result["paused"] = paused;
	result["pausedCount"] = pausedNow;
	result["governed"] = phase(true);
	return result;
}

bool driverRestartCheck(QString* detail) {
	// The frame-capped driver after an idle pause (stopped, no animations): a new 600 ms
	// animation must be about 150 ms in after 150 ms, not finished.
	auto* d = new CappedAnimationDriver(60);
	d->install();
	QEventLoop loop;
	auto wait = [&loop](int ms) {
		QTimer::singleShot(ms, &loop, &QEventLoop::quit);
		loop.exec();
	};
	bool ok = true;
	QStringList parts;
	for (int round = 0; round < 2; round++) {
		wait(round == 0 ? 300 : 500); // idle: the driver stops
		QVariantAnimation a;
		a.setStartValue(0.0);
		a.setEndValue(1.0);
		a.setDuration(600);
		a.start();
		wait(150);
		auto v = a.currentValue().toDouble();
		bool running = a.state() == QAbstractAnimation::Running;
		a.stop();
		parts << QString("round %1: %2 at 150 ms%3").arg(round + 1).arg(v, 0, 'f', 2).arg(running ? "" : " (finished)");
		ok = ok && running && v > 0.02 && v < 0.7;
	}
	// QML's Timer is a QPauseAnimation on the same clock: after an idle pause a 600 ms timer
	// must not fire at once (caelestia's OSD hideDelay did: it flashed open and shut).
	wait(500);
	QPauseAnimation pause(600);
	bool fired = false;
	QObject::connect(&pause, &QAbstractAnimation::finished, [&fired] { fired = true; });
	pause.start();
	wait(150);
	bool early = fired;
	wait(700);
	parts << QString("timer: %1 at 150 ms, %2 at 850 ms").arg(early ? "fired" : "pending", fired ? "fired" : "pending");
	ok = ok && !early && fired;
	d->uninstall();
	delete d;
	if (detail) *detail = parts.join("; ");
	return ok;
}

bool gpuAdapterCheck(QString* detail) {
	const QByteArray oldIdx = qgetenv("QT_D3D_ADAPTER_INDEX");
	const bool hadIdx = qEnvironmentVariableIsSet("QT_D3D_ADAPTER_INDEX");
	const QByteArray oldGpu = qgetenv("QMLHOST_GPU");
	const bool hadGpu = qEnvironmentVariableIsSet("QMLHOST_GPU");
	const QByteArray oldState = qgetenv("QMLHOST_GPU_STATE_FILE");
	const bool hadState = qEnvironmentVariableIsSet("QMLHOST_GPU_STATE_FILE");
	const QByteArray oldNoPref = qgetenv("QMLHOST_NO_GPU_PREF");
	const bool hadNoPref = qEnvironmentVariableIsSet("QMLHOST_NO_GPU_PREF");

	auto tmpPath = QDir::temp().filePath(QStringLiteral("qmlhost-selftest-gpu-%1.json").arg(GetCurrentProcessId()));
	qunsetenv("QT_D3D_ADAPTER_INDEX");
	qunsetenv("QMLHOST_GPU");
	qputenv("QMLHOST_GPU_STATE_FILE", tmpPath.toUtf8());
	qputenv("QMLHOST_NO_GPU_PREF", "1");

	auto writeMode = [&](const QByteArray& json) {
		QFile f(tmpPath);
		if (f.open(QFile::WriteOnly | QFile::Truncate)) f.write(json);
	};

	QFile::remove(tmpPath);
	qunsetenv("QT_D3D_ADAPTER_INDEX");
	auto defLine = selectAdapter(false);
	bool defOk = defLine.contains("gpuMode=dgpu") && qEnvironmentVariableIsSet("QT_D3D_ADAPTER_INDEX");

	writeMode("{\"gpuMode\":\"igpu\"}");
	qunsetenv("QT_D3D_ADAPTER_INDEX");
	auto igpuLine = selectAdapter(false);
	bool igpuOk = igpuLine.contains("gpuMode=igpu") && qEnvironmentVariableIsSet("QT_D3D_ADAPTER_INDEX");

	writeMode("{\"gpuMode\":\"dgpu\"}");
	qunsetenv("QT_D3D_ADAPTER_INDEX");
	auto dgpuLine = selectAdapter(false);
	bool dgpuOk = dgpuLine.contains("gpuMode=dgpu") && qEnvironmentVariableIsSet("QT_D3D_ADAPTER_INDEX");

	writeMode("{\"gpuMode\":\"dgpu\",\"forceIgpu\":true}");
	qunsetenv("QT_D3D_ADAPTER_INDEX");
	auto forcedLine = selectAdapter(false);
	bool forcedOk = forcedLine.contains("gpuMode=dgpu") && forcedLine.contains("QMLHOST_GPU=low") && !gActiveDiscrete;

	QFile::remove(tmpPath);
	if (hadIdx) qputenv("QT_D3D_ADAPTER_INDEX", oldIdx); else qunsetenv("QT_D3D_ADAPTER_INDEX");
	if (hadGpu) qputenv("QMLHOST_GPU", oldGpu); else qunsetenv("QMLHOST_GPU");
	if (hadState) qputenv("QMLHOST_GPU_STATE_FILE", oldState); else qunsetenv("QMLHOST_GPU_STATE_FILE");
	if (hadNoPref) qputenv("QMLHOST_NO_GPU_PREF", oldNoPref); else qunsetenv("QMLHOST_NO_GPU_PREF");

	if (detail) *detail = defLine + " | " + igpuLine + " | " + dgpuLine + " | " + forcedLine;
	return defOk && igpuOk && dgpuOk && forcedOk;
}

bool noteUserInputCheck(QString* detail) {
	// Safe no-op when FramePacer is not installed.
	FramePacer* prev = gFramePacer;
	gFramePacer = nullptr;
	noteUserInput();

	FramePacer pacer;
	gFramePacer = &pacer;
	const bool before = pacer.isInteracting();
	noteUserInput();
	const bool after = pacer.isInteracting();
	gFramePacer = prev;

	if (detail) {
		*detail = QString("before=%1, after=%2").arg(before ? "true" : "false", after ? "true" : "false");
	}
	return !before && after;
}

} // namespace qmlhost::perf
