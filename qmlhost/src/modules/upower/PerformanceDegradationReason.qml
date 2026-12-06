pragma Singleton

// Quickshell.Services.UPower.PerformanceDegradationReason enum holder.
import QtQml

QtObject {
	enum Enum {
		None = 0,
		LapDetected = 1,
		HighTemperature = 2
	}

	function toString(value: int): string {
		switch (value) {
		case PerformanceDegradationReason.None: return "None";
		case PerformanceDegradationReason.LapDetected: return "LapDetected";
		case PerformanceDegradationReason.HighTemperature: return "HighTemperature";
		default: return "None";
		}
	}
}
