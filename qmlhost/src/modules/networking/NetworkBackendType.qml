pragma Singleton

// Quickshell.Networking.NetworkBackendType enum holder.
import QtQml

QtObject {
	enum Enum {
		None = 0,
		NetworkManager = 1
	}

	function toString(value: int): string {
		switch (value) {
		case NetworkBackendType.NetworkManager: return "NetworkManager";
		case NetworkBackendType.None:
		default: return "None";
		}
	}
}
