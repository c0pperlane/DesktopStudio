pragma Singleton

// Quickshell.Networking.ConnectionFailReason enum holder.
import QtQml

QtObject {
	enum Enum {
		Unknown = 0,
		NoSecrets = 1,
		WifiClientDisconnected = 2,
		WifiClientFailed = 3,
		WifiAuthTimeout = 4,
		WifiNetworkLost = 5
	}

	function toString(value: int): string {
		switch (value) {
		case ConnectionFailReason.NoSecrets: return "NoSecrets";
		case ConnectionFailReason.WifiClientDisconnected: return "WifiClientDisconnected";
		case ConnectionFailReason.WifiClientFailed: return "WifiClientFailed";
		case ConnectionFailReason.WifiAuthTimeout: return "WifiAuthTimeout";
		case ConnectionFailReason.WifiNetworkLost: return "WifiNetworkLost";
		case ConnectionFailReason.Unknown:
		default: return "Unknown";
		}
	}
}
