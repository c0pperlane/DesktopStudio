// Windows Cpu (upstream reads /proc/cpuinfo and /proc/stat). Name from the registry,
// usage from GetSystemTimes deltas, temperature from sensorslib (sensorswin.hpp; NaN when unavailable).
#include "cpu.hpp"

#include <qregularexpression.h>

#include <algorithm>
#include <cmath>

#include <qnumeric.h>

#include <windows.h>

#include "sensorslib.hpp"

namespace caelestia::shell::services {

using Qt::StringLiterals::operator""_s;

namespace {
quint64 ft64(const FILETIME& ft) { return (static_cast<quint64>(ft.dwHighDateTime) << 32) | ft.dwLowDateTime; }
} // namespace

Cpu::Cpu(QObject* parent)
    : TickingService(parent) {
	m_temperature = qQNaN();
	readNameOnce();
}

QString Cpu::name() const { return m_name; }
qreal Cpu::percentage() const { return m_percentage; }
qreal Cpu::temperature() const { return m_temperature; }

void Cpu::tick() {
	if (!m_nameLoaded) readNameOnce();
	refreshPercentage();
	refreshTemperature();
}

void Cpu::readNameOnce() {
	wchar_t buf[256] = {};
	DWORD size = sizeof(buf);
	if (RegGetValueW(HKEY_LOCAL_MACHINE, L"HARDWARE\\DESCRIPTION\\System\\CentralProcessor\\0",
	        L"ProcessorNameString", RRF_RT_REG_SZ, nullptr, buf, &size) != ERROR_SUCCESS)
		return;
	const QString cleaned = cleanName(QString::fromWCharArray(buf));
	m_nameLoaded = true;
	if (cleaned == m_name) return;
	m_name = cleaned;
	emit nameChanged();
}

void Cpu::refreshPercentage() {
	FILETIME idleFt;
	FILETIME kernelFt;
	FILETIME userFt;
	if (!GetSystemTimes(&idleFt, &kernelFt, &userFt)) return;
	const quint64 idle = ft64(idleFt);
	const quint64 total = ft64(kernelFt) + ft64(userFt); // kernel time includes idle time

	const quint64 totalDiff = total > m_lastTotal ? total - m_lastTotal : 0;
	const quint64 idleDiff = idle > m_lastIdle ? idle - m_lastIdle : 0;
	const bool first = m_lastTotal == 0;
	m_lastTotal = total;
	m_lastIdle = idle;
	if (first) return;
	const qreal newPerc = totalDiff > 0 ? 1.0 - static_cast<qreal>(idleDiff) / static_cast<qreal>(totalDiff) : 0.0;
	if (std::abs(newPerc - m_percentage) > 0.0001) {
		m_percentage = std::clamp(newPerc, 0.0, 1.0);
		emit percentageChanged();
	}
}

// Unavailable is NaN (not upstream's 0): HeroCard shows an indeterminate bar for NaN and the
// patched Units.formatSensorTemp shows a dash instead of "0°C".
void Cpu::refreshTemperature() {
	const auto t = sensorslib::cpuPackageTemp();
	const qreal newTemp = t.value_or(qQNaN());
	const bool changed = std::isnan(newTemp) != std::isnan(m_temperature) || (!std::isnan(newTemp) && std::abs(newTemp - m_temperature) > 0.05);
	if (changed) {
		m_temperature = newTemp;
		emit temperatureChanged();
	}
}

QString Cpu::cleanName(QString s) {
	static const QRegularExpression k_noise(
	    u"\\(R\\)|\\(TM\\)|CPU|\\d+(?:th|nd|rd|st) Gen |Core |Processor|\\d+-Core"_s, QRegularExpression::CaseInsensitiveOption);
	static const QRegularExpression k_spaces(u"\\s+"_s);
	s.replace(k_noise, {});
	s.replace(k_spaces, u" "_s);
	return s.trimmed();
}

} // namespace caelestia::shell::services
