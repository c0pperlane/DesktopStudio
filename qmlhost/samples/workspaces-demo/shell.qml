//@ pragma ShellId workspaces-demo
// workspaces-demo: Quickshell.Hyprland, SystemTray and Notifications on Windows.
// One top bar per screen: workspace pills (virtual desktops; click to switch, scroll to cycle),
// the active window's title, the notification-area icons from Desktop Studio's tray feed
// (left click activates, right click opens the app's own menu) and the latest notification.
import QtQuick
import Quickshell
import Quickshell.Hyprland
import Quickshell.Services.Notifications
import Quickshell.Services.SystemTray

ShellRoot {
	id: root

	readonly property color surface: "#1e1e2e"
	readonly property color outline: "#45475a"
	readonly property color text: "#cdd6f4"
	readonly property color muted: "#9399b2"
	readonly property color accent: "#89b4fa"

	property var latest: null // { summary, body, appName, urgent }

	NotificationServer {
		// keepOnReload (default) also delivers the toasts already in Windows' notification center.
		onNotification: n => {
			root.latest = { summary: n.summary, body: n.body, appName: n.appName,
			                urgent: n.urgency === NotificationUrgency.Critical };
		}
	}

	Variants {
		model: Quickshell.screens

		PanelWindow {
			id: bar
			required property var modelData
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
				color: root.surface
				border.color: root.outline
				border.width: 1

				// ---- workspaces -----------------------------------------------------------
				Row {
					id: pills
					anchors.left: parent.left
					anchors.leftMargin: 6
					anchors.verticalCenter: parent.verticalCenter
					spacing: 4

					Repeater {
						model: Hyprland.workspaces.values

						Rectangle {
							required property var modelData
							readonly property bool current: Hyprland.focusedWorkspace === modelData
							width: current ? 44 : 26
							height: 24
							radius: 12
							color: current ? root.accent : (modelData.toplevels.values.length > 0 ? root.outline : "transparent")
							border.color: root.outline
							border.width: current ? 0 : 1
							Behavior on width { NumberAnimation { duration: 120 } }

							Text {
								anchors.centerIn: parent
								text: parent.modelData.name
								color: parent.current ? root.surface : root.text
								font.pixelSize: 12
								font.bold: parent.current
							}
							MouseArea {
								anchors.fill: parent
								onClicked: parent.modelData.activate()
							}
						}
					}
				}

				MouseArea {
					anchors.fill: pills
					acceptedButtons: Qt.NoButton
					onWheel: wheel => Hyprland.dispatch(`workspace r${wheel.angleDelta.y > 0 ? "-" : "+"}1`)
				}

				// ---- active window ---------------------------------------------------------
				Text {
					anchors.left: pills.right
					anchors.leftMargin: 12
					anchors.right: rightSide.left
					anchors.rightMargin: 12
					anchors.verticalCenter: parent.verticalCenter
					horizontalAlignment: Text.AlignHCenter
					elide: Text.ElideRight
					color: root.text
					font.pixelSize: 13
					text: {
						const t = Hyprland.activeToplevel;
						if (!t) return "Desktop " + (Hyprland.focusedWorkspace ? Hyprland.focusedWorkspace.name : "");
						const cls = t.lastIpcObject["class"] ?? "";
						return cls ? `${t.title}  ·  ${cls}` : t.title;
					}
				}

				// ---- tray + latest notification ------------------------------------------
				Row {
					id: rightSide
					anchors.right: parent.right
					anchors.rightMargin: 8
					anchors.verticalCenter: parent.verticalCenter
					spacing: 8

					Row {
						anchors.verticalCenter: parent.verticalCenter
						spacing: 4

						Repeater {
							model: SystemTray.items.values

							Item {
								required property var modelData
								visible: modelData.status !== Status.Passive
								width: visible ? 22 : 0
								height: 22

								Image {
									anchors.centerIn: parent
									width: 18
									height: 18
									sourceSize: Qt.size(18, 18)
									source: parent.modelData.icon
									visible: source != ""
								}
								Rectangle {
									anchors.centerIn: parent
									width: 16
									height: 16
									radius: 4
									color: root.outline
									visible: parent.modelData.icon === ""
									Text {
										anchors.centerIn: parent
										text: parent.parent.modelData.title.charAt(0).toUpperCase()
										color: root.text
										font.pixelSize: 10
									}
								}
								MouseArea {
									anchors.fill: parent
									acceptedButtons: Qt.LeftButton | Qt.RightButton | Qt.MiddleButton
									onClicked: mouse => {
										const item = parent.modelData;
										if (mouse.button === Qt.RightButton) item.display(bar, mouse.x + parent.x, mouse.y);
										else if (mouse.button === Qt.MiddleButton) item.secondaryActivate();
										else item.activate();
									}
								}
							}
						}

						Text {
							visible: SystemTray.items.values.length === 0
							anchors.verticalCenter: parent.verticalCenter
							text: "tray off"
							color: root.muted
							font.pixelSize: 11
						}
					}

					Rectangle {
						anchors.verticalCenter: parent.verticalCenter
						height: 24
						radius: 12
						width: Math.min(notifText.implicitWidth + 20, 320)
						color: root.latest && root.latest.urgent ? "#f38ba8" : root.outline

						Text {
							id: notifText
							anchors.fill: parent
							anchors.leftMargin: 10
							anchors.rightMargin: 10
							verticalAlignment: Text.AlignVCenter
							elide: Text.ElideRight
							// Native glyphs: the text changes while notifications stream in, and distance-field
							// atlases can then differ by a few pixels between runs (steadier --fake-data renders).
							renderType: Text.NativeRendering
							color: root.latest && root.latest.urgent ? root.surface : root.text
							font.pixelSize: 12
							text: root.latest ? `${root.latest.appName}: ${root.latest.summary}` : "No notifications"
						}
					}
				}
			}
		}
	}
}
