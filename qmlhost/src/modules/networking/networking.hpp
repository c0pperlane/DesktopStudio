#pragma once
// Quickshell.Networking (0.3 API) on Windows.
//
//   Networking   singleton: devices (one WifiDevice per WLAN interface, one WiredDevice per
//                physical Ethernet adapter), wifiEnabled (read: WLAN radio state; write:
//                Windows.Devices.Radios), wifiHardwareEnabled, connectivity
//                (INetworkListManager: Full / Limited / None), checkConnectivity().
//                backend reports NetworkManager so configs that gate on a backend run.
//   WifiDevice   networks from WlanGetAvailableNetworkList, merged per SSID (strongest
//                signal; known = a saved profile exists; connected = current connection).
//                scannerEnabled triggers WlanScan every 10 s (async; results arrive through
//                WlanRegisterNotification).
//   WifiNetwork  connect() uses the saved profile (WlanConnect), or emits connectionFailed
//                (NoSecrets) when there is none; connectWithPsk() writes a WPA2/WPA3 personal
//                profile first; disconnect() / forget() use WlanDisconnect / WlanDeleteProfile.
//   WiredDevice  hasLink / linkSpeed / connected from GetIfTable2; network is a Network named
//                after the adapter while a link is up.
// Windows 11 may hide SSIDs and scan results from desktop apps while location access is off;
// that is logged once and the current SSID falls back to the network-list profile name.
// All WLAN / NLM / IP Helper / WinRT calls run on a worker thread.
// --fake-data: wlan0 connected to "HomeWifi" with two more networks (the stub samples).
//
// Enum holders and NMSettings stay QML.

#include <qlist.h>
#include <qobject.h>
#include <qpointer.h>
#include <qqmlintegration.h>
#include <qstring.h>
#include <qtimer.h>
#include <qvariant.h>

#include "core/model.hpp"

namespace qmlhost::networking {

struct NetworkSnapshot {
	QString name;
	bool connected = false;
	bool known = false;
	int state = 4; // ConnectionState.Disconnected
	double signal = 0;
	int security = 11; // WifiSecurityType.Unknown
	QString profile;
};

struct DeviceSnapshot {
	QString key; // interface GUID / LUID
	int type = 0; // DeviceType
	QString name;
	QString address;
	bool connected = false;
	int state = 0;
	bool autoconnect = true;
	// wifi
	int mode = 1; // Station
	QList<NetworkSnapshot> networks;
	// wired
	bool hasLink = false;
	quint32 linkSpeed = 0;
};

struct NetSnapshot {
	QList<DeviceSnapshot> devices;
	bool wifiEnabled = false;
	bool wifiHardwareEnabled = false;
	int connectivity = 0;
};

class NetworkDevice;

class Network: public QObject {
	Q_OBJECT;
	QML_ELEMENT;
	QML_UNCREATABLE("Network instances come from NetworkDevice.networks");
	Q_PROPERTY(QString name READ name NOTIFY nameChanged);
	Q_PROPERTY(qmlhost::networking::NetworkDevice* device READ device CONSTANT);
	Q_PROPERTY(QList<QObject*> nmSettings READ nmSettings NOTIFY nmSettingsChanged);
	Q_PROPERTY(bool connected READ connected NOTIFY connectedChanged);
	Q_PROPERTY(bool known READ known NOTIFY knownChanged);
	Q_PROPERTY(int state READ state NOTIFY stateChanged);
	Q_PROPERTY(bool stateChanging READ stateChanging NOTIFY stateChangingChanged);

public:
	Network(NetworkDevice* device, QObject* parent);

	[[nodiscard]] QString name() const { return this->d.name; }
	[[nodiscard]] NetworkDevice* device() const { return this->mDevice; }
	[[nodiscard]] QList<QObject*> nmSettings() const { return {}; }
	[[nodiscard]] bool connected() const { return this->d.connected; }
	[[nodiscard]] bool known() const { return this->d.known; }
	[[nodiscard]] int state() const { return this->d.state; }
	[[nodiscard]] bool stateChanging() const { return this->d.state == 1 || this->d.state == 3; }
	[[nodiscard]] QString profile() const { return this->d.profile; }

	virtual void apply(const NetworkSnapshot& s);
	void setState(int state); // optimistic local state while a request runs

	Q_INVOKABLE void connect();
	Q_INVOKABLE void connectWithSettings(QObject* settings);
	Q_INVOKABLE void disconnect();
	Q_INVOKABLE void forget();

signals:
	void connectionFailed(int reason);
	void nameChanged();
	void nmSettingsChanged();
	void connectedChanged();
	void knownChanged();
	void stateChanged();
	void stateChangingChanged();

protected:
	NetworkSnapshot d;
	NetworkDevice* mDevice;
};

class WifiNetwork: public Network {
	Q_OBJECT;
	QML_ELEMENT;
	QML_UNCREATABLE("WifiNetwork instances come from WifiDevice.networks");
	Q_PROPERTY(qreal signalStrength READ signalStrength NOTIFY signalStrengthChanged);
	Q_PROPERTY(int security READ security NOTIFY securityChanged);

public:
	using Network::Network;
	[[nodiscard]] qreal signalStrength() const { return this->d.signal; }
	[[nodiscard]] int security() const { return this->d.security; }
	void apply(const NetworkSnapshot& s) override;

	Q_INVOKABLE void connectWithPsk(const QString& psk);

signals:
	void signalStrengthChanged();
	void securityChanged();
};

class NetworkDevice: public QObject {
	Q_OBJECT;
	QML_ELEMENT;
	QML_UNCREATABLE("NetworkDevice instances come from Networking.devices");
	Q_PROPERTY(int type READ type NOTIFY typeChanged);
	Q_PROPERTY(QString name READ name NOTIFY nameChanged);
	Q_PROPERTY(UntypedObjectModel* networks READ networks CONSTANT);
	Q_PROPERTY(QString address READ address NOTIFY addressChanged);
	Q_PROPERTY(bool connected READ connected NOTIFY connectedChanged);
	Q_PROPERTY(int state READ state NOTIFY stateChanged);
	Q_PROPERTY(bool nmManaged READ nmManaged WRITE setNmManaged NOTIFY nmManagedChanged);
	Q_PROPERTY(bool autoconnect READ autoconnect WRITE setAutoconnect NOTIFY autoconnectChanged);

public:
	NetworkDevice(const QString& key, int type, QObject* parent);

	[[nodiscard]] QString key() const { return this->mKey; }
	[[nodiscard]] int type() const { return this->mType; }
	[[nodiscard]] QString name() const { return this->d.name; }
	[[nodiscard]] UntypedObjectModel* networks() { return &this->mNetworks; }
	[[nodiscard]] ObjectModel<Network>& networkModel() { return this->mNetworks; }
	[[nodiscard]] QString address() const { return this->d.address; }
	[[nodiscard]] bool connected() const { return this->d.connected; }
	[[nodiscard]] int state() const { return this->d.state; }
	[[nodiscard]] bool nmManaged() const { return true; }
	void setNmManaged(bool /*managed*/) {}
	[[nodiscard]] bool autoconnect() const { return this->d.autoconnect; }
	void setAutoconnect(bool autoconnect);

	virtual void apply(const DeviceSnapshot& s);

	Q_INVOKABLE void disconnect();

signals:
	void typeChanged();
	void nameChanged();
	void addressChanged();
	void connectedChanged();
	void stateChanged();
	void nmManagedChanged();
	void autoconnectChanged();

protected:
	QString mKey;
	int mType;
	DeviceSnapshot d;
	ObjectModel<Network> mNetworks {this};
};

class WifiDevice: public NetworkDevice {
	Q_OBJECT;
	QML_ELEMENT;
	QML_UNCREATABLE("WifiDevice instances come from Networking.devices");
	Q_PROPERTY(bool scannerEnabled READ scannerEnabled WRITE setScannerEnabled NOTIFY scannerEnabledChanged);
	Q_PROPERTY(int mode READ mode NOTIFY modeChanged);

public:
	WifiDevice(const QString& key, QObject* parent);
	[[nodiscard]] bool scannerEnabled() const { return this->mScanner; }
	void setScannerEnabled(bool enabled);
	[[nodiscard]] int mode() const { return this->d.mode; }
	void apply(const DeviceSnapshot& s) override;

signals:
	void scannerEnabledChanged();
	void modeChanged();

private:
	bool mScanner = false;
	QTimer mScanTimer;
};

class WiredDevice: public NetworkDevice {
	Q_OBJECT;
	QML_ELEMENT;
	QML_UNCREATABLE("WiredDevice instances come from Networking.devices");
	Q_PROPERTY(qmlhost::networking::Network* network READ network NOTIFY networkChanged);
	Q_PROPERTY(quint32 linkSpeed READ linkSpeed NOTIFY linkSpeedChanged);
	Q_PROPERTY(bool hasLink READ hasLink NOTIFY hasLinkChanged);

public:
	WiredDevice(const QString& key, QObject* parent);
	[[nodiscard]] Network* network() const { return this->d.hasLink ? this->mNetwork : nullptr; }
	[[nodiscard]] quint32 linkSpeed() const { return this->d.linkSpeed; }
	[[nodiscard]] bool hasLink() const { return this->d.hasLink; }
	void apply(const DeviceSnapshot& s) override;

signals:
	void networkChanged();
	void linkSpeedChanged();
	void hasLinkChanged();

private:
	Network* mNetwork;
};

class NetBackend; // backend.cpp

// Process-wide service. GUI thread only.
class NetworkingService: public QObject {
	Q_OBJECT;

public:
	static NetworkingService* instance();

	[[nodiscard]] ObjectModel<NetworkDevice>* devices() { return &this->mDevices; }
	[[nodiscard]] bool wifiEnabled() const { return this->mWifiEnabled; }
	void setWifiEnabled(bool enabled);
	[[nodiscard]] bool wifiHardwareEnabled() const { return this->mWifiHardware; }
	[[nodiscard]] int connectivity() const { return this->mConnectivity; }
	[[nodiscard]] bool fake() const { return this->mFake; }
	void checkConnectivity();

	// Requests from the QML objects.
	void connectNetwork(Network* network, const QString& psk = QString());
	void disconnectDevice(NetworkDevice* device);
	void forgetNetwork(Network* network);
	void scan(NetworkDevice* device);

	// From the backend (any thread).
	void postSnapshot(const NetSnapshot& s);
	void postConnectionFailed(const QString& deviceKey, const QString& ssid, int reason);

	// Self-test.
	int wlanInterfaceCountBlocking();

signals:
	void wifiEnabledChanged();
	void wifiHardwareEnabledChanged();
	void connectivityChanged();

private:
	NetworkingService();
	void apply(const NetSnapshot& s);

	ObjectModel<NetworkDevice> mDevices {this};
	bool mWifiEnabled = false;
	bool mWifiHardware = false;
	int mConnectivity = 0;
	bool mFake = false;
	NetBackend* mBackend = nullptr;
};

class NetworkingQml: public QObject {
	Q_OBJECT;
	QML_NAMED_ELEMENT(Networking);
	QML_SINGLETON;
	Q_PROPERTY(UntypedObjectModel* devices READ devices CONSTANT);
	Q_PROPERTY(int backend READ backend NOTIFY backendChanged);
	Q_PROPERTY(bool wifiEnabled READ wifiEnabled WRITE setWifiEnabled NOTIFY wifiEnabledChanged);
	Q_PROPERTY(bool wifiHardwareEnabled READ wifiHardwareEnabled NOTIFY wifiHardwareEnabledChanged);
	Q_PROPERTY(bool canCheckConnectivity READ canCheckConnectivity NOTIFY canCheckConnectivityChanged);
	Q_PROPERTY(bool connectivityCheckEnabled READ connectivityCheckEnabled WRITE setConnectivityCheckEnabled NOTIFY connectivityCheckEnabledChanged);
	Q_PROPERTY(int connectivity READ connectivity NOTIFY connectivityChanged);

public:
	explicit NetworkingQml(QObject* parent = nullptr);
	[[nodiscard]] UntypedObjectModel* devices() const { return NetworkingService::instance()->devices(); }
	[[nodiscard]] int backend() const { return 1; } // NetworkBackendType.NetworkManager (compat)
	[[nodiscard]] bool wifiEnabled() const { return NetworkingService::instance()->wifiEnabled(); }
	void setWifiEnabled(bool enabled) { NetworkingService::instance()->setWifiEnabled(enabled); }
	[[nodiscard]] bool wifiHardwareEnabled() const { return NetworkingService::instance()->wifiHardwareEnabled(); }
	[[nodiscard]] bool canCheckConnectivity() const { return true; }
	[[nodiscard]] bool connectivityCheckEnabled() const { return true; }
	void setConnectivityCheckEnabled(bool /*enabled*/) {}
	[[nodiscard]] int connectivity() const { return NetworkingService::instance()->connectivity(); }
	Q_INVOKABLE static void checkConnectivity() { NetworkingService::instance()->checkConnectivity(); }

signals:
	void backendChanged();
	void wifiEnabledChanged();
	void wifiHardwareEnabledChanged();
	void canCheckConnectivityChanged();
	void connectivityCheckEnabledChanged();
	void connectivityChanged();
};

} // namespace qmlhost::networking
