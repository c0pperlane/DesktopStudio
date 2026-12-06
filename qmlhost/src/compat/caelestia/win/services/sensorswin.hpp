#pragma once
// Windows temperature sources behind caelestia's sensorslib (sensorslib.cpp). No kernel driver,
// no admin rights, nothing installed:
//   CPU, first source that answers:
//     1. LibreHardwareMonitor / OpenHardwareMonitor WMI (only when the user already runs one):
//        "CPU Package", "Core (Tctl/Tdie)", "CPU" temperature sensors.
//     2. PDH "\Thermal Zone Information(*)\High Precision Temperature" (0.1 K) and
//        "\Temperature" (K): a CPU-named zone when there is one, else the hottest plausible zone.
//     3. WMI root\WMI MSAcpi_ThermalZoneTemperature (usually admin-only; tried once).
//     4. The integrated GPU's die temperature (D3DKMT, below; iGPU = the kernel's HybridIntegrated
//        flag, else an AMD/Intel adapter with < 1 GiB dedicated memory): AMD and Intel iGPUs sit in the CPU
//        package, so on laptops without ACPI thermal zones this is the package temperature Windows
//        exposes (it can read a few degrees below the hottest core).
//   GPU: D3DKMTQueryAdapterInfo(KMTQAITYPE_ADAPTERPERFDATA).Temperature (0.1 C, WDDM 2.4+, what
//     Task Manager shows) for every hardware adapter; NVML (nvml.dll, loaded only when installed)
//     for NVIDIA adapters whose driver does not answer that query. A sleeping discrete GPU reports
//     0, which counts as unavailable (nothing here wakes it).
// Readings are sampled on a worker thread every 2 s while someone asked within the last 15 s, so
// the GUI thread never waits on WMI or a driver. Unavailable readings are std::nullopt; the
// services turn them into NaN and the UI shows a dash.

#include <optional>
#include <vector>

#include <qstring.h>

namespace caelestia::shell::services::sensorswin {

struct AdapterTemp {
	QString name;
	unsigned vendor = 0;
	bool integrated = false;
	bool preferred = false; // the adapter the Gpu service names
	std::optional<double> celsius;
	QString via; // "d3dkmt", "nvml" or why it is unavailable
};

struct Snapshot {
	std::optional<double> cpu;
	QString cpuSource; // "lhm", "ohm", "pdh:<zone>", "msacpi", "igpu:<name>" or why unavailable
	std::vector<AdapterTemp> adapters;
	std::optional<double> gpu; // the preferred adapter's reading
	bool sampled = false;
};

// The adapter the Gpu service shows: the discrete one (most dedicated memory), else the first
// hardware adapter. Empty name when there is none.
struct AdapterChoice {
	QString name;
	unsigned vendor = 0;
};
AdapterChoice preferredAdapter();

// Latest worker sample (starts the worker; the first call may return sampled=false).
Snapshot latest();
// Samples every source now on the calling thread (self-test / diagnostics).
Snapshot sampleNow();

// Picks the zone for source 2 (exposed for the self-test): a zone named like a CPU zone when one
// is plausible, else the hottest plausible one (5..125 C). Returns the index or -1.
int pickThermalZone(const std::vector<std::pair<QString, double>>& zonesCelsius);

} // namespace caelestia::shell::services::sensorswin
