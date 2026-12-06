// Windows backend for Quickshell.Networking. Everything runs on one MTA worker thread; the
// public entry points only post to it. Windows / WinRT headers come before Qt's.
// clang-format off
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <wlanapi.h>
#include <iphlpapi.h>
#include <netioapi.h>
#include <netlistmgr.h>
#include <wrl/client.h>
#include <winrt/base.h>
#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.Foundation.Collections.h>
#include <winrt/Windows.Devices.Radios.h>
// clang-format on

#include "backend.hpp"

#include <algorithm>

#include <qhash.h>
#include <qloggingcategory.h>
#include <qtimer.h>
#include <quuid.h>

#include "modules/winsvc/winsvc.hpp"

Q_DECLARE_LOGGING_CATEGORY(logNet);

using Microsoft::WRL::ComPtr;

namespace qmlhost::networking {

namespace {

constexpr int kWifi = 1;
constexpr int kWired = 2;
constexpr int kConnecting = 1;
constexpr int kConnected = 2;
constexpr int kDisconnecting = 3;
constexpr int kDisconnected = 4;
// ConnectionFailReason
constexpr int kNoSecrets = 1;
constexpr int kClientFailed = 3;
constexpr int kNetworkLost = 5;
// WifiSecurityType
constexpr int kSae = 1;
constexpr int kWpa2Psk = 3;
constexpr int kWpaPsk = 5;
constexpr int kOpen = 10;

QString ssidString(const DOT11_SSID& ssid) {
	return QString::fromUtf8(reinterpret_cast<const char*>(ssid.ucSSID), static_cast<int>(std::min<ULONG>(ssid.uSSIDLength, 32)));
}

QString macString(const UCHAR* addr, ULONG len) {
	QStringList parts;
	for (ULONG i = 0; i < len; i++) parts.append(QString("%1").arg(addr[i], 2, 16, QChar('0')).toUpper());
	return parts.join(':');
}

QString guidString(const GUID& g) {
	return QUuid(g).toString(QUuid::WithBraces);
}

int securityOf(const WLAN_AVAILABLE_NETWORK& n) {
	switch (static_cast<int>(n.dot11DefaultAuthAlgorithm)) {
	case 1: return n.bSecurityEnabled ? 6 : kOpen; // open (WEP if secured)
	case 2: return 6;                              // shared key: static WEP
	case 3: return 4;                              // WPA enterprise
	case 4: return kWpaPsk;
	case 6: return 2;                              // RSNA: WPA2 enterprise
	case 7: return kWpa2Psk;
	case 8: return 0;                              // WPA3 enterprise 192-bit
	case 9: return kSae;
	case 10: return 9;                             // OWE
	case 11: return 2;                             // WPA3 enterprise
	default: return 11;
	}
}

int stateOf(WLAN_INTERFACE_STATE s) {
	switch (s) {
	case wlan_interface_state_connected: return kConnected;
	case wlan_interface_state_associating:
	case wlan_interface_state_discovering:
	case wlan_interface_state_authenticating: return kConnecting;
	case wlan_interface_state_disconnecting: return kDisconnecting;
	default: return kDisconnected;
	}
}

QString xmlEscape(const QString& s) {
	QString o = s;
	o.replace('&', "&amp;").replace('<', "&lt;").replace('>', "&gt;").replace('"', "&quot;").replace('\'', "&apos;");
	return o;
}

QString profileXml(const QString& ssid, int security, const QString& psk) {
	QString auth = "open";
	QString enc = "none";
	if (security == kWpa2Psk) {
		auth = "WPA2PSK";
		enc = "AES";
	} else if (security == kWpaPsk) {
		auth = "WPAPSK";
		enc = "AES";
	} else if (security == kSae) {
		auth = "WPA3SAE";
		enc = "AES";
	}
	auto name = xmlEscape(ssid);
	QString key;
	if (!psk.isEmpty() && auth != "open") {
		key = QString("<sharedKey><keyType>passPhrase</keyType><protected>false</protected><keyMaterial>%1</keyMaterial></sharedKey>")
		          .arg(xmlEscape(psk));
	}
	return QString(R"(<?xml version="1.0"?>
<WLANProfile xmlns="http://www.microsoft.com/networking/WLAN/profile/v1">
<name>%1</name>
<SSIDConfig><SSID><name>%1</name></SSID></SSIDConfig>
<connectionType>ESS</connectionType>
<connectionMode>auto</connectionMode>
<MSM><security><authEncryption><authentication>%2</authentication><encryption>%3</encryption><useOneX>false</useOneX></authEncryption>%4</security></MSM>
</WLANProfile>)")
	    .arg(name, auth, enc, key);
}

class Backend: public NetBackend {
public:
	explicit Backend(NetworkingService* svc): mService(svc), mWorker("qmlhost-net") {}

	void init() {
		this->mWorker.postBlocking([this] {
			DWORD ver = 0;
			auto err = WlanOpenHandle(2, nullptr, &ver, &this->mWlan);
			if (err != ERROR_SUCCESS) {
				this->mWlan = nullptr;
				qCInfo(logNet) << "networking: WLAN service unavailable (" << err << "); wired only";
			} else {
				WlanRegisterNotification(this->mWlan, WLAN_NOTIFICATION_SOURCE_ACM | WLAN_NOTIFICATION_SOURCE_MSM, TRUE,
				                         &Backend::wlanCallback, this, nullptr, nullptr);
			}
			if (FAILED(CoCreateInstance(CLSID_NetworkListManager, nullptr, CLSCTX_ALL, IID_PPV_ARGS(&this->mNlm)))) {
				qCInfo(logNet) << "networking: INetworkListManager unavailable";
			}
			NotifyIpInterfaceChange(AF_UNSPEC, &Backend::ipCallback, this, FALSE, &this->mIpNotify);
			this->mDebounce = new QTimer(this->mWorker.context());
			this->mDebounce->setSingleShot(true);
			this->mDebounce->setInterval(300);
			QObject::connect(this->mDebounce, &QTimer::timeout, this->mWorker.context(), [this] {
				this->mService->postSnapshot(this->build());
			});
			this->mPoll = new QTimer(this->mWorker.context());
			this->mPoll->setInterval(20000);
			QObject::connect(this->mPoll, &QTimer::timeout, this->mWorker.context(), [this] {
				this->mService->postSnapshot(this->build());
			});
			this->mPoll->start();
		});
		this->mWorker.setShutdown([this] {
			if (this->mIpNotify) CancelMibChangeNotify2(this->mIpNotify);
			this->mIpNotify = nullptr;
			if (this->mWlan) {
				WlanRegisterNotification(this->mWlan, WLAN_NOTIFICATION_SOURCE_NONE, TRUE, nullptr, nullptr, nullptr, nullptr);
				WlanCloseHandle(this->mWlan, nullptr);
			}
			this->mWlan = nullptr;
			this->mNlm.Reset();
			delete this->mDebounce;
			delete this->mPoll;
			this->mDebounce = this->mPoll = nullptr;
		});
	}

	NetSnapshot snapshotBlocking() override {
		NetSnapshot s;
		this->mWorker.postBlocking([&] { s = this->build(); });
		return s;
	}

	int wlanInterfaceCountBlocking() override {
		int count = -1;
		this->mWorker.postBlocking([&] {
			if (!this->mWlan) return;
			PWLAN_INTERFACE_INFO_LIST list = nullptr;
			if (WlanEnumInterfaces(this->mWlan, nullptr, &list) == ERROR_SUCCESS) {
				count = static_cast<int>(list->dwNumberOfItems);
				WlanFreeMemory(list);
			}
		});
		return count;
	}

	void refresh() override {
		this->mWorker.post([this] { this->schedule(); });
	}

	void scan(const QString& key) override {
		this->mWorker.post([this, key] {
			GUID g;
			if (!this->mWlan || !this->guidFor(key, &g)) return;
			WlanScan(this->mWlan, &g, nullptr, nullptr, nullptr);
		});
	}

	void connectWifi(const QString& key, const QString& ssid, const QString& profile, int security, const QString& psk) override {
		this->mWorker.post([this, key, ssid, profile, security, psk] {
			GUID g;
			if (!this->mWlan || !this->guidFor(key, &g)) return;
			QString useProfile = profile;
			if (!psk.isEmpty() || (profile.isEmpty() && security == kOpen)) {
				if (!psk.isEmpty() && security != kWpa2Psk && security != kWpaPsk && security != kSae) {
					qCWarning(logNet) << "networking: connectWithPsk needs a WPA/WPA2/WPA3 personal network";
					this->mService->postConnectionFailed(key, ssid, kClientFailed);
					return;
				}
				auto xml = profileXml(ssid, security, psk).toStdWString();
				DWORD reason = 0;
				auto err = WlanSetProfile(this->mWlan, &g, 0, xml.c_str(), nullptr, TRUE, nullptr, &reason);
				if (err != ERROR_SUCCESS) {
					qCWarning(logNet) << "networking: WlanSetProfile failed" << err << reason;
					this->mService->postConnectionFailed(key, ssid, kClientFailed);
					return;
				}
				useProfile = ssid;
			}
			if (useProfile.isEmpty()) {
				this->mService->postConnectionFailed(key, ssid, kNoSecrets);
				return;
			}
			auto wprofile = useProfile.toStdWString();
			WLAN_CONNECTION_PARAMETERS params {};
			params.wlanConnectionMode = wlan_connection_mode_profile;
			params.strProfile = wprofile.c_str();
			params.dot11BssType = dot11_BSS_type_any;
			auto err = WlanConnect(this->mWlan, &g, &params, nullptr);
			if (err != ERROR_SUCCESS) {
				qCWarning(logNet) << "networking: WlanConnect failed" << err;
				this->mService->postConnectionFailed(key, ssid, kClientFailed);
				return;
			}
			this->mPending.insert(key, ssid);
		});
	}

	void disconnectWifi(const QString& key) override {
		this->mWorker.post([this, key] {
			GUID g;
			if (this->mWlan && this->guidFor(key, &g)) WlanDisconnect(this->mWlan, &g, nullptr);
		});
	}

	void forgetWifi(const QString& key, const QString& profile) override {
		this->mWorker.post([this, key, profile] {
			GUID g;
			if (!this->mWlan || !this->guidFor(key, &g)) return;
			auto w = profile.toStdWString();
			auto err = WlanDeleteProfile(this->mWlan, &g, w.c_str(), nullptr);
			if (err != ERROR_SUCCESS) qCWarning(logNet) << "networking: WlanDeleteProfile failed" << err;
			this->schedule();
		});
	}

	void setWifiRadio(bool on) override {
		this->mWorker.post([this, on] {
			using namespace winrt::Windows::Devices::Radios;
			try {
				if (Radio::RequestAccessAsync().get() != RadioAccessStatus::Allowed) {
					qCWarning(logNet) << "networking: radio access denied; cannot toggle Wi-Fi";
					return;
				}
				bool any = false;
				for (const auto& r: Radio::GetRadiosAsync().get()) {
					if (r.Kind() != RadioKind::WiFi) continue;
					any = true;
					r.SetStateAsync(on ? RadioState::On : RadioState::Off).get();
				}
				if (!any) qCInfo(logNet) << "networking: no Wi-Fi radio to toggle";
			} catch (...) {
				qCWarning(logNet) << "networking: Wi-Fi radio toggle failed";
			}
			this->schedule();
		});
	}

private:
	void schedule() {
		if (this->mDebounce && !this->mDebounce->isActive()) this->mDebounce->start();
	}

	bool guidFor(const QString& key, GUID* out) const {
		QUuid u(key);
		if (u.isNull()) return false;
		*out = u;
		return true;
	}

	static void WINAPI wlanCallback(PWLAN_NOTIFICATION_DATA data, PVOID ctx) {
		auto* self = static_cast<Backend*>(ctx);
		if (data == nullptr || self == nullptr) return;
		if (data->NotificationSource == WLAN_NOTIFICATION_SOURCE_ACM
		    && (data->NotificationCode == wlan_notification_acm_connection_attempt_fail
		        || data->NotificationCode == wlan_notification_acm_connection_complete)
		    && data->pData != nullptr && data->dwDataSize >= sizeof(WLAN_CONNECTION_NOTIFICATION_DATA)) {
			auto* c = static_cast<PWLAN_CONNECTION_NOTIFICATION_DATA>(data->pData);
			auto key = guidString(data->InterfaceGuid);
			auto ssid = ssidString(c->dot11Ssid);
			auto reason = c->wlanReasonCode;
			bool failed = data->NotificationCode == wlan_notification_acm_connection_attempt_fail || reason != WLAN_REASON_CODE_SUCCESS;
			self->mWorker.post([self, key, ssid, reason, failed] {
				if (failed && self->mPending.value(key) == ssid) {
					// MSMSEC reason codes are security failures: most often a wrong or missing key.
					bool security = reason >= WLAN_REASON_CODE_MSMSEC_BASE && reason <= WLAN_REASON_CODE_MSMSEC_END;
					self->mService->postConnectionFailed(key, ssid, security ? kNoSecrets : kClientFailed);
				}
				self->mPending.remove(key);
				self->schedule();
			});
			return;
		}
		if (data->NotificationSource == WLAN_NOTIFICATION_SOURCE_ACM && data->NotificationCode == wlan_notification_acm_disconnected) {
			auto key = guidString(data->InterfaceGuid);
			self->mWorker.post([self, key] {
				Q_UNUSED(key);
				self->schedule();
			});
			return;
		}
		self->mWorker.post([self] { self->schedule(); });
	}

	static void NETIOAPI_API_ ipCallback(PVOID ctx, PMIB_IPINTERFACE_ROW, MIB_NOTIFICATION_TYPE) {
		auto* self = static_cast<Backend*>(ctx);
		if (self) self->mWorker.post([self] { self->schedule(); });
	}

	NetSnapshot build() {
		NetSnapshot s;
		QHash<QString, MIB_IF_ROW2> rowsByGuid;
		PMIB_IF_TABLE2 table = nullptr;
		if (GetIfTable2(&table) == NO_ERROR) {
			for (ULONG i = 0; i < table->NumEntries; i++) {
				const auto& row = table->Table[i];
				rowsByGuid.insert(guidString(row.InterfaceGuid), row);
				// Physical Ethernet adapters only (no virtual switches, VPNs or filters).
				if (row.Type != IF_TYPE_ETHERNET_CSMACD || !row.InterfaceAndOperStatusFlags.HardwareInterface
				    || !row.InterfaceAndOperStatusFlags.ConnectorPresent || row.InterfaceAndOperStatusFlags.FilterInterface) {
					continue;
				}
				DeviceSnapshot d;
				d.key = guidString(row.InterfaceGuid);
				d.type = kWired;
				d.name = QString::fromWCharArray(row.Alias);
				d.address = macString(row.PhysicalAddress, row.PhysicalAddressLength);
				d.hasLink = row.MediaConnectState == MediaConnectStateConnected;
				d.connected = d.hasLink && row.OperStatus == IfOperStatusUp;
				d.state = d.connected ? kConnected : kDisconnected;
				d.linkSpeed = static_cast<quint32>(row.ReceiveLinkSpeed / 1000000ULL);
				s.devices.append(d);
			}
			FreeMibTable(table);
		}

		if (this->mWlan) {
			PWLAN_INTERFACE_INFO_LIST list = nullptr;
			if (WlanEnumInterfaces(this->mWlan, nullptr, &list) == ERROR_SUCCESS) {
				for (DWORD i = 0; i < list->dwNumberOfItems; i++) {
					const auto& info = list->InterfaceInfo[i];
					DeviceSnapshot d;
					d.key = guidString(info.InterfaceGuid);
					d.type = kWifi;
					auto row = rowsByGuid.find(d.key);
					d.name = row != rowsByGuid.end() ? QString::fromWCharArray(row->Alias) : QString::fromWCharArray(info.strInterfaceDescription);
					if (row != rowsByGuid.end()) d.address = macString(row->PhysicalAddress, row->PhysicalAddressLength);
					d.state = stateOf(info.isState);
					d.connected = d.state == kConnected;
					this->readWifi(info.InterfaceGuid, &d, &s);
					s.devices.append(d);
				}
				WlanFreeMemory(list);
			}
		}

		s.connectivity = 0;
		if (this->mNlm) {
			NLM_CONNECTIVITY c = NLM_CONNECTIVITY_DISCONNECTED;
			if (SUCCEEDED(this->mNlm->GetConnectivity(&c))) {
				if (c & (NLM_CONNECTIVITY_IPV4_INTERNET | NLM_CONNECTIVITY_IPV6_INTERNET)) s.connectivity = 4; // Full
				else if (c == NLM_CONNECTIVITY_DISCONNECTED) s.connectivity = 1;                                // None
				else s.connectivity = 3;                                                                     // Limited
			}
		}
		return s;
	}

	QString nlmConnectedName() {
		if (!this->mNlm) return {};
		ComPtr<IEnumNetworks> nets;
		if (FAILED(this->mNlm->GetNetworks(NLM_ENUM_NETWORK_CONNECTED, &nets))) return {};
		ComPtr<INetwork> net;
		ULONG fetched = 0;
		while (nets->Next(1, &net, &fetched) == S_OK && fetched == 1) {
			BSTR name = nullptr;
			if (SUCCEEDED(net->GetName(&name)) && name) {
				QString n = QString::fromWCharArray(name);
				SysFreeString(name);
				return n; // first connected network
			}
			net.Reset();
		}
		return {};
	}

	void readWifi(const GUID& guid, DeviceSnapshot* d, NetSnapshot* s) {
		// Radio state (software switch / hardware switch).
		DWORD size = 0;
		PWLAN_RADIO_STATE radio = nullptr;
		if (WlanQueryInterface(this->mWlan, &guid, wlan_intf_opcode_radio_state, nullptr, &size, reinterpret_cast<PVOID*>(&radio), nullptr) == ERROR_SUCCESS && radio) {
			for (DWORD p = 0; p < radio->dwNumberOfPhys && p < WLAN_MAX_PHY_INDEX; p++) {
				if (radio->PhyRadioState[p].dot11SoftwareRadioState == dot11_radio_state_on) s->wifiEnabled = true;
				if (radio->PhyRadioState[p].dot11HardwareRadioState == dot11_radio_state_on) s->wifiHardwareEnabled = true;
			}
			WlanFreeMemory(radio);
		}

		QString currentSsid;
		QString currentProfile;
		double currentSignal = 0;
		if (d->connected) {
			PWLAN_CONNECTION_ATTRIBUTES conn = nullptr;
			if (WlanQueryInterface(this->mWlan, &guid, wlan_intf_opcode_current_connection, nullptr, &size, reinterpret_cast<PVOID*>(&conn), nullptr) == ERROR_SUCCESS && conn) {
				currentSsid = ssidString(conn->wlanAssociationAttributes.dot11Ssid);
				currentProfile = QString::fromWCharArray(conn->strProfileName);
				currentSignal = conn->wlanAssociationAttributes.wlanSignalQuality / 100.0;
				WlanFreeMemory(conn);
			}
			if (currentSsid.isEmpty()) currentSsid = !currentProfile.isEmpty() ? currentProfile : this->nlmConnectedName();
		}

		QHash<QString, NetworkSnapshot> bySsid;
		QStringList order;
		PWLAN_AVAILABLE_NETWORK_LIST nl = nullptr;
		auto err = WlanGetAvailableNetworkList(this->mWlan, &guid, 0, nullptr, &nl);
		if (err == ERROR_SUCCESS && nl) {
			for (DWORD i = 0; i < nl->dwNumberOfItems; i++) {
				const auto& n = nl->Network[i];
				auto ssid = ssidString(n.dot11Ssid);
				if (ssid.isEmpty()) continue; // hidden network
				auto& e = bySsid[ssid];
				if (e.name.isEmpty()) {
					e.name = ssid;
					order.append(ssid);
				}
				e.signal = std::max(e.signal, n.wlanSignalQuality / 100.0);
				if (e.security == 11 || (n.dwFlags & WLAN_AVAILABLE_NETWORK_HAS_PROFILE)) e.security = securityOf(n);
				if (n.dwFlags & WLAN_AVAILABLE_NETWORK_HAS_PROFILE) {
					e.known = true;
					if (e.profile.isEmpty()) e.profile = QString::fromWCharArray(n.strProfileName);
				}
				if (n.dwFlags & WLAN_AVAILABLE_NETWORK_CONNECTED) {
					e.connected = true;
					if (n.strProfileName[0] != 0) e.profile = QString::fromWCharArray(n.strProfileName);
				}
			}
			WlanFreeMemory(nl);
		} else if (err == ERROR_ACCESS_DENIED && !this->mWarnedLocation) {
			this->mWarnedLocation = true;
			qCWarning(logNet) << "networking: Windows denied the Wi-Fi network list (turn on location access for desktop apps"
			                     " in Settings > Privacy & security > Location); showing the current network only";
		}
		if (d->connected && !currentSsid.isEmpty()) {
			auto& e = bySsid[currentSsid];
			if (e.name.isEmpty()) {
				e.name = currentSsid;
				order.prepend(currentSsid);
				e.known = true;
				e.profile = currentProfile;
				e.signal = currentSignal;
			}
			e.connected = true;
			if (e.profile.isEmpty()) e.profile = currentProfile;
		}
		for (const auto& ssid: order) {
			auto e = bySsid.value(ssid);
			e.state = e.connected ? kConnected : kDisconnected;
			if (e.connected && d->state == kConnecting) e.state = kConnecting;
			d->networks.append(e);
		}
		// Strongest first, the connected network on top (what the upstream lists show).
		std::stable_sort(d->networks.begin(), d->networks.end(), [](const NetworkSnapshot& a, const NetworkSnapshot& b) {
			if (a.connected != b.connected) return a.connected;
			return a.signal > b.signal;
		});
		Q_UNUSED(kNetworkLost);
	}

	NetworkingService* mService;
	winsvc::ServiceWorker mWorker;
	HANDLE mWlan = nullptr;
	HANDLE mIpNotify = nullptr;
	ComPtr<INetworkListManager> mNlm;
	QTimer* mDebounce = nullptr;
	QTimer* mPoll = nullptr;
	QHash<QString, QString> mPending; // device key -> SSID being connected
	bool mWarnedLocation = false;
};

} // namespace

NetBackend* NetBackend::create(NetworkingService* service) {
	auto* b = new Backend(service); // NOLINT: process lifetime
	b->init();
	return b;
}

} // namespace qmlhost::networking
