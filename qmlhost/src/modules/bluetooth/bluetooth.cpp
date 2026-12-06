#include "bluetooth.hpp"

#include <qhash.h>
#include <qloggingcategory.h>

#include "backend.hpp"
#include "modules/support/stubhost.hpp"
#include "modules/winsvc/winsvc.hpp"

Q_LOGGING_CATEGORY(logBt, "qmlhost.bluetooth", QtInfoMsg);

namespace qmlhost::bluetooth {

namespace {
const char* kModule = "Quickshell.Bluetooth";
constexpr int kEnabled = 1;
constexpr int kEnabling = 2;
constexpr int kDisabling = 3;
} // namespace

// ---- BluetoothDevice --------------------------------------------------------------------

BluetoothDevice::BluetoothDevice(const DeviceSnapshot& s, BluetoothAdapter* adapter, bool fake, QObject* parent)
    : QObject(parent), mAdapter(adapter), mFake(fake) {
	this->d.key = s.key;
	auto addr = s.address;
	this->mPath = "/org/bluez/hci0/dev_" + addr.replace(':', '_');
	this->apply(s);
}

void BluetoothDevice::apply(const DeviceSnapshot& s) {
	auto old = this->d;
	auto oldName = this->name();
	this->d = s;
	if (old.address != s.address) emit this->addressChanged();
	if (old.name != s.name) emit this->deviceNameChanged();
	if (oldName != this->name()) emit this->nameChanged();
	if (old.icon != s.icon) emit this->iconChanged();
	if (old.connected != s.connected) {
		emit this->connectedChanged();
		emit this->stateChanged();
	}
	if (old.paired != s.paired) {
		emit this->pairedChanged();
		emit this->bondedChanged();
		emit this->trustedChanged();
	}
	if (old.batteryAvailable != s.batteryAvailable) emit this->batteryAvailableChanged();
	if (old.battery != s.battery) emit this->batteryChanged();
}

void BluetoothDevice::setName(const QString& name) {
	// Windows has no per-app alias API; keep it locally like an alias.
	auto before = this->name();
	this->mAlias = name;
	if (before != this->name()) emit this->nameChanged();
}

void BluetoothDevice::setConnected(bool connected) {
	if (connected) this->connect();
	else this->disconnect();
}

void BluetoothDevice::connect() {
	StubHost::warnUnsupported(kModule, "BluetoothDevice.connect (Windows connects paired devices itself)");
}
void BluetoothDevice::disconnect() {
	StubHost::warnUnsupported(kModule, "BluetoothDevice.disconnect (not available to desktop apps)");
}
void BluetoothDevice::pair() { StubHost::warnUnsupported(kModule, "BluetoothDevice.pair (use Windows Settings)"); }
void BluetoothDevice::cancelPair() {}
void BluetoothDevice::forget() {
	if (this->mFake) {
		StubHost::warnUnsupported(kModule, "BluetoothDevice.forget (fake data)");
		return;
	}
	BluetoothService::instance()->forget(this->d.key);
}
void BluetoothDevice::setTrusted(bool) { StubHost::warnUnsupported(kModule, "BluetoothDevice.trusted"); }
void BluetoothDevice::setBlocked(bool) { StubHost::warnUnsupported(kModule, "BluetoothDevice.blocked"); }
void BluetoothDevice::setWakeAllowed(bool) { StubHost::warnUnsupported(kModule, "BluetoothDevice.wakeAllowed"); }

// ---- BluetoothAdapter -------------------------------------------------------------------

BluetoothAdapter::BluetoothAdapter(bool fake, QObject* parent): QObject(parent), mFake(fake) {}

void BluetoothAdapter::applyAdapter(const QString& name, int state) {
	if (name != this->mName) {
		this->mName = name;
		emit this->nameChanged();
	}
	if (state != this->mState) {
		bool wasEnabled = this->enabled();
		this->mState = state;
		emit this->stateChanged();
		if (wasEnabled != this->enabled()) emit this->enabledChanged();
	}
}

void BluetoothAdapter::setEnabled(bool enabled) {
	if (enabled == this->enabled()) return;
	if (this->mFake) {
		this->mState = enabled ? kEnabled : 0;
		emit this->stateChanged();
		emit this->enabledChanged();
		return;
	}
	this->mState = enabled ? kEnabling : kDisabling;
	emit this->stateChanged();
	BluetoothService::instance()->setRadio(enabled);
}

void BluetoothAdapter::setDiscoverable(bool v) {
	if (v == this->mDiscoverable) return;
	this->mDiscoverable = v;
	emit this->discoverableChanged();
	if (v) StubHost::warnUnsupported(kModule, "BluetoothAdapter.discoverable (Windows Settings controls it)");
}
void BluetoothAdapter::setDiscoverableTimeout(quint32 v) {
	if (v == this->mDiscoverableTimeout) return;
	this->mDiscoverableTimeout = v;
	emit this->discoverableTimeoutChanged();
}
void BluetoothAdapter::setDiscovering(bool v) {
	if (v == this->mDiscovering) return;
	this->mDiscovering = v;
	emit this->discoveringChanged();
	if (v) StubHost::warnUnsupported(kModule, "BluetoothAdapter.discovering (unpaired devices are not listed)");
}
void BluetoothAdapter::setPairable(bool v) {
	if (v == this->mPairable) return;
	this->mPairable = v;
	emit this->pairableChanged();
}
void BluetoothAdapter::setPairableTimeout(quint32 v) {
	if (v == this->mPairableTimeout) return;
	this->mPairableTimeout = v;
	emit this->pairableTimeoutChanged();
}

// ---- BluetoothService -------------------------------------------------------------------

BluetoothService* BluetoothService::instance() {
	static auto* svc = new BluetoothService(); // NOLINT: process lifetime, shared by engines
	return svc;
}

BluetoothService::BluetoothService() {
	this->mFake = stubConfig().fakeData;
	this->mAdapter = new BluetoothAdapter(this->mFake, this);
	if (this->mFake) {
		BtSnapshot s;
		s.present = true;
		s.name = "Sample Adapter";
		s.state = kEnabled;
		DeviceSnapshot hp {"fake-headphones", "00:11:22:33:44:55", "Headphones", "audio-headphones", true, true, true, 0.7};
		DeviceSnapshot mouse {"fake-mouse", "66:77:88:99:AA:BB", "Mouse", "input-mouse", false, true, false, 0};
		s.devices = {hp, mouse};
		this->apply(s);
		return;
	}
	this->mBackend = BtBackend::create(this);
}

void BluetoothService::postSnapshot(const BtSnapshot& s) {
	winsvc::toGui(this, [this, s] { this->apply(s); });
}

void BluetoothService::apply(const BtSnapshot& s) {
	if (s.present != this->mPresent) {
		this->mPresent = s.present;
		this->mAdapters.diffUpdate(s.present ? QList<BluetoothAdapter*> {this->mAdapter} : QList<BluetoothAdapter*> {});
		emit this->defaultAdapterChanged();
	}
	this->mAdapter->applyAdapter(s.name, s.state);

	QHash<QString, BluetoothDevice*> old;
	for (auto* d: this->mDevices.valueList()) old.insert(d->key(), d);
	QList<BluetoothDevice*> next;
	for (const auto& ds: s.devices) {
		auto* d = old.value(ds.key);
		if (d == nullptr) d = new BluetoothDevice(ds, this->mAdapter, this->mFake, this);
		else d->apply(ds);
		next.append(d);
	}
	this->mDevices.diffUpdate(next);
	this->mAdapter->deviceModel().diffUpdate(next);
	for (auto* d: old) {
		if (!next.contains(d)) d->deleteLater();
	}
}

void BluetoothService::setRadio(bool on) {
	if (this->mBackend) this->mBackend->setRadio(on);
}

void BluetoothService::forget(const QString& key) {
	if (this->mBackend) this->mBackend->unpair(key);
}

int BluetoothService::adapterPresentBlocking() {
	if (this->mFake) return 1;
	return this->mBackend ? this->mBackend->adapterPresentBlocking() : -1;
}

BluetoothQml::BluetoothQml(QObject* parent): QObject(parent) {
	QObject::connect(BluetoothService::instance(), &BluetoothService::defaultAdapterChanged, this, &BluetoothQml::defaultAdapterChanged);
}

} // namespace qmlhost::bluetooth
