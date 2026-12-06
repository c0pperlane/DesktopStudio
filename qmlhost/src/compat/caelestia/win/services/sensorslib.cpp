// Windows implementation of caelestia's lm_sensors wrapper (upstream sensorslib.cpp): CPU and
// GPU temperatures from user-mode sources only. Sources and their order: sensorswin.hpp.
#include "sensorslib.hpp"
#include "sensorswin.hpp"

#include <qloggingcategory.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <map>
#include <mutex>
#include <thread>

#include <windows.h>
// windows.h first
#include <winternl.h>
#include <d3dkmthk.h>
#include <dxgi.h>
#include <objbase.h>
#include <oleauto.h>
#include <pdh.h>
#include <pdhmsg.h>
#include <wbemcli.h>
#undef small
#undef interface

Q_LOGGING_CATEGORY(logSensors, "caelestia.sensors", QtInfoMsg)

namespace caelestia::shell::services {

using Qt::StringLiterals::operator""_s;
using Clock = std::chrono::steady_clock;

namespace sensorswin {

namespace {

bool plausible(double c) { return std::isfinite(c) && c >= 5.0 && c <= 125.0; }

// ---- WMI (one connection per namespace, worker thread, MTA) --------------------------------
class Wmi {
public:
	~Wmi() { this->reset(); }
	void reset() {
		for (auto& [ns, svc]: this->services)
			if (svc) svc->Release();
		this->services.clear();
		if (this->locator) this->locator->Release();
		this->locator = nullptr;
	}
	// nullptr when the namespace does not exist or is denied (hr says which).
	IWbemServices* connect(const wchar_t* ns, HRESULT* hrOut) {
		if (auto it = this->services.find(ns); it != this->services.end() && it->second) return it->second;
		if (!this->locator && FAILED(*hrOut = CoCreateInstance(CLSID_WbemLocator, nullptr, CLSCTX_INPROC_SERVER, IID_IWbemLocator,
		                                                       reinterpret_cast<void**>(&this->locator)))) {
			this->locator = nullptr;
			return nullptr;
		}
		IWbemServices* svc = nullptr;
		BSTR path = SysAllocString(ns);
		*hrOut = this->locator->ConnectServer(path, nullptr, nullptr, nullptr, WBEM_FLAG_CONNECT_USE_MAX_WAIT, nullptr, nullptr, &svc);
		SysFreeString(path);
		if (FAILED(*hrOut) || !svc) return nullptr;
		CoSetProxyBlanket(svc, RPC_C_AUTHN_WINNT, RPC_C_AUTHZ_NONE, nullptr, RPC_C_AUTHN_LEVEL_CALL, RPC_C_IMP_LEVEL_IMPERSONATE, nullptr,
		                  EOAC_NONE);
		this->services[ns] = svc;
		return svc;
	}
	// Runs `wql`; `row` gets each object. Returns the HRESULT of the query.
	template <class F>
	HRESULT query(const wchar_t* ns, const wchar_t* wql, F&& row) {
		HRESULT hr = S_OK;
		auto* svc = this->connect(ns, &hr);
		if (!svc) return FAILED(hr) ? hr : E_FAIL;
		IEnumWbemClassObject* en = nullptr;
		BSTR lang = SysAllocString(L"WQL");
		BSTR text = SysAllocString(wql);
		hr = svc->ExecQuery(lang, text, WBEM_FLAG_FORWARD_ONLY | WBEM_FLAG_RETURN_IMMEDIATELY, nullptr, &en);
		SysFreeString(lang);
		SysFreeString(text);
		if (FAILED(hr) || !en) {
			this->drop(ns);
			return FAILED(hr) ? hr : E_FAIL;
		}
		for (;;) {
			IWbemClassObject* obj = nullptr;
			ULONG got = 0;
			hr = en->Next(2000, 1, &obj, &got);
			if (FAILED(hr) || got == 0 || !obj) break;
			row(obj);
			obj->Release();
		}
		en->Release();
		return FAILED(hr) ? hr : S_OK;
	}
	static double number(IWbemClassObject* o, const wchar_t* name) {
		VARIANT v;
		VariantInit(&v);
		double out = NAN;
		if (SUCCEEDED(o->Get(name, 0, &v, nullptr, nullptr))) {
			VARIANT d;
			VariantInit(&d);
			if (v.vt == VT_BSTR) out = QString::fromWCharArray(v.bstrVal).toDouble();
			else if (SUCCEEDED(VariantChangeType(&d, &v, 0, VT_R8))) out = d.dblVal;
			VariantClear(&d);
		}
		VariantClear(&v);
		return out;
	}
	static QString text(IWbemClassObject* o, const wchar_t* name) {
		VARIANT v;
		VariantInit(&v);
		QString out;
		if (SUCCEEDED(o->Get(name, 0, &v, nullptr, nullptr)) && v.vt == VT_BSTR) out = QString::fromWCharArray(v.bstrVal);
		VariantClear(&v);
		return out;
	}

private:
	void drop(const wchar_t* ns) {
		if (auto it = this->services.find(ns); it != this->services.end()) {
			if (it->second) it->second->Release();
			this->services.erase(it);
		}
	}
	IWbemLocator* locator = nullptr;
	std::map<std::wstring, IWbemServices*> services;
};

// ---- NVML (only when the NVIDIA driver installed it; never bundled) -------------------------
class Nvml {
public:
	~Nvml() {
		if (this->shutdown && this->ok) this->shutdown();
		if (this->module) FreeLibrary(this->module);
	}
	std::optional<double> temperature() {
		if (!this->tried) this->load();
		if (!this->ok) return std::nullopt;
		unsigned count = 0;
		if (this->getCount(&count) != 0 || count == 0) return std::nullopt;
		std::optional<double> best;
		for (unsigned i = 0; i < count; i++) {
			void* dev = nullptr;
			unsigned t = 0;
			if (this->getHandle(i, &dev) == 0 && this->getTemp(dev, 0 /* NVML_TEMPERATURE_GPU */, &t) == 0 && plausible(t))
				best = std::max(best.value_or(0.0), static_cast<double>(t));
		}
		return best;
	}

private:
	void load() {
		this->tried = true;
		this->module = LoadLibraryExW(L"nvml.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
		if (!this->module) return;
		auto bind = [this](auto& fn, const char* name) { fn = reinterpret_cast<std::remove_reference_t<decltype(fn)>>(GetProcAddress(this->module, name)); };
		int (*init)() = nullptr;
		bind(init, "nvmlInit_v2");
		bind(this->shutdown, "nvmlShutdown");
		bind(this->getCount, "nvmlDeviceGetCount_v2");
		bind(this->getHandle, "nvmlDeviceGetHandleByIndex_v2");
		bind(this->getTemp, "nvmlDeviceGetTemperature");
		this->ok = init && this->getCount && this->getHandle && this->getTemp && init() == 0;
	}
	HMODULE module = nullptr;
	bool tried = false;
	bool ok = false;
	int (*shutdown)() = nullptr;
	int (*getCount)(unsigned*) = nullptr;
	int (*getHandle)(unsigned, void**) = nullptr;
	int (*getTemp)(void*, int, unsigned*) = nullptr;
};

// ---- adapters (DXGI list + D3DKMT perf data) -----------------------------------------------
struct Adapter {
	LUID luid {};
	QString name;
	unsigned vendor = 0;
	quint64 dedicated = 0;
	bool integrated = false;
	bool hybridDiscrete = false;
};

std::optional<D3DKMT_ADAPTERTYPE> kmtAdapterType(const LUID& luid) {
	D3DKMT_OPENADAPTERFROMLUID open {};
	open.AdapterLuid = luid;
	if (D3DKMTOpenAdapterFromLuid(&open) != 0) return std::nullopt;
	D3DKMT_ADAPTERTYPE type {};
	D3DKMT_QUERYADAPTERINFO q {};
	q.hAdapter = open.hAdapter;
	q.Type = KMTQAITYPE_ADAPTERTYPE;
	q.pPrivateDriverData = &type;
	q.PrivateDriverDataSize = sizeof(type);
	auto st = D3DKMTQueryAdapterInfo(&q);
	D3DKMT_CLOSEADAPTER close {open.hAdapter};
	D3DKMTCloseAdapter(&close);
	if (st != 0) return std::nullopt;
	return type;
}

std::vector<Adapter> listAdapters() {
	std::vector<Adapter> out;
	IDXGIFactory1* factory = nullptr;
	if (FAILED(CreateDXGIFactory1(__uuidof(IDXGIFactory1), reinterpret_cast<void**>(&factory)))) return out;
	IDXGIAdapter1* adapter = nullptr;
	for (UINT i = 0; factory->EnumAdapters1(i, &adapter) != DXGI_ERROR_NOT_FOUND; i++) {
		DXGI_ADAPTER_DESC1 desc {};
		adapter->GetDesc1(&desc);
		adapter->Release();
		if (desc.Flags & DXGI_ADAPTER_FLAG_SOFTWARE) continue;
		Adapter a;
		a.luid = desc.AdapterLuid;
		a.name = QString::fromWCharArray(desc.Description);
		a.vendor = desc.VendorId;
		a.dedicated = desc.DedicatedVideoMemory;
		// The iGPU in the CPU package: the kernel's hybrid flags (laptops with two GPUs), else an
		// AMD / Intel adapter with little dedicated memory (UMA carve-out).
		auto type = kmtAdapterType(a.luid);
		bool amdIntel = a.vendor == 0x1002 || a.vendor == 0x8086;
		a.hybridDiscrete = type && type->HybridDiscrete;
		a.integrated = amdIntel && !a.hybridDiscrete && ((type && type->HybridIntegrated) || a.dedicated < (1ull << 30));
		bool dup = false;
		for (const auto& o: out) dup = dup || (o.luid.HighPart == a.luid.HighPart && o.luid.LowPart == a.luid.LowPart);
		if (!dup) out.push_back(a);
	}
	factory->Release();
	return out;
}

int preferredIndex(const std::vector<Adapter>& list) {
	int best = -1;
	for (int i = 0; i < static_cast<int>(list.size()); i++) {
		if (list[i].integrated) continue;
		if (best < 0 || list[i].dedicated > list[best].dedicated) best = i;
	}
	return best >= 0 ? best : (list.empty() ? -1 : 0);
}

// Temperature of one adapter in Celsius; `status` gets the NTSTATUS of the query.
std::optional<double> kmtTemperature(const LUID& luid, NTSTATUS* status) {
	D3DKMT_OPENADAPTERFROMLUID open {};
	open.AdapterLuid = luid;
	*status = D3DKMTOpenAdapterFromLuid(&open);
	if (*status != 0) return std::nullopt;
	D3DKMT_ADAPTER_PERFDATA perf {};
	D3DKMT_QUERYADAPTERINFO q {};
	q.hAdapter = open.hAdapter;
	q.Type = KMTQAITYPE_ADAPTERPERFDATA;
	q.pPrivateDriverData = &perf;
	q.PrivateDriverDataSize = sizeof(perf);
	*status = D3DKMTQueryAdapterInfo(&q);
	D3DKMT_CLOSEADAPTER close {open.hAdapter};
	D3DKMTCloseAdapter(&close);
	if (*status != 0) return std::nullopt;
	double c = perf.Temperature / 10.0;
	return plausible(c) ? std::optional<double>(c) : std::nullopt; // 0: asleep or not reported
}

// ---- all sources, stateful (one instance per thread) ---------------------------------------
class Sources {
public:
	Sources() {
		auto hr = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
		this->comInit = SUCCEEDED(hr);
	}
	~Sources() {
		if (this->pdh) PdhCloseQuery(this->pdh);
		this->wmi.reset();
		if (this->comInit) CoUninitialize();
	}

	Snapshot sample() {
		Snapshot s;
		s.sampled = true;
		auto now = Clock::now();
		if (this->adapters.empty() || now >= this->adapterRescan) {
			this->adapters = listAdapters();
			this->adapterRescan = now + std::chrono::seconds(60);
		}
		auto pref = preferredIndex(this->adapters);
		std::optional<double> igpu;
		QString igpuName;
		for (int i = 0; i < static_cast<int>(this->adapters.size()); i++) {
			const auto& a = this->adapters[i];
			AdapterTemp t;
			t.name = a.name;
			t.vendor = a.vendor;
			t.integrated = a.integrated;
			t.preferred = i == pref;
			NTSTATUS st = 0;
			t.celsius = kmtTemperature(a.luid, &st);
			if (t.celsius) t.via = u"d3dkmt"_s;
			else if (st == 0) t.via = u"0 (asleep or not reported)"_s;
			else if (a.vendor == 0x10DE) {
				// Driver without WDDM 2.4 perf data: NVML, when the driver installed it.
				t.celsius = this->nvml.temperature();
				t.via = t.celsius ? u"nvml"_s : u"d3dkmt 0x%1, no nvml"_s.arg(static_cast<quint32>(st), 8, 16, QChar(u'0'));
			} else {
				t.via = u"d3dkmt 0x%1"_s.arg(static_cast<quint32>(st), 8, 16, QChar(u'0'));
			}
			if (a.integrated && t.celsius && !igpu) {
				igpu = t.celsius;
				igpuName = a.name;
			}
			if (t.preferred) s.gpu = t.celsius;
			s.adapters.push_back(t);
		}

		// CPU: monitors the user runs, ACPI zones (PDH, then WMI), then the iGPU die.
		for (const auto* ns: {L"ROOT\\LibreHardwareMonitor", L"ROOT\\OpenHardwareMonitor"}) {
			if (s.cpu) break;
			auto key = QString::fromWCharArray(ns);
			if (now < this->monitorRetry[key]) continue;
			auto t = this->monitorCpu(ns);
			if (t) {
				s.cpu = t;
				s.cpuSource = key.endsWith(u"LibreHardwareMonitor"_s) ? u"lhm"_s : u"ohm"_s;
			} else {
				this->monitorRetry[key] = now + std::chrono::seconds(60);
			}
		}
		if (!s.cpu) {
			QString zone;
			if (auto t = this->pdhZones(now, &zone)) {
				s.cpu = t;
				s.cpuSource = u"pdh:"_s + zone;
			}
		}
		if (!s.cpu && !this->msacpiDead) {
			if (auto t = this->msacpi()) {
				s.cpu = t;
				s.cpuSource = u"msacpi"_s;
			}
		}
		if (!s.cpu && igpu) {
			s.cpu = igpu;
			s.cpuSource = u"igpu:"_s + igpuName;
		}
		if (!s.cpu) s.cpuSource = u"unavailable (no thermal zone, monitor or integrated GPU sensor)"_s;
		return s;
	}

private:
	std::optional<double> monitorCpu(const wchar_t* ns) {
		std::optional<double> package;
		std::optional<double> anyCpu;
		this->wmi.query(ns, L"SELECT Name,Value,Identifier FROM Sensor WHERE SensorType='Temperature'", [&](IWbemClassObject* o) {
			auto id = Wmi::text(o, L"Identifier").toLower();
			if (!id.contains(u"cpu"_s)) return;
			auto name = Wmi::text(o, L"Name").toLower();
			auto v = Wmi::number(o, L"Value");
			if (!plausible(v)) return;
			if (name.contains(u"package"_s) || name.contains(u"tctl"_s) || name.contains(u"tdie"_s)) package = std::max(package.value_or(0.0), v);
			anyCpu = std::max(anyCpu.value_or(0.0), v);
		});
		return package ? package : anyCpu;
	}

	std::optional<double> pdhZones(Clock::time_point now, QString* zone) {
		if (!this->pdh) {
			if (now < this->pdhRetry) return std::nullopt;
			this->pdhRetry = now + std::chrono::seconds(60);
			if (PdhOpenQueryW(nullptr, 0, &this->pdh) != ERROR_SUCCESS) {
				this->pdh = nullptr;
				return std::nullopt;
			}
			PdhAddEnglishCounterW(this->pdh, L"\\Thermal Zone Information(*)\\High Precision Temperature", 0, &this->hiPrec);
			PdhAddEnglishCounterW(this->pdh, L"\\Thermal Zone Information(*)\\Temperature", 0, &this->kelvin);
		}
		if (PdhCollectQueryData(this->pdh) != ERROR_SUCCESS) {
			// No instance (no ACPI thermal zone on this machine): look again in a minute.
			PdhCloseQuery(this->pdh);
			this->pdh = nullptr;
			this->hiPrec = this->kelvin = nullptr;
			return std::nullopt;
		}
		auto read = [](PDH_HCOUNTER c, double scale) {
			std::vector<std::pair<QString, double>> out;
			if (!c) return out;
			DWORD bytes = 0;
			DWORD count = 0;
			if (PdhGetFormattedCounterArrayW(c, PDH_FMT_DOUBLE | PDH_FMT_NOCAP100, &bytes, &count, nullptr) != static_cast<PDH_STATUS>(PDH_MORE_DATA))
				return out;
			std::vector<BYTE> buf(bytes);
			auto* items = reinterpret_cast<PDH_FMT_COUNTERVALUE_ITEM_W*>(buf.data());
			if (PdhGetFormattedCounterArrayW(c, PDH_FMT_DOUBLE | PDH_FMT_NOCAP100, &bytes, &count, items) != ERROR_SUCCESS) return out;
			for (DWORD i = 0; i < count; i++) {
				if (items[i].FmtValue.CStatus != PDH_CSTATUS_VALID_DATA && items[i].FmtValue.CStatus != PDH_CSTATUS_NEW_DATA) continue;
				out.emplace_back(QString::fromWCharArray(items[i].szName), items[i].FmtValue.doubleValue * scale - 273.15);
			}
			return out;
		};
		auto zones = read(this->hiPrec, 0.1);
		if (zones.empty()) zones = read(this->kelvin, 1.0);
		auto i = pickThermalZone(zones);
		if (i < 0) return std::nullopt;
		*zone = zones[i].first;
		return zones[i].second;
	}

	std::optional<double> msacpi() {
		std::vector<std::pair<QString, double>> zones;
		auto hr = this->wmi.query(L"ROOT\\WMI", L"SELECT InstanceName,CurrentTemperature FROM MSAcpi_ThermalZoneTemperature", [&](IWbemClassObject* o) {
			zones.emplace_back(Wmi::text(o, L"InstanceName"), Wmi::number(o, L"CurrentTemperature") / 10.0 - 273.15);
		});
		if (FAILED(hr) || zones.empty()) {
			// Access denied (needs admin) or not supported: never asked again in this process.
			this->msacpiDead = true;
			qCInfo(logSensors) << "MSAcpi_ThermalZoneTemperature unavailable" << Qt::hex << static_cast<quint32>(hr);
			return std::nullopt;
		}
		auto i = pickThermalZone(zones);
		return i >= 0 ? std::optional<double>(zones[i].second) : std::nullopt;
	}

	bool comInit = false;
	std::vector<Adapter> adapters;
	Clock::time_point adapterRescan {};
	Nvml nvml;
	Wmi wmi;
	std::map<QString, Clock::time_point> monitorRetry;
	PDH_HQUERY pdh = nullptr;
	PDH_HCOUNTER hiPrec = nullptr;
	PDH_HCOUNTER kelvin = nullptr;
	Clock::time_point pdhRetry {};
	bool msacpiDead = false;
};

// ---- worker ---------------------------------------------------------------------------------
class Sampler {
public:
	static Sampler& instance() {
		static Sampler s;
		return s;
	}
	~Sampler() {
		{
			std::lock_guard lock(this->mutex);
			this->stop = true;
		}
		this->cv.notify_all();
		if (this->thread.joinable()) this->thread.join();
	}
	Snapshot latest() {
		std::lock_guard lock(this->mutex);
		this->lastAsk = Clock::now();
		if (!this->running && !this->stop) {
			if (this->thread.joinable()) this->thread.join();
			this->running = true;
			this->thread = std::thread([this] { this->run(); });
		}
		return this->snap;
	}

private:
	void run() {
		Sources sources;
		bool logged = false;
		for (;;) {
			auto s = sources.sample();
			if (!logged) {
				logged = true;
				QStringList gpus;
				for (const auto& a: s.adapters)
					gpus << u"%1: %2 (%3)"_s.arg(a.name, a.celsius ? QString::number(*a.celsius, 'f', 1) : u"-"_s, a.via);
				qCInfo(logSensors).noquote() << "cpu" << (s.cpu ? QString::number(*s.cpu, 'f', 1) : u"-"_s) << "via" << s.cpuSource
				                             << "| gpus" << gpus.join(u"; "_s);
			}
			std::unique_lock lock(this->mutex);
			this->snap = std::move(s);
			// Idle (nobody asked for 15 s, e.g. the dashboard is closed): stop sampling.
			if (this->stop || Clock::now() - this->lastAsk > std::chrono::seconds(15)) {
				this->running = false;
				return;
			}
			this->cv.wait_for(lock, std::chrono::seconds(2), [this] { return this->stop; });
			if (this->stop) {
				this->running = false;
				return;
			}
		}
	}

	std::mutex mutex;
	std::condition_variable cv;
	std::thread thread;
	bool running = false;
	bool stop = false;
	Clock::time_point lastAsk {};
	Snapshot snap;
};

} // namespace

int pickThermalZone(const std::vector<std::pair<QString, double>>& zones) {
	int cpuLike = -1;
	int hottest = -1;
	for (int i = 0; i < static_cast<int>(zones.size()); i++) {
		if (!plausible(zones[i].second)) continue;
		auto n = zones[i].first.toUpper();
		bool isCpu = n.contains(u"CPU"_s) || n.contains(u"TCPU"_s) || n.contains(u"PROC"_s) || n.contains(u"PKG"_s);
		if (isCpu && (cpuLike < 0 || zones[i].second > zones[cpuLike].second)) cpuLike = i;
		if (hottest < 0 || zones[i].second > zones[hottest].second) hottest = i;
	}
	return cpuLike >= 0 ? cpuLike : hottest;
}

AdapterChoice preferredAdapter() {
	auto list = listAdapters();
	auto i = preferredIndex(list);
	if (i < 0) return {};
	return {list[i].name, list[i].vendor};
}

Snapshot latest() { return Sampler::instance().latest(); }

Snapshot sampleNow() {
	Snapshot out;
	std::thread([&out] {
		Sources s; // its own MTA thread, like the worker
		out = s.sample();
	}).join();
	return out;
}

} // namespace sensorswin

namespace sensorslib {

void ensureInit() { sensorswin::latest(); }

std::optional<double> cpuPackageTemp() { return sensorswin::latest().cpu; }

std::optional<double> gpuPciAverageTemp() { return sensorswin::latest().gpu; }

} // namespace sensorslib

} // namespace caelestia::shell::services
