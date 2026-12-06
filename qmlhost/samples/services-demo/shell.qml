// QmlHost services demo: every Windows service backend in one panel.
//   UPower (battery, power mode), Pipewire (default devices, app streams), Mpris (SMTC
//   players), Networking (Wi-Fi / Ethernet), Bluetooth, IdleMonitor / IdleInhibitor.
// Render: QmlHost --render samples\services-demo out.png --size 1280x560 [--fake-data]
import QtQuick
import QtQuick.Layouts
import Quickshell
import Quickshell.Services.UPower
import Quickshell.Services.Pipewire
import Quickshell.Services.Mpris
import Quickshell.Networking
import Quickshell.Bluetooth
import Quickshell.Wayland

ShellRoot {
	id: root

	readonly property color bg: "#1e1f29"
	readonly property color card: "#2a2c3a"
	readonly property color fg: "#e6e6f0"
	readonly property color muted: "#8d90a8"
	readonly property color accent: "#8aadf4"
	readonly property color good: "#a6da95"
	readonly property color warn: "#f5a97f"

	function pct(v) { return Math.round(v * 100) + "%" }
	function duration(s) {
		if (!s || s <= 0) return "--"
		const h = Math.floor(s / 3600), m = Math.floor((s % 3600) / 60)
		return h > 0 ? h + " h " + m + " min" : m + " min"
	}
	function clock(s) {
		const m = Math.floor(s / 60), r = Math.floor(s % 60)
		return m + ":" + (r < 10 ? "0" : "") + r
	}

	PwObjectTracker { objects: [Pipewire.defaultAudioSink, Pipewire.defaultAudioSource] }
	PwNodeLinkTracker { id: sinkLinks; node: Pipewire.defaultAudioSink }
	IdleMonitor { id: idle; timeout: 300 }
	IdleInhibitor { id: inhibitor; enabled: false; window: panel }

	readonly property var dev: UPower.displayDevice
	readonly property var sink: Pipewire.defaultAudioSink
	readonly property var source: Pipewire.defaultAudioSource
	readonly property var adapter: Bluetooth.defaultAdapter
	readonly property var wifi: Networking.devices.values.find(d => d.type === DeviceType.Wifi) ?? null
	readonly property var wired: Networking.devices.values.filter(d => d.type === DeviceType.Wired)
	readonly property var player: Mpris.players.values.find(p => p.isPlaying) ?? Mpris.players.values[0] ?? null

	component Card: Rectangle {
		default property alias content: inner.data
		property string title
		color: root.card
		radius: 14
		Layout.fillWidth: true
		Layout.fillHeight: true
		ColumnLayout {
			id: inner
			anchors.fill: parent
			anchors.margins: 14
			spacing: 6
			Text { text: parent.parent.title; color: root.accent; font.pixelSize: 13; font.bold: true; font.letterSpacing: 1 }
		}
	}
	component Line: Text {
		color: root.fg
		font.pixelSize: 14
		elide: Text.ElideRight
		Layout.fillWidth: true
	}
	component Sub: Line { color: root.muted; font.pixelSize: 12 }
	component Bar: Rectangle {
		property real value: 0
		property color fill: root.accent
		Layout.fillWidth: true
		implicitHeight: 6
		radius: 3
		color: "#3a3d50"
		Rectangle { width: parent.width * Math.max(0, Math.min(1, parent.value)); height: parent.height; radius: 3; color: parent.fill }
	}

	PanelWindow {
		id: panel
		anchors { top: true; left: true; right: true }
		implicitHeight: 540
		exclusiveZone: 0
		color: "transparent"

		Rectangle {
			anchors.fill: parent
			anchors.margins: 10
			radius: 18
			color: root.bg

			GridLayout {
				anchors.fill: parent
				anchors.margins: 14
				columns: 3
				rowSpacing: 12
				columnSpacing: 12

				Card {
					title: "POWER"
					Line {
						text: dev.isLaptopBattery ? "Battery " + root.pct(dev.percentage) : "No battery (desktop)"
						font.pixelSize: 20
					}
					Bar { visible: dev.isLaptopBattery; value: dev.percentage; fill: dev.percentage < 0.2 ? root.warn : root.good }
					Sub {
						text: !dev.isLaptopBattery ? "On AC power"
							: dev.state === UPowerDeviceState.Charging ? "Charging, full in " + root.duration(dev.timeToFull)
							: dev.state === UPowerDeviceState.Discharging ? "Discharging, " + root.duration(dev.timeToEmpty) + " left"
							: dev.state === UPowerDeviceState.FullyCharged ? "Fully charged" : "Plugged in"
					}
					Sub { visible: dev.isLaptopBattery; text: "Draw " + dev.changeRate.toFixed(1) + " W, icon " + dev.iconName }
					Sub { text: "On battery: " + UPower.onBattery + ", devices: " + UPower.devices.values.length }
					Line {
						text: "Power mode: " + ["Power saver", "Balanced", "Performance"][PowerProfiles.profile]
					}
					Item { Layout.fillHeight: true }
				}

				Card {
					title: "AUDIO"
					Line { text: sink ? (sink.nickname || sink.description) : "No output device" }
					Bar { visible: sink !== null; value: sink?.audio.volume ?? 0; fill: sink?.audio.muted ? root.muted : root.accent }
					Sub { visible: sink !== null; text: sink ? root.pct(sink.audio.volume) + (sink.audio.muted ? " (muted)" : "") + ", " + sink.audio.channels.length + " ch" : "" }
					Line { text: source ? (source.nickname || source.description) : "No input device" }
					Bar { visible: source !== null; value: source?.audio.volume ?? 0; fill: source?.audio.muted ? root.muted : root.good }
					Sub { text: "Streams on output: " + sinkLinks.linkGroups.length }
					Repeater {
						model: Pipewire.nodes.values.filter(n => n.isStream).slice(0, 4)
						Sub {
							required property var modelData
							text: "  " + (modelData.properties["application.name"] ?? modelData.name) + "  " + root.pct(modelData.audio.volume) + (modelData.isSink ? "" : "  (recording)")
						}
					}
					Item { Layout.fillHeight: true }
				}

				Card {
					title: "MEDIA"
					RowLayout {
						spacing: 12
						Layout.fillWidth: true
						Rectangle {
							implicitWidth: 72
							implicitHeight: 72
							radius: 10
							color: "#3a3d50"
							clip: true
							Image {
								anchors.fill: parent
								source: root.player?.trackArtUrl ?? ""
								fillMode: Image.PreserveAspectCrop
								sourceSize: Qt.size(144, 144)
							}
						}
						ColumnLayout {
							Layout.fillWidth: true
							spacing: 2
							Line { text: root.player ? (root.player.trackTitle || "Unknown title") : "Nothing playing"; font.bold: true }
							Sub { text: root.player ? (root.player.trackArtist || "Unknown artist") : "" }
							Sub { text: root.player ? root.player.identity + (root.player.isPlaying ? "  playing" : "  paused") : "" }
						}
					}
					Bar {
						visible: root.player !== null && root.player.lengthSupported
						value: root.player && root.player.length > 0 ? root.player.position / root.player.length : 0
					}
					Sub {
						visible: root.player !== null && root.player.lengthSupported
						text: root.player ? root.clock(root.player.position) + " / " + root.clock(root.player.length) : ""
					}
					Sub { text: "Players: " + Mpris.players.values.map(p => p.identity).join(", ") }
					Item { Layout.fillHeight: true }
				}

				Card {
					title: "NETWORK"
					Line {
						text: "Wi-Fi " + (root.wifi ? (Networking.wifiEnabled ? "on" : "off") : "not present")
							+ ", internet " + ["unknown", "none", "portal", "limited", "full"][Networking.connectivity]
					}
					Repeater {
						model: root.wifi ? root.wifi.networks.values.slice(0, 5) : []
						RowLayout {
							required property var modelData
							Layout.fillWidth: true
							Line { text: (modelData.connected ? "* " : "  ") + modelData.name; color: modelData.connected ? root.good : root.fg }
							Sub { text: root.pct(modelData.signalStrength) + (modelData.known ? "  saved" : ""); horizontalAlignment: Text.AlignRight; Layout.fillWidth: false }
						}
					}
					Repeater {
						model: root.wired
						Sub {
							required property var modelData
							text: modelData.name + ": " + (modelData.hasLink ? modelData.linkSpeed + " Mbit/s" : "no cable")
						}
					}
					Item { Layout.fillHeight: true }
				}

				Card {
					title: "BLUETOOTH"
					Line { text: adapter ? adapter.name + (adapter.enabled ? " (on)" : " (off)") : "No Bluetooth adapter" }
					Repeater {
						model: Bluetooth.devices.values.slice(0, 5)
						Sub {
							required property var modelData
							text: (modelData.connected ? "* " : "  ") + modelData.name
								+ (modelData.batteryAvailable ? "  " + root.pct(modelData.battery) : "")
							color: modelData.connected ? root.good : root.muted
						}
					}
					Item { Layout.fillHeight: true }
				}

				Card {
					title: "IDLE"
					Line { text: idle.isIdle ? "Idle (> 5 min without input)" : "Active" }
					Sub { text: "Inhibitor: " + (inhibitor.enabled ? "keeping the PC awake" : "off") }
					Sub { text: "Platform: " + Quickshell.env("OS") }
					Item { Layout.fillHeight: true }
				}
			}
		}
	}
}
