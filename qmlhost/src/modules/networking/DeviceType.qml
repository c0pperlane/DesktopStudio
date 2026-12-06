pragma Singleton

// Quickshell.Networking.DeviceType enum holder.
import QtQml

QtObject {
	enum Enum {
		None = 0,
		Wifi = 1,
		Wired = 2
	}

	function toString(value: int): string {
		switch (value) {
		case DeviceType.Wifi: return "Wifi";
		case DeviceType.Wired: return "Wired";
		case DeviceType.None:
		default: return "None";
		}
	}
}
