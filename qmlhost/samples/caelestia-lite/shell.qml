//@ pragma ShellId caelestia-lite
// caelestia-lite: a vertical left bar in the visual style of caelestia's bar (original code
// written for Desktop Studio): rounded pill workspaces, a stacked clock and status icons.
// Workspaces come from Quickshell.Hyprland (stub on Windows; sample data with --fake-data).
import QtQuick
import Quickshell
import Quickshell.Wayland
import qs.components
import qs.services

ShellRoot {
	Variants {
		model: Quickshell.screens

		PanelWindow {
			id: bar

			required property var modelData
			screen: modelData

			anchors {
				left: true
				top: true
				bottom: true
			}
			implicitWidth: Style.barWidth
			color: "transparent"
			WlrLayershell.namespace: "caelestia-lite-bar"
			WlrLayershell.layer: WlrLayer.Top

			Rectangle {
				anchors.fill: parent
				color: Style.background
			}

			Column {
				id: top
				anchors.top: parent.top
				anchors.topMargin: Style.padding
				anchors.horizontalCenter: parent.horizontalCenter
				spacing: Style.spacing

				OsIcon {}
				Workspaces {}
			}

			Column {
				anchors.bottom: parent.bottom
				anchors.bottomMargin: Style.padding
				anchors.horizontalCenter: parent.horizontalCenter
				spacing: Style.spacing

				StatusIcons {}
				VClock {}
			}
		}
	}
}
