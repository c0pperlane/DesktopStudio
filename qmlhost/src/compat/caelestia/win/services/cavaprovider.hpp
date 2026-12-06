#pragma once
// Windows CavaProvider: same QML API as upstream (bars, values in [0, 1]); the samples come
// from Desktop Studio's visualiser feed (dsaudiofeed.hpp) instead of PipeWire + libcava.

#include <qqmlintegration.h>
#include <qtimer.h>

#include "service.hpp"

namespace caelestia::shell::services {

class CavaProvider : public Service {
    Q_OBJECT
    QML_ELEMENT

    Q_PROPERTY(int bars READ bars WRITE setBars NOTIFY barsChanged)
    Q_PROPERTY(QVector<double> values READ values NOTIFY valuesChanged)

public:
    explicit CavaProvider(QObject* parent = nullptr);

    [[nodiscard]] int bars() const;
    void setBars(int bars);
    [[nodiscard]] QVector<double> values() const;

signals:
    void barsChanged();
    void valuesChanged();

private:
    void start() override;
    void stop() override;
    void poll();

    QTimer m_timer;
    int m_bars = 0;
    QVector<double> m_values;
};

} // namespace caelestia::shell::services
