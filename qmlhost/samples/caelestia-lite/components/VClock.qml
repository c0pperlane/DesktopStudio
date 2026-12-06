import QtQuick
import Quickshell

Rectangle {
	width: Style.pillWidth
	height: col.implicitHeight + 16
	radius: width / 2
	color: Style.container

	SystemClock {
		id: clock
		precision: SystemClock.Minutes
	}

	Column {
		id: col
		anchors.centerIn: parent
		spacing: 0

		Text {
			anchors.horizontalCenter: parent.horizontalCenter
			text: Qt.formatDateTime(clock.date, "hh")
			color: Style.primary
			font.family: Style.font
			font.pixelSize: 15
			font.weight: Font.Bold
		}
		Text {
			anchors.horizontalCenter: parent.horizontalCenter
			text: Qt.formatDateTime(clock.date, "mm")
			color: Style.text
			font.family: Style.font
			font.pixelSize: 15
			font.weight: Font.Bold
		}
	}
}
