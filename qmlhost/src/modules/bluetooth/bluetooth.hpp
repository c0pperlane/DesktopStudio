#pragma once
// Quickshell.Bluetooth on Windows (WinRT Windows.Devices.Bluetooth / Radios).
//
//   Bluetooth         singleton: defaultAdapter (null without a Bluetooth adapter, as
//                     upstream), adapters, devices (paired devices).
//   BluetoothAdapter  name / adapterId ("hci0") / enabled (the Bluetooth radio; writes go
//                     through Windows.Devices.Radios) / state. discoverable, discovering and
//                     pairable are kept locally (Windows manages them in Settings).
//   BluetoothDevice   paired Classic and LE devices: name, address, icon (from the class of
//                     device / LE appearance), connected/state (ConnectionStatus events),
//                     battery when Windows publishes it (PnP battery property).
//                     connect()/disconnect()/pair() are not available to desktop apps and
//                     only log; forget() unpairs.
// WinRT runs on an MTA worker thread; paired devices are re-read every 15 s and on radio /
// connection changes. --fake-data: one adapter with "Headphones" and "Mouse" (stub samples).
//
// Enum holders (BluetoothAdapterState, BluetoothDeviceState) stay QML.

#include <qlist.h>
#include <qobject.h>
#include <qpointer.h>
#include <qqmlintegration.h>
#include <qstring.h>

#include "core/model.hpp"

namespace qmlhost::bluetooth {

struct DeviceSnapshot {
	QString key; // WinRT device id
	QString address;
	QString name;
	QString icon;
	bool connected = false;
	bool paired = true;
	bool batteryAvailable = false;
	double battery = 0;
};

struct BtSnapshot {
	bool present = false;
	QString name;
	QString address;
	int state = 0; // BluetoothAdapterState
	QList<DeviceSnapshot> devices;
};

class BluetoothAdapter;

class BluetoothDevice: public QObject {
	Q_OBJECT;
	QML_ELEMENT;
	QML_UNCREATABLE("BluetoothDevice instances come from Bluetooth.devices");
	Q_PROPERTY(QString address READ address NOTIFY addressChanged);
	Q_PROPERTY(QString name READ name WRITE setName NOTIFY nameChanged);
	Q_PROPERTY(QString deviceName READ deviceName NOTIFY deviceNameChanged);
	Q_PROPERTY(QString icon READ icon NOTIFY iconChanged);
	Q_PROPERTY(int state READ state NOTIFY stateChanged);
	Q_PROPERTY(bool connected READ connected WRITE setConnected NOTIFY connectedChanged);
	Q_PROPERTY(bool paired READ paired NOTIFY pairedChanged);
	Q_PROPERTY(bool bonded READ paired NOTIFY bondedChanged);
	Q_PROPERTY(bool pairing READ pairing NOTIFY pairingChanged);
	Q_PROPERTY(bool trusted READ trusted WRITE setTrusted NOTIFY trustedChanged);
	Q_PROPERTY(bool blocked READ blocked WRITE setBlocked NOTIFY blockedChanged);
	Q_PROPERTY(bool wakeAllowed READ wakeAllowed WRITE setWakeAllowed NOTIFY wakeAllowedChanged);
	Q_PROPERTY(bool batteryAvailable READ batteryAvailable NOTIFY batteryAvailableChanged);
	Q_PROPERTY(qreal battery READ battery NOTIFY batteryChanged);
	Q_PROPERTY(qmlhost::bluetooth::BluetoothAdapter* adapter READ adapter NOTIFY adapterChanged);
	Q_PROPERTY(QString dbusPath READ dbusPath CONSTANT);

public:
	BluetoothDevice(const DeviceSnapshot& s, BluetoothAdapter* adapter, bool fake, QObject* parent);

	[[nodiscard]] QString key() const { return this->d.key; }
	void apply(const DeviceSnapshot& s);

	[[nodiscard]] QString address() const { return this->d.address; }
	[[nodiscard]] QString name() const { return this->mAlias.isEmpty() ? this->d.name : this->mAlias; }
	void setName(const QString& name);
	[[nodiscard]] QString deviceName() const { return this->d.name; }
	[[nodiscard]] QString icon() const { return this->d.icon; }
	[[nodiscard]] int state() const { return this->d.connected ? 1 : 0; }
	[[nodiscard]] bool connected() const { return this->d.connected; }
	void setConnected(bool connected);
	[[nodiscard]] bool paired() const { return this->d.paired; }
	[[nodiscard]] bool pairing() const { return false; }
	[[nodiscard]] bool trusted() const { return this->d.paired; }
	void setTrusted(bool trusted);
	[[nodiscard]] bool blocked() const { return false; }
	void setBlocked(bool blocked);
	[[nodiscard]] bool wakeAllowed() const { return false; }
	void setWakeAllowed(bool allowed);
	[[nodiscard]] bool batteryAvailable() const { return this->d.batteryAvailable; }
	[[nodiscard]] qreal battery() const { return this->d.battery; }
	[[nodiscard]] BluetoothAdapter* adapter() const { return this->mAdapter; }
	[[nodiscard]] QString dbusPath() const { return this->mPath; }

	Q_INVOKABLE void connect();
	Q_INVOKABLE void disconnect();
	Q_INVOKABLE void pair();
	Q_INVOKABLE void cancelPair();
	Q_INVOKABLE void forget();

signals:
	void addressChanged();
	void nameChanged();
	void deviceNameChanged();
	void iconChanged();
	void stateChanged();
	void connectedChanged();
	void pairedChanged();
	void bondedChanged();
	void pairingChanged();
	void trustedChanged();
	void blockedChanged();
	void wakeAllowedChanged();
	void batteryAvailableChanged();
	void batteryChanged();
	void adapterChanged();

private:
	DeviceSnapshot d;
	QPointer<BluetoothAdapter> mAdapter;
	QString mAlias;
	QString mPath;
	bool mFake;
};

class BluetoothAdapter: public QObject {
	Q_OBJECT;
	QML_ELEMENT;
	QML_UNCREATABLE("BluetoothAdapter instances come from Bluetooth.adapters");
	Q_PROPERTY(QString name READ name NOTIFY nameChanged);
	Q_PROPERTY(bool enabled READ enabled WRITE setEnabled NOTIFY enabledChanged);
	Q_PROPERTY(int state READ state NOTIFY stateChanged);
	Q_PROPERTY(bool discoverable READ discoverable WRITE setDiscoverable NOTIFY discoverableChanged);
	Q_PROPERTY(quint32 discoverableTimeout READ discoverableTimeout WRITE setDiscoverableTimeout NOTIFY discoverableTimeoutChanged);
	Q_PROPERTY(bool discovering READ discovering WRITE setDiscovering NOTIFY discoveringChanged);
	Q_PROPERTY(bool pairable READ pairable WRITE setPairable NOTIFY pairableChanged);
	Q_PROPERTY(quint32 pairableTimeout READ pairableTimeout WRITE setPairableTimeout NOTIFY pairableTimeoutChanged);
	Q_PROPERTY(UntypedObjectModel* devices READ devices CONSTANT);
	Q_PROPERTY(QString adapterId READ adapterId CONSTANT);
	Q_PROPERTY(QString dbusPath READ dbusPath CONSTANT);

public:
	BluetoothAdapter(bool fake, QObject* parent);

	[[nodiscard]] QString name() const { return this->mName; }
	[[nodiscard]] bool enabled() const { return this->mState == 1; }
	void setEnabled(bool enabled);
	[[nodiscard]] int state() const { return this->mState; }
	[[nodiscard]] bool discoverable() const { return this->mDiscoverable; }
	void setDiscoverable(bool v);
	[[nodiscard]] quint32 discoverableTimeout() const { return this->mDiscoverableTimeout; }
	void setDiscoverableTimeout(quint32 v);
	[[nodiscard]] bool discovering() const { return this->mDiscovering; }
	void setDiscovering(bool v);
	[[nodiscard]] bool pairable() const { return this->mPairable; }
	void setPairable(bool v);
	[[nodiscard]] quint32 pairableTimeout() const { return this->mPairableTimeout; }
	void setPairableTimeout(quint32 v);
	[[nodiscard]] UntypedObjectModel* devices() { return &this->mDevices; }
	[[nodiscard]] ObjectModel<BluetoothDevice>& deviceModel() { return this->mDevices; }
	[[nodiscard]] QString adapterId() const { return QStringLiteral("hci0"); }
	[[nodiscard]] QString dbusPath() const { return QStringLiteral("/org/bluez/hci0"); }

	void applyAdapter(const QString& name, int state);

signals:
	void nameChanged();
	void enabledChanged();
	void stateChanged();
	void discoverableChanged();
	void discoverableTimeoutChanged();
	void discoveringChanged();
	void pairableChanged();
	void pairableTimeoutChanged();

private:
	QString mName;
	int mState = 0;
	bool mDiscoverable = false;
	quint32 mDiscoverableTimeout = 180;
	bool mDiscovering = false;
	bool mPairable = true;
	quint32 mPairableTimeout = 0;
	bool mFake;
	ObjectModel<BluetoothDevice> mDevices {this};
};

class BtBackend; // backend.cpp

// Process-wide service. GUI thread only.
class BluetoothService: public QObject {
	Q_OBJECT;

public:
	static BluetoothService* instance();

	[[nodiscard]] BluetoothAdapter* defaultAdapter() const { return this->mPresent ? this->mAdapter : nullptr; }
	[[nodiscard]] ObjectModel<BluetoothAdapter>* adapters() { return &this->mAdapters; }
	[[nodiscard]] ObjectModel<BluetoothDevice>* devices() { return &this->mDevices; }

	void setRadio(bool on);
	void forget(const QString& key);
	void postSnapshot(const BtSnapshot& s);
	// Self-test: true if an adapter is present (-1 unknown/unavailable).
	int adapterPresentBlocking();

signals:
	void defaultAdapterChanged();

private:
	BluetoothService();
	void apply(const BtSnapshot& s);

	BluetoothAdapter* mAdapter;
	bool mPresent = false;
	ObjectModel<BluetoothAdapter> mAdapters {this};
	ObjectModel<BluetoothDevice> mDevices {this};
	bool mFake = false;
	BtBackend* mBackend = nullptr;
};

class BluetoothQml: public QObject {
	Q_OBJECT;
	QML_NAMED_ELEMENT(Bluetooth);
	QML_SINGLETON;
	Q_PROPERTY(qmlhost::bluetooth::BluetoothAdapter* defaultAdapter READ defaultAdapter NOTIFY defaultAdapterChanged);
	Q_PROPERTY(UntypedObjectModel* adapters READ adapters CONSTANT);
	Q_PROPERTY(UntypedObjectModel* devices READ devices CONSTANT);

public:
	explicit BluetoothQml(QObject* parent = nullptr);
	[[nodiscard]] BluetoothAdapter* defaultAdapter() const { return BluetoothService::instance()->defaultAdapter(); }
	[[nodiscard]] UntypedObjectModel* adapters() const { return BluetoothService::instance()->adapters(); }
	[[nodiscard]] UntypedObjectModel* devices() const { return BluetoothService::instance()->devices(); }

signals:
	void defaultAdapterChanged();
};

} // namespace qmlhost::bluetooth
