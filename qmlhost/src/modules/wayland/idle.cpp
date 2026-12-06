#include "idle.hpp"

#include <algorithm>

#include <windows.h>

#include "modules/support/stubhost.hpp"

namespace qmlhost::wayland {

namespace {
int gActiveInhibitors = 0; // GUI thread only

void applyExecutionState() {
	if (stubConfig().renderMode) return;
	if (gActiveInhibitors > 0) SetThreadExecutionState(ES_CONTINUOUS | ES_SYSTEM_REQUIRED | ES_DISPLAY_REQUIRED);
	else SetThreadExecutionState(ES_CONTINUOUS);
}
} // namespace

// ---- IdleInhibitor ----------------------------------------------------------------------

IdleInhibitor::~IdleInhibitor() {
	if (this->mActive) {
		this->mActive = false;
		gActiveInhibitors--;
		applyExecutionState();
	}
}

int IdleInhibitor::activeCount() { return gActiveInhibitors; }

void IdleInhibitor::setEnabled(bool enabled) {
	if (enabled == this->mEnabled) return;
	this->mEnabled = enabled;
	emit this->enabledChanged();
	this->update();
}

void IdleInhibitor::setWindow(QObject* window) {
	if (window == this->mWindow) return;
	if (this->mWindow) QObject::disconnect(this->mWindow, &QObject::destroyed, this, nullptr);
	this->mWindow = window;
	if (window) {
		QObject::connect(window, &QObject::destroyed, this, [this] {
			this->mWindow = nullptr;
			emit this->windowChanged();
			this->update();
		});
	}
	emit this->windowChanged();
	this->update();
}

void IdleInhibitor::update() {
	bool want = this->mEnabled && this->mWindow != nullptr;
	if (want == this->mActive) return;
	this->mActive = want;
	gActiveInhibitors += want ? 1 : -1;
	applyExecutionState();
}

// ---- IdleMonitor ------------------------------------------------------------------------

IdleMonitor::IdleMonitor(QObject* parent): QObject(parent) {
	this->mTimer.setSingleShot(true);
	this->mTimer.setTimerType(Qt::CoarseTimer);
	QObject::connect(&this->mTimer, &QTimer::timeout, this, &IdleMonitor::check);
	QTimer::singleShot(0, this, &IdleMonitor::check);
}

quint64 IdleMonitor::idleMs() {
	LASTINPUTINFO lii {};
	lii.cbSize = sizeof(lii);
	if (!GetLastInputInfo(&lii)) return 0;
	// Both are GetTickCount() based; unsigned 32-bit subtraction handles the 49.7-day wrap.
	return static_cast<quint64>(static_cast<DWORD>(GetTickCount() - lii.dwTime));
}

void IdleMonitor::setEnabled(bool enabled) {
	if (enabled == this->mEnabled) return;
	this->mEnabled = enabled;
	emit this->enabledChanged();
	this->check();
}

void IdleMonitor::setTimeout(qreal timeout) {
	if (timeout == this->mTimeout) return;
	this->mTimeout = timeout;
	emit this->timeoutChanged();
	this->check();
}

void IdleMonitor::setRespectInhibitors(bool respect) {
	if (respect == this->mRespectInhibitors) return;
	this->mRespectInhibitors = respect;
	emit this->respectInhibitorsChanged();
	this->check();
}

void IdleMonitor::check() {
	bool idle = false;
	int next = -1;
	if (this->mEnabled && !stubConfig().renderMode) {
		auto timeoutMs = static_cast<qint64>(std::max<qreal>(0, this->mTimeout) * 1000.0);
		auto idleFor = static_cast<qint64>(IdleMonitor::idleMs());
		bool inhibited = this->mRespectInhibitors && IdleInhibitor::activeCount() > 0;
		idle = !inhibited && idleFor >= timeoutMs;
		if (idle || inhibited) next = 250;
		else next = static_cast<int>(std::clamp<qint64>(timeoutMs - idleFor + 20, 250, 5000));
		if (inhibited) next = 1000;
	}
	if (idle != this->mIdle) {
		this->mIdle = idle;
		emit this->isIdleChanged();
	}
	if (next > 0) this->mTimer.start(next);
	else this->mTimer.stop();
}

} // namespace qmlhost::wayland
