#include "beattracker.hpp"

#include <algorithm>

#include "dsaudiofeed.hpp"

namespace caelestia::shell::services {

BeatTracker::BeatTracker(QObject* parent)
    : Service(parent) {
	m_timer.setInterval(16);
	connect(&m_timer, &QTimer::timeout, this, &BeatTracker::poll);
}

float BeatTracker::bpm() const { return m_bpm; }

void BeatTracker::start() {
	m_clock.start();
	m_timer.start();
}

void BeatTracker::stop() { m_timer.stop(); }

void BeatTracker::poll() {
	const auto frame = dsaudio::readFrame();
	if (!frame.live) return;
	double energy = 0;
	for (size_t i = 0; i < 6; i++) energy += frame.bands[i] / 255.0; // bass bands
	const double flux = std::max(0.0, energy - m_prevEnergy);
	m_prevEnergy = energy;
	m_fluxAvg = m_fluxAvg * 0.95 + flux * 0.05;

	const qint64 now = m_clock.elapsed();
	if (flux > 0.3 && flux > m_fluxAvg * 2.5 && (m_lastBeat < 0 || now - m_lastBeat > 250)) {
		if (m_lastBeat >= 0) {
			const qint64 interval = now - m_lastBeat;
			if (interval < 2000) {
				m_intervals.append(interval);
				if (m_intervals.size() > 16) m_intervals.removeFirst();
				auto sorted = m_intervals;
				std::ranges::sort(sorted);
				const auto median = static_cast<float>(sorted.at(sorted.size() / 2));
				const float bpm = std::clamp(60000.0F / median, 60.0F, 200.0F);
				if (!qFuzzyCompare(bpm + 1.0F, m_bpm + 1.0F)) {
					m_bpm = bpm;
					emit bpmChanged();
				}
			}
		}
		m_lastBeat = now;
		emit beat(m_bpm);
	}
}

} // namespace caelestia::shell::services
