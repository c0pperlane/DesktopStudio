pragma Singleton

// Quickshell.Networking.WifiSecurityType enum holder.
import QtQml

QtObject {
	enum Enum {
		Wpa3SuiteB192 = 0,
		Sae = 1,
		Wpa2Eap = 2,
		Wpa2Psk = 3,
		WpaEap = 4,
		WpaPsk = 5,
		StaticWep = 6,
		DynamicWep = 7,
		Leap = 8,
		Owe = 9,
		Open = 10,
		Unknown = 11
	}

	function toString(value: int): string {
		const names = [
			"Wpa3SuiteB192", "Sae", "Wpa2Eap", "Wpa2Psk", "WpaEap", "WpaPsk",
			"StaticWep", "DynamicWep", "Leap", "Owe", "Open", "Unknown"
		];
		return (value >= 0 && value < names.length) ? names[value] : "Unknown";
	}
}
