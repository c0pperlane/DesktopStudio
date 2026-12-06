pragma Singleton

// Quickshell.Networking.NetworkConnectivity enum holder.
import QtQml

QtObject {
	enum Enum {
		Unknown = 0,
		None = 1,
		Portal = 2,
		Limited = 3,
		Full = 4
	}

	function toString(value: int): string {
		switch (value) {
		case NetworkConnectivity.None: return "None";
		case NetworkConnectivity.Portal: return "Portal";
		case NetworkConnectivity.Limited: return "Limited";
		case NetworkConnectivity.Full: return "Full";
		case NetworkConnectivity.Unknown:
		default: return "Unknown";
		}
	}
}
