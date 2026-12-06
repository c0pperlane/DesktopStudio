pragma Singleton

// Quickshell.Services.Pipewire.PwAudioChannel enum holder (values of spa_audio_channel).
import QtQml

QtObject {
	enum Enum {
		Unknown = 0,
		NA = 1,
		Mono = 2,
		FrontLeft = 3,
		FrontRight = 4,
		FrontCenter = 5,
		LowFrequencyEffects = 6,
		SideLeft = 7,
		SideRight = 8,
		FrontLeftCenter = 9,
		FrontRightCenter = 10,
		RearCenter = 11,
		RearLeft = 12,
		RearRight = 13,
		TopCenter = 14,
		TopFrontLeft = 15,
		TopFrontCenter = 16,
		TopFrontRight = 17,
		TopRearLeft = 18,
		TopRearCenter = 19,
		TopRearRight = 20,
		RearLeftCenter = 21,
		RearRightCenter = 22,
		FrontLeftWide = 23,
		FrontRightWide = 24,
		LowFrequencyEffects2 = 25,
		FrontLeftHigh = 26,
		FrontCenterHigh = 27,
		FrontRightHigh = 28,
		TopFrontLeftCenter = 29,
		TopFrontRightCenter = 30,
		TopSideLeft = 31,
		TopSideRight = 32,
		LowFrequencyEffectsLeft = 33,
		LowFrequencyEffectsRight = 34,
		BottomCenter = 35,
		BottomLeftCenter = 36,
		BottomRightCenter = 37,
		AuxRangeStart = 4096,
		AuxRangeEnd = 8191,
		CustomRangeStart = 65536
	}

	function toString(value: int): string {
		const names = [
			"Unknown", "NA", "Mono", "FrontLeft", "FrontRight", "FrontCenter",
			"LowFrequencyEffects", "SideLeft", "SideRight", "FrontLeftCenter",
			"FrontRightCenter", "RearCenter", "RearLeft", "RearRight", "TopCenter",
			"TopFrontLeft", "TopFrontCenter", "TopFrontRight", "TopRearLeft",
			"TopRearCenter", "TopRearRight", "RearLeftCenter", "RearRightCenter",
			"FrontLeftWide", "FrontRightWide", "LowFrequencyEffects2", "FrontLeftHigh",
			"FrontCenterHigh", "FrontRightHigh", "TopFrontLeftCenter", "TopFrontRightCenter",
			"TopSideLeft", "TopSideRight", "LowFrequencyEffectsLeft", "LowFrequencyEffectsRight",
			"BottomCenter", "BottomLeftCenter", "BottomRightCenter"
		];
		if (value >= 0 && value < names.length) return names[value];
		if (value >= 4096 && value <= 8191) return "Aux" + (value - 4096);
		if (value >= 65536) return "Custom" + (value - 65536);
		return "Unknown";
	}
}
