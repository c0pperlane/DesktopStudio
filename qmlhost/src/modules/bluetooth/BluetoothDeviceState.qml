pragma Singleton

// Quickshell.Bluetooth.BluetoothDeviceState enum holder.
import QtQml

QtObject {
	enum Enum {
		Disconnected = 0,
		Connected = 1,
		Disconnecting = 2,
		Connecting = 3
	}

	function toString(value: int): string {
		switch (value) {
		case BluetoothDeviceState.Connected: return "Connected";
		case BluetoothDeviceState.Disconnecting: return "Disconnecting";
		case BluetoothDeviceState.Connecting: return "Connecting";
		case BluetoothDeviceState.Disconnected:
		default: return "Disconnected";
		}
	}
}
