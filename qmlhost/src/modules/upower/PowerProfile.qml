pragma Singleton

// Quickshell.Services.UPower.PowerProfile enum holder.
import QtQml

QtObject {
	enum Enum {
		PowerSaver = 0,
		Balanced = 1,
		Performance = 2
	}

	function toString(value: int): string {
		switch (value) {
		case PowerProfile.PowerSaver: return "PowerSaver";
		case PowerProfile.Balanced: return "Balanced";
		case PowerProfile.Performance: return "Performance";
		default: return "Unknown";
		}
	}
}
