// Windows Gpu (upstream: /sys/class/drm busy files, nvidia-smi, glxinfo, lspci).
// Name: the first hardware DXGI adapter. Type: Nvidia when the vendor id is 0x10DE, else
// Generic, unless the config forces one. Usage: PDH "\GPU Engine(*engtype_3D)\Utilization
// Percentage" summed over engines (what Task Manager shows). Temperature: sensorswin.hpp (D3DKMT).
#include "gpu.hpp"

#include <qcoreapplication.h>
#include <qlist.h>
#include <qnumeric.h>
#include <qregularexpression.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <condition_variable>
#include <functional>
#include <mutex>
#include <optional>
#include <thread>
#include <vector>

#include "config/rootnodes.hpp"
#include "config/serviceconfig.hpp"
#include "sensorslib.hpp"
#include "sensorswin.hpp"

// Windows headers last: rpcndr.h defines `small` and combaseapi.h `interface`, both used as
// identifiers by caelestia's config headers.
#include <windows.h>
// windows.h first
#include <dxgi.h>
#include <pdh.h>
#include <pdhmsg.h>
#undef small
#undef interface

namespace caelestia::shell::services {

using Qt::StringLiterals::operator""_s;

namespace {

QString cleanName(QString s) {
	static const QRegularExpression k_noise(u"\\(R\\)|\\(TM\\)|Graphics"_s, QRegularExpression::CaseInsensitiveOption);
	static const QRegularExpression k_spaces(u"\\s+"_s);
	s.replace(k_noise, {});
	s.replace(k_spaces, u" "_s);
	return s.trimmed();
}

struct AdapterInfo {
	QString name;
	UINT vendor = 0;
};

// The discrete adapter when there is one (upstream also prefers the NVIDIA card through
// nvidia-smi), else the first hardware adapter; the temperature is read for the same adapter.
AdapterInfo firstAdapter() {
	auto choice = sensorswin::preferredAdapter();
	return {choice.name, choice.vendor};
}

struct GpuListener {
	Gpu* key = nullptr;
	std::function<void(double)> apply;
};

QList<GpuListener>& gpuListeners() {
	static QList<GpuListener> list;
	return list;
}

void registerGpuListener(Gpu* key, std::function<void(double)> apply) {
	gpuListeners().append({key, std::move(apply)});
}

void unregisterGpuListener(Gpu* key) {
	auto& list = gpuListeners();
	for (int i = list.size() - 1; i >= 0; --i) {
		if (list[i].key == key) list.removeAt(i);
	}
}

void deliverGpuSample(double pct);

// One PDH query for the whole process lifetime, sampled off the GUI thread so
// PdhCollectQueryData + PdhGetFormattedCounterArrayW never stall animations.
struct GpuCounter {
	std::mutex mutex;
	std::condition_variable cv;
	bool started = false;
	bool requested = false;
	bool stopping = false;
	std::atomic<bool> shutdown {false};
	std::atomic<bool> deliveryPending {false};
	std::mutex sampleMutex;
	std::optional<double> latest;
	std::thread worker;

	~GpuCounter() { stop(); }

	void ensureStarted() {
		if (started) return;
		started = true;
		if (auto* app = QCoreApplication::instance()) {
			QObject::connect(app, &QCoreApplication::aboutToQuit, app, [this] { stop(); });
		}
		worker = std::thread([this] { run(); });
	}

	void stop() {
		{
			std::lock_guard lock(mutex);
			if (!started || stopping) return;
			stopping = true;
		}
		shutdown.store(true, std::memory_order_release);
		cv.notify_all();
		if (worker.joinable()) worker.join();
	}

	void requestSample() {
		if (shutdown.load(std::memory_order_acquire)) return;
		{
			std::lock_guard lock(mutex);
			if (stopping) return;
			ensureStarted();
			requested = true;
		}
		cv.notify_one();
	}

	std::optional<double> latestSample() {
		std::lock_guard lock(sampleMutex);
		return latest;
	}

private:
	void run() {
		PDH_HQUERY query = nullptr;
		PDH_HCOUNTER counter = nullptr;
		bool ok = false;
		if (PdhOpenQueryW(nullptr, 0, &query) == ERROR_SUCCESS &&
		    PdhAddEnglishCounterW(query, L"\\GPU Engine(*engtype_3D)\\Utilization Percentage", 0, &counter) == ERROR_SUCCESS) {
			PdhCollectQueryData(query);
			ok = true;
		}

		for (;;) {
			{
				std::unique_lock lock(mutex);
				cv.wait(lock, [this] { return requested || stopping; });
				if (stopping) break;
				requested = false;
			}
			const auto sample = readSync(ok, query, counter);
			{
				std::lock_guard lock(sampleMutex);
				latest = sample;
			}
			if (!shutdown.load(std::memory_order_acquire)) {
				if (auto* app = QCoreApplication::instance(); app != nullptr && !deliveryPending.exchange(true)) {
					QMetaObject::invokeMethod(
					    app,
					    [this] {
						    deliveryPending.store(false, std::memory_order_release);
						    if (shutdown.load(std::memory_order_acquire)) return;
						    const auto v = latestSample();
						    deliverGpuSample(v.value_or(0.0) / 100.0);
					    },
					    Qt::QueuedConnection);
				}
			}
		}

		if (query != nullptr) PdhCloseQuery(query);
	}

	static std::optional<double> readSync(bool ok, PDH_HQUERY query, PDH_HCOUNTER counter) {
		if (!ok || PdhCollectQueryData(query) != ERROR_SUCCESS) return std::nullopt;
		DWORD bytes = 0;
		DWORD count = 0;
		if (PdhGetFormattedCounterArrayW(counter, PDH_FMT_DOUBLE, &bytes, &count, nullptr) != static_cast<PDH_STATUS>(PDH_MORE_DATA))
			return std::nullopt;
		std::vector<BYTE> buf(bytes);
		auto* items = reinterpret_cast<PDH_FMT_COUNTERVALUE_ITEM_W*>(buf.data());
		if (PdhGetFormattedCounterArrayW(counter, PDH_FMT_DOUBLE, &bytes, &count, items) != ERROR_SUCCESS) return std::nullopt;
		double sum = 0;
		for (DWORD i = 0; i < count; i++) {
			if (items[i].FmtValue.CStatus == PDH_CSTATUS_VALID_DATA || items[i].FmtValue.CStatus == PDH_CSTATUS_NEW_DATA)
				sum += items[i].FmtValue.doubleValue;
		}
		return std::clamp(sum, 0.0, 100.0);
	}
};

GpuCounter& gpuCounter() {
	static GpuCounter c;
	return c;
}

void deliverGpuSample(double perc) {
	const auto listeners = gpuListeners();
	for (const auto& l: listeners) {
		if (l.apply) l.apply(perc);
	}
}

} // namespace

Gpu::Gpu(QObject* parent)
    : TickingService(parent) {
	m_temperature = qQNaN();
	registerGpuListener(this, [this](double perc) {
		if (m_type == GpuType::None) return;
		if (std::abs(perc - m_percentage) > 0.0001) {
			m_percentage = perc;
			emit percentageChanged();
		}
	});
	QObject::connect(this, &QObject::destroyed, this, [this] { unregisterGpuListener(this); });
	const auto* svc = caelestia::shell::config::ConfigSingleton::instance()->services();
	m_userType = svc->gpuType();
	QObject::connect(svc, &caelestia::shell::config::ServiceConfig::gpuTypeChanged, this, [this, svc] {
		const GpuType value = svc->gpuType();
		if (value == m_userType) return;
		m_userType = value;
		resolveGpu();
	});
	resolveGpu();
}

GpuType Gpu::type() const { return m_type; }
QString Gpu::name() const { return m_name; }
bool Gpu::detecting() const { return m_detecting; }
qreal Gpu::percentage() const { return m_percentage; }
qreal Gpu::temperature() const { return m_temperature; }

void Gpu::resolveGpu() {
	++m_generation;
	const auto adapter = firstAdapter();
	if (m_userType == GpuType::None || adapter.name.isEmpty()) {
		setType(GpuType::None);
		setName({});
		resetUsage();
		return;
	}
	if (m_userType == GpuType::Auto) setType(adapter.vendor == 0x10DE ? GpuType::Nvidia : GpuType::Generic);
	else setType(m_userType);
	setName(cleanName(adapter.name));
}

void Gpu::tick() {
	if (m_type == GpuType::None) return;
	readGenericUsage();
	readGpuTemperature();
}

void Gpu::readGenericUsage() {
	if (const auto v = gpuCounter().latestSample(); v.has_value()) {
		const qreal perc = *v / 100.0;
		if (std::abs(perc - m_percentage) > 0.0001) {
			m_percentage = perc;
			emit percentageChanged();
		}
	}
	gpuCounter().requestSample();
}

void Gpu::readGpuTemperature() {
	// NaN when unavailable (sleeping discrete GPU, old driver): the UI shows a dash, not 0.
	const qreal t = sensorslib::gpuPciAverageTemp().value_or(qQNaN());
	const bool changed = std::isnan(t) != std::isnan(m_temperature) || (!std::isnan(t) && std::abs(t - m_temperature) > 0.05);
	if (changed) {
		m_temperature = t;
		emit temperatureChanged();
	}
}

void Gpu::resetUsage() {
	if (m_percentage != 0.0) {
		m_percentage = 0.0;
		emit percentageChanged();
	}
	if (!std::isnan(m_temperature)) {
		m_temperature = qQNaN();
		emit temperatureChanged();
	}
}

void Gpu::setType(GpuType value) {
	if (m_type == value) return;
	m_type = value;
	emit typeChanged();
}

void Gpu::setName(QString value) {
	if (m_name == value) return;
	m_name = std::move(value);
	emit nameChanged();
}

void Gpu::setDetecting(bool value) {
	if (m_detecting == value) return;
	m_detecting = value;
	emit detectingChanged();
}

// Upstream's process-based probes are not used on Windows.
int Gpu::probeEnd() const { return 0; }
void Gpu::tryNameSource(int /*index*/, int /*generation*/) {}
void Gpu::finishNameSource(int /*index*/, int /*generation*/, QString /*name*/) {}
void Gpu::startNvidiaUsage() {}
void Gpu::runProcess(const QString& /*program*/, const QStringList& /*args*/, std::function<void(const QByteArray&)> callback) {
	if (callback) callback({});
}

} // namespace caelestia::shell::services
