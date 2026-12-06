pragma Singleton

// org.kde.kirigami.Units compatibility singleton.
import QtQuick

QtObject {
	readonly property int smallSpacing: 4
	readonly property int mediumSpacing: 6
	readonly property int largeSpacing: 8
	readonly property int gridUnit: 18

	readonly property QtObject iconSizes: QtObject {
		readonly property int sizeForLabels: 16
		readonly property int small: 16
		readonly property int smallMedium: 22
		readonly property int medium: 32
		readonly property int large: 48
		readonly property int huge: 64
		readonly property int enormous: 128

		function roundedIconSize(size: int): int {
			if (size < 16) return size;
			if (size < 22) return 16;
			if (size < 32) return 22;
			if (size < 48) return 32;
			if (size < 64) return 48;
			if (size < 128) return 64;
			return size;
		}
	}

	readonly property int veryShortDuration: 50
	readonly property int shortDuration: 100
	readonly property int longDuration: 200
	readonly property int veryLongDuration: 400
	readonly property int humanMoment: 2000
	readonly property int toolTipDelay: 700
	readonly property real devicePixelRatio: 1.0
	readonly property int cornerRadius: 6
}
