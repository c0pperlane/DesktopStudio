pragma Singleton

// Quickshell.Bluetooth.BluetoothAdapterState enum holder.
import QtQml

QtObject {
	enum Enum {
		Disabled = 0,
		Enabled = 1,
		Enabling = 2,
		Disabling = 3,
		Blocked = 4
	}

	function toString(value: int): string {
		switch (value) {
		case BluetoothAdapterState.Disabled: return "Disabled";
		case BluetoothAdapterState.Enabled: return "Enabled";
		case BluetoothAdapterState.Enabling: return "Enabling";
		case BluetoothAdapterState.Disabling: return "Disabling";
		case BluetoothAdapterState.Blocked: return "Blocked";
		default: return "Disabled";
		}
	}
}
