import QtQuick

Rectangle {
	width: Style.pillWidth
	height: Style.pillWidth
	radius: width / 2
	color: Style.primary

	Text {
		anchors.centerIn: parent
		text: "DS"
		color: Style.primaryInk
		font.family: Style.font
		font.pixelSize: 12
		font.weight: Font.Black
	}
}
