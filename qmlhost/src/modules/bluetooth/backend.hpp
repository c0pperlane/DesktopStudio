#pragma once
// WinRT backend for Quickshell.Bluetooth (backend.cpp), on one MTA worker thread.

#include <qstring.h>

#include "bluetooth.hpp"

namespace qmlhost::bluetooth {

class BtBackend {
public:
	static BtBackend* create(BluetoothService* service);
	virtual ~BtBackend() = default;

	virtual void setRadio(bool on) = 0;
	virtual void unpair(const QString& key) = 0;
	virtual int adapterPresentBlocking() = 0;
};

} // namespace qmlhost::bluetooth
