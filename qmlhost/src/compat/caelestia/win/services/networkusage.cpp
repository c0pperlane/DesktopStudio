// Windows NetworkUsage (upstream reads /proc/net/dev). Sums the byte counters of physical,
// connected interfaces from GetIfTable2 (loopback, tunnels and filter/virtual layers skipped).
#include "networkusage.hpp"

#include <winsock2.h>
// winsock2 before ws2ipdef/iphlpapi (GetIfTable2 lives in netioapi.h, pulled in by iphlpapi.h)
#include <ws2ipdef.h>
#include <iphlpapi.h>

namespace caelestia::shell::services {

NetworkUsage::NetworkUsage(QObject* parent)
    : TickingService(parent)
    , m_downloadBuffer(new CircularBuffer(this))
    , m_uploadBuffer(new CircularBuffer(this)) {
	m_downloadBuffer->setCapacity(m_historyLength + 1);
	m_uploadBuffer->setCapacity(m_historyLength + 1);
}

qreal NetworkUsage::downloadSpeed() const { return m_downloadSpeed; }
qreal NetworkUsage::uploadSpeed() const { return m_uploadSpeed; }
qreal NetworkUsage::downloadTotal() const { return m_downloadTotal; }
qreal NetworkUsage::uploadTotal() const { return m_uploadTotal; }
int NetworkUsage::historyLength() const { return m_historyLength; }
CircularBuffer* NetworkUsage::downloadBuffer() const { return m_downloadBuffer; }
CircularBuffer* NetworkUsage::uploadBuffer() const { return m_uploadBuffer; }

void NetworkUsage::tick() {
	MIB_IF_TABLE2* table = nullptr;
	if (GetIfTable2(&table) != NO_ERROR || table == nullptr) return;
	quint64 totalRx = 0;
	quint64 totalTx = 0;
	for (ULONG i = 0; i < table->NumEntries; i++) {
		const auto& row = table->Table[i];
		if (row.Type == IF_TYPE_SOFTWARE_LOOPBACK || row.Type == IF_TYPE_TUNNEL) continue;
		if (!row.InterfaceAndOperStatusFlags.HardwareInterface || row.InterfaceAndOperStatusFlags.FilterInterface) continue;
		if (row.OperStatus != IfOperStatusUp) continue;
		totalRx += row.InOctets;
		totalTx += row.OutOctets;
	}
	FreeMibTable(table);

	if (!m_initialized) {
		m_prevRx = totalRx;
		m_prevTx = totalTx;
		m_timer.start();
		m_initialized = true;
		return;
	}

	const qreal elapsed = static_cast<qreal>(m_timer.restart()) / 1000.0;
	const quint64 rxDelta = totalRx >= m_prevRx ? totalRx - m_prevRx : 0;
	const quint64 txDelta = totalTx >= m_prevTx ? totalTx - m_prevTx : 0;
	m_downloadTotal += static_cast<qreal>(rxDelta);
	m_uploadTotal += static_cast<qreal>(txDelta);
	if (elapsed > 0.0) {
		m_downloadSpeed = static_cast<qreal>(rxDelta) / elapsed;
		m_uploadSpeed = static_cast<qreal>(txDelta) / elapsed;
		m_downloadBuffer->push(m_downloadSpeed);
		m_uploadBuffer->push(m_uploadSpeed);
	}
	m_prevRx = totalRx;
	m_prevTx = totalTx;
	emit changed();
}

} // namespace caelestia::shell::services
