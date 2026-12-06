#include "networking.hpp"

#include <qhash.h>
#include <qloggingcategory.h>

#include "backend.hpp"
#include "modules/support/stubhost.hpp"
#include "modules/winsvc/winsvc.hpp"

Q_LOGGING_CATEGORY(logNet, "qmlhost.networking", QtInfoMsg);

namespace qmlhost::networking {

namespace {
// Enum values (QML enum holders).
constexpr int kWifi = 1;
constexpr int kWired = 2;
constexpr int kConnecting = 1;
constexpr int kConnected = 2;
constexpr int kDisconnecting = 3;
constexpr int kDisconnected = 4;
constexpr int kNoSecrets = 1;
constexpr int kOpen = 10;
} // namespace

// ---- Network ----------------------------------------------------------------------------

Network::Network(NetworkDevice* device, QObject* parent): QObject(parent), mDevice(device) {}

void Network::apply(const NetworkSnapshot& s) {
	auto old = this->d;
	this->d = s;
	if (old.name != s.name) emit this->nameChanged();
	if (old.connected != s.connected) emit this->connectedChanged();
	if (old.known != s.known) emit this->knownChanged();
	if (old.state != s.state) {
		emit this->stateChanged();
		if ((old.state == kConnecting || old.state == kDisconnecting) != this->stateChanging()) emit this->stateChangingChanged();
	}
}

void Network::setState(int state) {
	if (state == this->d.state) return;
	bool wasChanging = this->stateChanging();
	this->d.state = state;
	emit this->stateChanged();
	if (wasChanging != this->stateChanging()) emit this->stateChangingChanged();
}

void Network::connect() {
	if (this->mDevice == nullptr || this->mDevice->type() != kWifi) return;
	auto* wifi = static_cast<WifiNetwork*>(this);
	if (!this->d.known && wifi->security() != kOpen) {
		emit this->connectionFailed(kNoSecrets);
		return;
	}
	NetworkingService::instance()->connectNetwork(this);
}

void Network::connectWithSettings(QObject* /*settings*/) {
	StubHost::warnUnsupported("Quickshell.Networking", "Network.connectWithSettings (NetworkManager only)");
	this->connect();
}

void Network::disconnect() {
	if (!this->d.connected || this->mDevice == nullptr) return;
	NetworkingService::instance()->disconnectDevice(this->mDevice);
}

void Network::forget() {
	if (!this->d.known) return;
	NetworkingService::instance()->forgetNetwork(this);
}

void WifiNetwork::apply(const NetworkSnapshot& s) {
	auto old = this->d;
	Network::apply(s);
	if (old.signal != s.signal) emit this->signalStrengthChanged();
	if (old.security != s.security) emit this->securityChanged();
}

void WifiNetwork::connectWithPsk(const QString& psk) {
	if (psk.isEmpty()) {
		emit this->connectionFailed(kNoSecrets);
		return;
	}
	NetworkingService::instance()->connectNetwork(this, psk);
}

// ---- devices ----------------------------------------------------------------------------

NetworkDevice::NetworkDevice(const QString& key, int type, QObject* parent): QObject(parent), mKey(key), mType(type) {}

void NetworkDevice::setAutoconnect(bool autoconnect) {
	if (autoconnect == this->d.autoconnect) return;
	this->d.autoconnect = autoconnect;
	emit this->autoconnectChanged();
	StubHost::warnUnsupported("Quickshell.Networking", "NetworkDevice.autoconnect (kept locally)");
}

void NetworkDevice::apply(const DeviceSnapshot& s) {
	auto old = this->d;
	this->d = s;
	if (!old.key.isEmpty()) this->d.autoconnect = old.autoconnect; // local setting wins
	if (old.name != s.name) emit this->nameChanged();
	if (old.address != s.address) emit this->addressChanged();
	if (old.connected != s.connected) emit this->connectedChanged();
	if (old.state != s.state) emit this->stateChanged();
}

void NetworkDevice::disconnect() { NetworkingService::instance()->disconnectDevice(this); }

WifiDevice::WifiDevice(const QString& key, QObject* parent): NetworkDevice(key, kWifi, parent) {
	this->mScanTimer.setInterval(10000);
	QObject::connect(&this->mScanTimer, &QTimer::timeout, this, [this] { NetworkingService::instance()->scan(this); });
}

void WifiDevice::setScannerEnabled(bool enabled) {
	if (enabled == this->mScanner) return;
	this->mScanner = enabled;
	emit this->scannerEnabledChanged();
	if (enabled) {
		NetworkingService::instance()->scan(this);
		this->mScanTimer.start();
	} else {
		this->mScanTimer.stop();
	}
}

void WifiDevice::apply(const DeviceSnapshot& s) {
	auto oldMode = this->d.mode;
	NetworkDevice::apply(s);
	if (oldMode != s.mode) emit this->modeChanged();
	QHash<QString, Network*> old;
	for (auto* n: this->mNetworks.valueList()) old.insert(n->name(), n);
	QList<Network*> next;
	for (const auto& ns: s.networks) {
		auto* n = old.value(ns.name);
		if (n == nullptr) n = new WifiNetwork(this, this);
		// Keep an optimistic "connecting" state until the backend reports a result.
		auto snap = ns;
		if (n->state() == kConnecting && !ns.connected && ns.state == kDisconnected) snap.state = kConnecting;
		n->apply(snap);
		next.append(n);
	}
	this->mNetworks.diffUpdate(next);
	for (auto* n: old) {
		if (!next.contains(n)) n->deleteLater();
	}
}

WiredDevice::WiredDevice(const QString& key, QObject* parent): NetworkDevice(key, kWired, parent) {
	this->mNetwork = new Network(this, this);
}

void WiredDevice::apply(const DeviceSnapshot& s) {
	bool oldLink = this->d.hasLink;
	auto oldSpeed = this->d.linkSpeed;
	NetworkDevice::apply(s);
	NetworkSnapshot ns;
	ns.name = s.name;
	ns.connected = s.connected;
	ns.known = true;
	ns.state = s.connected ? kConnected : kDisconnected;
	this->mNetwork->apply(ns);
	this->mNetworks.diffUpdate(s.hasLink ? QList<Network*> {this->mNetwork} : QList<Network*> {});
	if (oldLink != s.hasLink) {
		emit this->hasLinkChanged();
		emit this->networkChanged();
	}
	if (oldSpeed != s.linkSpeed) emit this->linkSpeedChanged();
}

// ---- NetworkingService ------------------------------------------------------------------

NetworkingService* NetworkingService::instance() {
	static auto* svc = new NetworkingService(); // NOLINT: process lifetime, shared by engines
	return svc;
}

NetworkingService::NetworkingService() {
	this->mFake = stubConfig().fakeData;
	if (this->mFake) {
		NetSnapshot s;
		s.wifiEnabled = true;
		s.wifiHardwareEnabled = true;
		s.connectivity = 4;
		DeviceSnapshot wifi;
		wifi.key = "wlan0";
		wifi.type = kWifi;
		wifi.name = "wlan0";
		wifi.address = "AA:BB:CC:DD:EE:FF";
		wifi.connected = true;
		wifi.state = kConnected;
		wifi.mode = 1;
		NetworkSnapshot home {"HomeWifi", true, true, kConnected, 0.8, 3, "HomeWifi"};
		NetworkSnapshot cafe {"CoffeeShop", false, false, kDisconnected, 0.45, kOpen, ""};
		NetworkSnapshot neighbor {"Neighbor", false, false, kDisconnected, 0.3, 1, ""};
		wifi.networks = {home, cafe, neighbor};
		s.devices = {wifi};
		this->apply(s);
		return;
	}
	this->mBackend = NetBackend::create(this);
	// First snapshot synchronously (a few ms: cached WLAN list, interface table, NLM).
	if (this->mBackend) this->apply(this->mBackend->snapshotBlocking());
}

void NetworkingService::postSnapshot(const NetSnapshot& s) {
	winsvc::toGui(this, [this, s] { this->apply(s); });
}

void NetworkingService::postConnectionFailed(const QString& deviceKey, const QString& ssid, int reason) {
	winsvc::toGui(this, [this, deviceKey, ssid, reason] {
		for (auto* dev: this->mDevices.valueList()) {
			if (dev->key() != deviceKey) continue;
			for (auto* n: dev->networkModel().valueList()) {
				if (n->name() != ssid) continue;
				n->setState(n->connected() ? kConnected : kDisconnected);
				emit n->connectionFailed(reason);
			}
		}
	});
}

void NetworkingService::apply(const NetSnapshot& s) {
	QHash<QString, NetworkDevice*> old;
	for (auto* d: this->mDevices.valueList()) old.insert(d->key(), d);
	QList<NetworkDevice*> next;
	for (const auto& ds: s.devices) {
		auto* d = old.value(ds.key);
		if (d != nullptr && d->type() != ds.type) d = nullptr;
		if (d == nullptr) {
			if (ds.type == kWifi) d = new WifiDevice(ds.key, this);
			else d = new WiredDevice(ds.key, this);
		}
		d->apply(ds);
		next.append(d);
	}
	this->mDevices.diffUpdate(next);
	for (auto* d: old) {
		if (!next.contains(d)) d->deleteLater();
	}
	if (s.wifiEnabled != this->mWifiEnabled) {
		this->mWifiEnabled = s.wifiEnabled;
		emit this->wifiEnabledChanged();
	}
	if (s.wifiHardwareEnabled != this->mWifiHardware) {
		this->mWifiHardware = s.wifiHardwareEnabled;
		emit this->wifiHardwareEnabledChanged();
	}
	if (s.connectivity != this->mConnectivity) {
		this->mConnectivity = s.connectivity;
		emit this->connectivityChanged();
	}
}

void NetworkingService::setWifiEnabled(bool enabled) {
	if (enabled == this->mWifiEnabled) return;
	if (this->mFake) {
		this->mWifiEnabled = enabled;
		emit this->wifiEnabledChanged();
		return;
	}
	if (this->mBackend) this->mBackend->setWifiRadio(enabled);
}

void NetworkingService::checkConnectivity() {
	if (this->mBackend) this->mBackend->refresh();
}

void NetworkingService::connectNetwork(Network* network, const QString& psk) {
	if (this->mFake) {
		StubHost::warnUnsupported("Quickshell.Networking", "Network.connect (fake data)");
		return;
	}
	if (this->mBackend == nullptr || network->device() == nullptr) return;
	auto* wifi = qobject_cast<WifiNetwork*>(network);
	network->setState(kConnecting);
	this->mBackend->connectWifi(network->device()->key(), network->name(), network->profile(),
	                            wifi ? wifi->security() : kOpen, psk);
}

void NetworkingService::disconnectDevice(NetworkDevice* device) {
	if (this->mFake) {
		StubHost::warnUnsupported("Quickshell.Networking", "disconnect (fake data)");
		return;
	}
	if (this->mBackend == nullptr || device->type() != kWifi) {
		StubHost::warnUnsupported("Quickshell.Networking", "WiredDevice.disconnect");
		return;
	}
	for (auto* n: device->networkModel().valueList()) {
		if (n->connected()) n->setState(kDisconnecting);
	}
	this->mBackend->disconnectWifi(device->key());
}

void NetworkingService::forgetNetwork(Network* network) {
	if (this->mFake || this->mBackend == nullptr || network->device() == nullptr) return;
	this->mBackend->forgetWifi(network->device()->key(), network->profile().isEmpty() ? network->name() : network->profile());
}

void NetworkingService::scan(NetworkDevice* device) {
	if (this->mBackend) this->mBackend->scan(device->key());
}

int NetworkingService::wlanInterfaceCountBlocking() {
	if (this->mFake) return 1;
	return this->mBackend ? this->mBackend->wlanInterfaceCountBlocking() : -1;
}

// ---- singleton --------------------------------------------------------------------------

NetworkingQml::NetworkingQml(QObject* parent): QObject(parent) {
	auto* svc = NetworkingService::instance();
	QObject::connect(svc, &NetworkingService::wifiEnabledChanged, this, &NetworkingQml::wifiEnabledChanged);
	QObject::connect(svc, &NetworkingService::wifiHardwareEnabledChanged, this, &NetworkingQml::wifiHardwareEnabledChanged);
	QObject::connect(svc, &NetworkingService::connectivityChanged, this, &NetworkingQml::connectivityChanged);
}

} // namespace qmlhost::networking
