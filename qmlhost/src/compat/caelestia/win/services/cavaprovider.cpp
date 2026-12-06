#include "cavaprovider.hpp"

#include <qloggingcategory.h>

#include <algorithm>

#include "dsaudiofeed.hpp"

namespace {
Q_LOGGING_CATEGORY(lcCava, "caelestia.services.cava", QtInfoMsg)
} // namespace

namespace caelestia::shell::services {

CavaProvider::CavaProvider(QObject* parent)
    : Service(parent) {
	m_timer.setInterval(16);
	m_timer.setTimerType(Qt::PreciseTimer);
	connect(&m_timer, &QTimer::timeout, this, &CavaProvider::poll);
	// Render mode has no refs before the capture; fill once so --fake-data shows bars.
	poll();
}

int CavaProvider::bars() const { return m_bars; }

void CavaProvider::setBars(int bars) {
	if (bars < 0) {
		qCWarning(lcCava) << "setBars: bars must be greater than 0. Setting to 0.";
		bars = 0;
	}
	if (m_bars == bars) return;
	m_bars = bars;
	m_values.resize(bars, 0.0);
	emit barsChanged();
	poll();
	emit valuesChanged();
}

QVector<double> CavaProvider::values() const { return m_values; }

void CavaProvider::start() { m_timer.start(); }
void CavaProvider::stop() { m_timer.stop(); }

void CavaProvider::poll() {
	auto bars = dsaudio::bandsToBars(dsaudio::readFrame(), m_bars);
	// Upstream applies cava's "monstercat" smoothing; keep the same look.
	const double inv = 1.0 / 1.5;
	QVector<double> values(m_bars);
	double carry = 0.0;
	for (int i = 0; i < m_bars; ++i) {
		carry = std::max(bars[i], carry * inv);
		values[i] = carry;
	}
	carry = 0.0;
	for (int i = m_bars - 1; i >= 0; --i) {
		carry = std::max(bars[i], carry * inv);
		values[i] = std::max(values[i], carry);
	}
	if (values != m_values) {
		m_values = std::move(values);
		emit valuesChanged();
	}
}

} // namespace caelestia::shell::services
