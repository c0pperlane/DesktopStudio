pragma Singleton

// Quickshell.Services.UPower.UPowerDeviceState enum holder.
import QtQml

QtObject {
	enum Enum {
		Unknown = 0,
		Charging = 1,
		Discharging = 2,
		Empty = 3,
		FullyCharged = 4,
		PendingCharge = 5,
		PendingDischarge = 6
	}

	function toString(value: int): string {
		switch (value) {
		case UPowerDeviceState.Charging: return "Charging";
		case UPowerDeviceState.Discharging: return "Discharging";
		case UPowerDeviceState.Empty: return "Empty";
		case UPowerDeviceState.FullyCharged: return "FullyCharged";
		case UPowerDeviceState.PendingCharge: return "PendingCharge";
		case UPowerDeviceState.PendingDischarge: return "PendingDischarge";
		case UPowerDeviceState.Unknown:
		default: return "Unknown";
		}
	}
}
