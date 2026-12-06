// Windows Memory (upstream reads /proc/meminfo). Values are KiB like upstream.
#include "memory.hpp"

#include <windows.h>

namespace caelestia::shell::services {

Memory::Memory(QObject* parent)
    : TickingService(parent) {}

qreal Memory::used() const { return m_used; }
qreal Memory::total() const { return m_total; }
qreal Memory::percentage() const { return m_total > 0.0 ? m_used / m_total : 0.0; }

void Memory::tick() {
	MEMORYSTATUSEX ms {};
	ms.dwLength = sizeof(ms);
	if (!GlobalMemoryStatusEx(&ms)) return;
	const quint64 totalKib = ms.ullTotalPhys / 1024;
	const quint64 availKib = ms.ullAvailPhys / 1024;
	if (totalKib == 0) return;
	const quint64 usedKib = totalKib > availKib ? totalKib - availKib : 0;
	if (totalKib == m_lastTotal && usedKib == m_lastUsed) return;
	m_lastTotal = totalKib;
	m_lastUsed = usedKib;
	m_total = static_cast<qreal>(totalKib);
	m_used = static_cast<qreal>(usedKib);
	emit changed();
}

} // namespace caelestia::shell::services
