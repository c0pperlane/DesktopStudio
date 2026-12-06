#pragma once
// Windows backend for Quickshell.Networking (backend.cpp): WLAN API, IP Helper interface
// table, INetworkListManager and Windows.Devices.Radios, all on one worker thread.

#include <qstring.h>

#include "networking.hpp"

namespace qmlhost::networking {

class NetBackend {
public:
	static NetBackend* create(NetworkingService* service);
	virtual ~NetBackend() = default;

	virtual NetSnapshot snapshotBlocking() = 0;
	virtual int wlanInterfaceCountBlocking() = 0;
	virtual void refresh() = 0;
	virtual void scan(const QString& deviceKey) = 0;
	virtual void connectWifi(const QString& deviceKey, const QString& ssid, const QString& profile, int security,
	                         const QString& psk) = 0;
	virtual void disconnectWifi(const QString& deviceKey) = 0;
	virtual void forgetWifi(const QString& deviceKey, const QString& profile) = 0;
	virtual void setWifiRadio(bool on) = 0;
};

} // namespace qmlhost::networking
