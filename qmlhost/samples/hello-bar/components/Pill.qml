import QtQuick

Rectangle {
	id: pill

	property alias text: label.text
	property bool accent: false

	implicitWidth: label.implicitWidth + 24
	implicitHeight: 26
	radius: height / 2
	color: accent ? Theme.accent : Theme.pill

	Text {
		id: label
		anchors.centerIn: parent
		color: pill.accent ? Theme.accentInk : Theme.text
		font.family: Theme.font
		font.pixelSize: 13
		font.weight: Font.DemiBold
	}
}
