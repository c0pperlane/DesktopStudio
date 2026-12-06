#pragma once
// Windows BeatTracker: same QML API as upstream (bpm, beat(bpm)); upstream runs aubio's tempo
// detector on the PipeWire feed. Here a small onset detector runs on Desktop Studio's
// visualiser bands (dsaudiofeed.hpp): bass-energy flux peaks, BPM from the median interval.
// Silent (bpm stays at the default) when no Media.exe publishes audio.

#include <qelapsedtimer.h>
#include <qqmlintegration.h>
#include <qtimer.h>

#include "service.hpp"

namespace caelestia::shell::services {

using smpl_t = float;

class BeatTracker : public Service {
    Q_OBJECT
    QML_ELEMENT

    Q_PROPERTY(float bpm READ bpm NOTIFY bpmChanged)

public:
    explicit BeatTracker(QObject* parent = nullptr);

    [[nodiscard]] float bpm() const;

signals:
    void bpmChanged();
    void beat(float bpm);

private:
    void start() override;
    void stop() override;
    void poll();

    QTimer m_timer;
    QElapsedTimer m_clock;
    float m_bpm = 120.0F;
    double m_prevEnergy = 0.0;
    double m_fluxAvg = 0.0;
    qint64 m_lastBeat = -1;
    QList<qint64> m_intervals;
};

} // namespace caelestia::shell::services
