pragma Singleton

// Quickshell.Networking.ConnectionState enum holder.
import QtQml

QtObject {
	enum Enum {
		Unknown = 0,
		Connecting = 1,
		Connected = 2,
		Disconnecting = 3,
		Disconnected = 4
	}

	function toString(value: int): string {
		switch (value) {
		case ConnectionState.Connecting: return "Connecting";
		case ConnectionState.Connected: return "Connected";
		case ConnectionState.Disconnecting: return "Disconnecting";
		case ConnectionState.Disconnected: return "Disconnected";
		case ConnectionState.Unknown:
		default: return "Unknown";
		}
	}
}
