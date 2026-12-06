import QtQuick
import Quickshell

Text {
	SystemClock {
		id: clock
		precision: SystemClock.Seconds
	}

	text: Qt.formatDateTime(clock.date, "ddd d MMM   hh:mm:ss")
	color: Theme.text
	font.family: Theme.font
	font.pixelSize: 15
	font.weight: Font.Medium
}
