pragma Singleton
import QtQuick

QtObject {
	readonly property int barWidth: 48
	readonly property int padding: 10
	readonly property int spacing: 10
	readonly property int pillWidth: 30

	readonly property color background: "#f0121318"
	readonly property color container: "#252731"
	readonly property color containerHigh: "#343744"
	readonly property color primary: "#b9c6ff"
	readonly property color primaryInk: "#1d2a5c"
	readonly property color text: "#e3e2ea"
	readonly property color textDim: "#8f909a"

	readonly property string font: "Segoe UI"
	readonly property string iconFont: "Material Symbols Rounded"
	readonly property bool hasIconFont: Qt.fontFamilies().indexOf(iconFont) >= 0
}
