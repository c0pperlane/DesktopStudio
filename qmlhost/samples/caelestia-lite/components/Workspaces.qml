import QtQuick
import qs.services

// Rounded container of workspace dots; the focused one stretches into a primary pill.
Rectangle {
	id: root

	width: Style.pillWidth
	height: column.implicitHeight + 12
	radius: width / 2
	color: Style.container

	Column {
		id: column
		anchors.centerIn: parent
		spacing: 6

		Repeater {
			model: Compositor.workspaceCount

			Rectangle {
				required property int index
				readonly property int wsId: index + 1
				readonly property bool focused: Compositor.focusedId === wsId
				readonly property bool occupied: Compositor.occupied.indexOf(wsId) >= 0

				anchors.horizontalCenter: parent.horizontalCenter
				width: 18
				height: focused ? 36 : 18
				radius: 9
				color: focused ? Style.primary : (occupied ? Style.containerHigh : "transparent")
				border.width: focused || occupied ? 0 : 2
				border.color: Style.containerHigh

				Behavior on height { NumberAnimation { duration: 200; easing.type: Easing.OutCubic } }

				Text {
					anchors.centerIn: parent
					visible: focused || occupied
					text: wsId
					color: focused ? Style.primaryInk : Style.textDim
					font.family: Style.font
					font.pixelSize: 10
					font.weight: Font.Bold
				}
			}
		}
	}
}
