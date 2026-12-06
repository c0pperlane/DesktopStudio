// WinRT backend for Quickshell.Bluetooth. Everything runs on one MTA worker thread; device
// watchers only trigger a debounced re-read there. WinRT headers come before Qt's.
#include <winrt/base.h>
#include <winrt/Windows.Devices.Bluetooth.h>
#include <winrt/Windows.Devices.Enumeration.h>
#include <winrt/Windows.Devices.Enumeration.Pnp.h>
#include <winrt/Windows.Devices.Radios.h>
#include <winrt/Windows.Foundation.Collections.h>
#include <winrt/Windows.Foundation.h>

#include "backend.hpp"

#include <vector>

#include <qdatetime.h>
#include <qhash.h>
#include <qloggingcategory.h>
#include <qset.h>
#include <qtimer.h>
#include <quuid.h>

#include "modules/winsvc/winsvc.hpp"

Q_DECLARE_LOGGING_CATEGORY(logBt);

namespace qmlhost::bluetooth {

namespace {

namespace wdb = winrt::Windows::Devices::Bluetooth;
namespace wde = winrt::Windows::Devices::Enumeration;
namespace wdr = winrt::Windows::Devices::Radios;
namespace wf = winrt::Windows::Foundation;

const wchar_t* kIsConnected = L"System.Devices.Aep.IsConnected";
const wchar_t* kAddress = L"System.Devices.Aep.DeviceAddress";
const wchar_t* kContainer = L"System.Devices.Aep.ContainerId";
const wchar_t* kCodMajor = L"System.Devices.Aep.Bluetooth.Cod.Major";
const wchar_t* kCodMinor = L"System.Devices.Aep.Bluetooth.Cod.Minor";
const wchar_t* kLeAppearance = L"System.Devices.Aep.Bluetooth.Le.Appearance";
// DEVPKEY_Bluetooth_Battery-like property Windows sets on hands-free / LE battery devices.
const wchar_t* kBattery = L"{104EA319-6EE2-4701-BD47-8DDBF425BBE5} 2";
const wchar_t* kPnpContainer = L"System.Devices.ContainerId";

QString qstr(const winrt::hstring& s) { return QString::fromWCharArray(s.c_str(), static_cast<int>(s.size())); }

qint64 numeric(const wf::IInspectable& v, qint64 def = -1) {
	if (!v) return def;
	auto pv = v.try_as<wf::IPropertyValue>();
	if (!pv) return def;
	try {
		switch (pv.Type()) {
		case wf::PropertyType::UInt8: return pv.GetUInt8();
		case wf::PropertyType::UInt16: return pv.GetUInt16();
		case wf::PropertyType::UInt32: return pv.GetUInt32();
		case wf::PropertyType::Int16: return pv.GetInt16();
		case wf::PropertyType::Int32: return pv.GetInt32();
		case wf::PropertyType::UInt64: return static_cast<qint64>(pv.GetUInt64());
		case wf::PropertyType::Int64: return pv.GetInt64();
		default: return def;
		}
	} catch (...) {
		return def;
	}
}

wf::IInspectable prop(const wde::DeviceInformation& info, const wchar_t* key) {
	try {
		auto p = info.Properties();
		if (p.HasKey(key)) return p.Lookup(key);
	} catch (...) {}
	return nullptr;
}

QString iconForClassic(qint64 major, qint64 minor) {
	switch (major) {
	case 1: return "computer";
	case 2: return "phone";
	case 3: return "network-wireless";
	case 4:
		if (minor == 1 || minor == 2) return "audio-headset";
		if (minor == 6) return "audio-headphones";
		if (minor == 5 || minor == 7) return "audio-speakers";
		return "audio-card";
	case 5:
		if (minor >= 0 && (minor & 0x30) == 0x10) return "input-keyboard";
		if (minor >= 0 && (minor & 0x30) == 0x20) return "input-mouse";
		if (minor >= 0 && (minor & 0x0F) == 0x02) return "input-gaming";
		return "input-keyboard";
	case 6: return "camera-photo";
	case 7: return "watch";
	case 8: return "input-gaming";
	default: return "bluetooth";
	}
}

QString iconForLe(qint64 appearance) {
	if (appearance < 0) return "bluetooth";
	auto cat = appearance >> 6;
	switch (cat) {
	case 1: return "phone";
	case 2: return "computer";
	case 3: return "watch";
	case 15:
		if (appearance == 0x03C1) return "input-keyboard";
		if (appearance == 0x03C2) return "input-mouse";
		if (appearance == 0x03C3 || appearance == 0x03C4) return "input-gaming";
		return "input-keyboard";
	case 37: return "audio-headphones"; // audio sink / earbuds (BT 5.x appearance categories)
	case 33: return "audio-speakers";
	default: return "bluetooth";
	}
}

QString guidKey(const winrt::guid& g) {
	return QUuid(g.Data1, g.Data2, g.Data3, g.Data4[0], g.Data4[1], g.Data4[2], g.Data4[3], g.Data4[4], g.Data4[5],
	             g.Data4[6], g.Data4[7])
	    .toString();
}

QString formatAddress(quint64 a) {
	QStringList parts;
	for (int i = 5; i >= 0; i--) parts.append(QString("%1").arg((a >> (i * 8)) & 0xFF, 2, 16, QChar('0')).toUpper());
	return parts.join(':');
}

class Backend: public BtBackend {
public:
	explicit Backend(BluetoothService* svc): mService(svc), mWorker("qmlhost-bt") {}

	void start() {
		this->mWorker.setShutdown([this] {
			for (auto& w: this->mWatchers) {
				try {
					if (w.Status() == wde::DeviceWatcherStatus::Started || w.Status() == wde::DeviceWatcherStatus::EnumerationCompleted) w.Stop();
				} catch (...) {}
			}
			this->mWatchers.clear();
			this->mRadioRevoker.revoke();
			this->mRadio = nullptr;
			delete this->mDebounce;
			delete this->mPoll;
			this->mDebounce = this->mPoll = nullptr;
		});
		this->mWorker.post([this] {
			this->mDebounce = new QTimer(this->mWorker.context());
			this->mDebounce->setSingleShot(true);
			this->mDebounce->setInterval(300);
			QObject::connect(this->mDebounce, &QTimer::timeout, this->mWorker.context(), [this] { this->refresh(); });
			this->mPoll = new QTimer(this->mWorker.context());
			this->mPoll->setInterval(15000);
			QObject::connect(this->mPoll, &QTimer::timeout, this->mWorker.context(), [this] { this->refresh(); });
			this->mPoll->start();
			this->refresh();
			this->startWatchers();
		});
	}

	void setRadio(bool on) override {
		this->mWorker.post([this, on] {
			try {
				if (wdr::Radio::RequestAccessAsync().get() != wdr::RadioAccessStatus::Allowed) {
					qCWarning(logBt) << "bluetooth: radio access denied";
				} else if (this->mRadio) {
					auto r = this->mRadio.SetStateAsync(on ? wdr::RadioState::On : wdr::RadioState::Off).get();
					if (r != wdr::RadioAccessStatus::Allowed) qCWarning(logBt) << "bluetooth: radio state change refused";
				}
			} catch (...) {
				qCWarning(logBt) << "bluetooth: radio toggle failed";
			}
			this->refresh();
		});
	}

	void unpair(const QString& key) override {
		this->mWorker.post([this, key] {
			try {
				auto info = wde::DeviceInformation::CreateFromIdAsync(winrt::hstring(key.toStdWString())).get();
				auto r = info.Pairing().UnpairAsync().get();
				if (r.Status() != wde::DeviceUnpairingResultStatus::Unpaired) qCWarning(logBt) << "bluetooth: unpair failed";
			} catch (...) {
				qCWarning(logBt) << "bluetooth: unpair failed";
			}
			this->schedule();
		});
	}

	int adapterPresentBlocking() override {
		int present = -1;
		this->mWorker.postBlocking([&] {
			try {
				present = wdb::BluetoothAdapter::GetDefaultAsync().get() ? 1 : 0;
			} catch (...) {
				present = -1;
			}
		});
		return present;
	}

private:
	void schedule() {
		if (this->mDebounce && !this->mDebounce->isActive()) this->mDebounce->start();
	}

	void startWatchers() {
		auto props = winrt::single_threaded_vector<winrt::hstring>({kIsConnected});
		for (const auto& aqs: {wdb::BluetoothDevice::GetDeviceSelectorFromPairingState(true),
		                       wdb::BluetoothLEDevice::GetDeviceSelectorFromPairingState(true)}) {
			try {
				auto w = wde::DeviceInformation::CreateWatcher(aqs, props, wde::DeviceInformationKind::AssociationEndpoint);
				w.Added([this](auto&&, auto&&) { this->mWorker.post([this] { if (this->mStarted) this->schedule(); }); });
				w.Updated([this](auto&&, auto&&) { this->mWorker.post([this] { this->schedule(); }); });
				w.Removed([this](auto&&, auto&&) { this->mWorker.post([this] { this->schedule(); }); });
				w.EnumerationCompleted([this](auto&&, auto&&) { this->mWorker.post([this] { this->mStarted = true; }); });
				w.Start();
				this->mWatchers.push_back(w);
			} catch (...) {}
		}
	}

	QHash<QString, double> batteries() {
		// Battery levels per container id; cached for 60 s (the PnP query is the costly part).
		auto now = QDateTime::currentMSecsSinceEpoch();
		if (now - this->mBatteryAt < 60000) return this->mBatteryCache;
		this->mBatteryAt = now;
		this->mBatteryCache.clear();
		try {
			auto props = winrt::single_threaded_vector<winrt::hstring>({kBattery, kPnpContainer});
			auto aqs = winrt::hstring(std::wstring(kBattery) + L":<>[]");
			auto list = wde::Pnp::PnpObject::FindAllAsync(wde::Pnp::PnpObjectType::Device, props, aqs).get();
			for (const auto& o: list) {
				auto p = o.Properties();
				auto level = p.HasKey(kBattery) ? numeric(p.Lookup(kBattery)) : -1;
				if (level < 0 || level > 100 || !p.HasKey(kPnpContainer)) continue;
				auto g = winrt::unbox_value_or<winrt::guid>(p.Lookup(kPnpContainer), winrt::guid {});
				this->mBatteryCache.insert(guidKey(g), level / 100.0);
			}
		} catch (...) {
			// Property or filter not supported: no battery levels.
		}
		return this->mBatteryCache;
	}

	void refresh() {
		BtSnapshot s;
		wdb::BluetoothAdapter adapter {nullptr};
		try {
			adapter = wdb::BluetoothAdapter::GetDefaultAsync().get();
		} catch (...) {}
		if (!adapter) {
			this->mService->postSnapshot(s);
			return;
		}
		s.present = true;
		s.address = formatAddress(adapter.BluetoothAddress());
		try {
			s.name = qstr(wde::DeviceInformation::CreateFromIdAsync(adapter.DeviceId()).get().Name());
		} catch (...) {
			s.name = "Bluetooth";
		}
		try {
			if (!this->mRadio) {
				this->mRadio = adapter.GetRadioAsync().get();
				if (this->mRadio) {
					this->mRadioRevoker = this->mRadio.StateChanged(winrt::auto_revoke, [this](auto&&, auto&&) {
						this->mWorker.post([this] { this->schedule(); });
					});
				}
			}
			if (this->mRadio) {
				switch (this->mRadio.State()) {
				case wdr::RadioState::On: s.state = 1; break;
				case wdr::RadioState::Disabled: s.state = 4; break; // hardware / policy block
				default: s.state = 0; break;
				}
			}
		} catch (...) {}

		auto battery = this->batteries();
		auto props = winrt::single_threaded_vector<winrt::hstring>({kIsConnected, kAddress, kContainer, kCodMajor, kCodMinor, kLeAppearance});
		bool le = false;
		QSet<QString> seenAddresses;
		for (const auto& aqs: {wdb::BluetoothDevice::GetDeviceSelectorFromPairingState(true),
		                       wdb::BluetoothLEDevice::GetDeviceSelectorFromPairingState(true)}) {
			try {
				auto list = wde::DeviceInformation::FindAllAsync(aqs, props, wde::DeviceInformationKind::AssociationEndpoint).get();
				for (const auto& info: list) {
					DeviceSnapshot d;
					d.key = qstr(info.Id());
					d.name = qstr(info.Name());
					d.address = qstr(winrt::unbox_value_or<winrt::hstring>(prop(info, kAddress), L"")).toUpper();
					d.connected = winrt::unbox_value_or<bool>(prop(info, kIsConnected), false);
					d.paired = true;
					d.icon = le ? iconForLe(numeric(prop(info, kLeAppearance))) : iconForClassic(numeric(prop(info, kCodMajor)), numeric(prop(info, kCodMinor)));
					auto container = winrt::unbox_value_or<winrt::guid>(prop(info, kContainer), winrt::guid {});
					auto cid = guidKey(container);
					if (battery.contains(cid)) {
						d.batteryAvailable = true;
						d.battery = battery.value(cid);
					}
					// Dual-mode devices show up as Classic and LE: keep the first.
					if (!d.address.isEmpty() && seenAddresses.contains(d.address)) continue;
					seenAddresses.insert(d.address);
					s.devices.append(d);
				}
			} catch (...) {}
			le = true;
		}
		this->mService->postSnapshot(s);
	}

	BluetoothService* mService;
	winsvc::ServiceWorker mWorker;
	wdr::Radio mRadio {nullptr};
	wdr::Radio::StateChanged_revoker mRadioRevoker;
	std::vector<wde::DeviceWatcher> mWatchers;
	QTimer* mDebounce = nullptr;
	QTimer* mPoll = nullptr;
	QHash<QString, double> mBatteryCache;
	qint64 mBatteryAt = 0;
	bool mStarted = false;
};

} // namespace

BtBackend* BtBackend::create(BluetoothService* service) {
	auto* b = new Backend(service); // NOLINT: process lifetime
	b->start();
	return b;
}

} // namespace qmlhost::bluetooth
