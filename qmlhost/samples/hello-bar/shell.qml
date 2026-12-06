//@ pragma ShellId hello-bar
// hello-bar: the smallest useful QmlHost shell. One top bar per screen with a greeting,
// a clock (SystemClock) and the Windows version read by a Process.
pragma ComponentBehavior: Bound

import QtQuick
import Quickshell
import Quickshell.Io
import qs.components

ShellRoot {
	id: root

	property string osVersion: "..."

	Process {
		running: true
		command: ["cmd", "/c", "ver"]
		stdout: StdioCollector {
			onStreamFinished: {
				const m = this.text.match(/\[Version ([0-9.]+)\]/);
				root.osVersion = m ? "Windows " + m[1] : this.text.trim();
			}
		}
	}

	Variants {
		model: Quickshell.screens

		PanelWindow {
			id: bar

			required property ShellScreen modelData
			screen: modelData

			anchors {
				top: true
				left: true
				right: true
			}
			implicitHeight: 40
			color: "transparent"

			Rectangle {
				anchors.fill: parent
				anchors.margins: 4
				anchors.bottomMargin: 2
				radius: 12
				color: Theme.surface
				border.color: Theme.outline
				border.width: 1

				Pill {
					anchors.left: parent.left
					anchors.leftMargin: 6
					anchors.verticalCenter: parent.verticalCenter
					accent: true
					text: "Hello, " + bar.modelData.name
				}

				Clock {
					anchors.centerIn: parent
				}

				Pill {
					anchors.right: parent.right
					anchors.rightMargin: 6
					anchors.verticalCenter: parent.verticalCenter
					text: root.osVersion
				}
			}
		}
	}
}
