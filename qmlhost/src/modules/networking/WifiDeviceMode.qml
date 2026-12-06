pragma Singleton

// Quickshell.Networking.WifiDeviceMode enum holder.
import QtQml

QtObject {
	enum Enum {
		AdHoc = 0,
		Station = 1,
		AccessPoint = 2,
		Mesh = 3,
		Unknown = 4
	}

	function toString(value: int): string {
		switch (value) {
		case WifiDeviceMode.AdHoc: return "AdHoc";
		case WifiDeviceMode.Station: return "Station";
		case WifiDeviceMode.AccessPoint: return "AccessPoint";
		case WifiDeviceMode.Mesh: return "Mesh";
		case WifiDeviceMode.Unknown:
		default: return "Unknown";
		}
	}
}
