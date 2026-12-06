pragma Singleton
import QtQuick
import Quickshell.Services.UPower
import Quickshell.Services.Pipewire
import Quickshell.Networking

// Battery, audio and network state (stubs on Windows; sample values with --fake-data).
QtObject {
	readonly property real battery: UPower.displayDevice && UPower.displayDevice.isPresent ? UPower.displayDevice.percentage : -1
	readonly property bool charging: UPower.displayDevice ? UPower.displayDevice.state === UPowerDeviceState.Charging : false
	readonly property var sink: Pipewire.defaultAudioSink
	readonly property real volume: sink && sink.audio ? sink.audio.volume : -1
	readonly property bool muted: sink && sink.audio ? sink.audio.muted : false
	readonly property bool networkUp: Networking.connectivity === NetworkConnectivity.Full
}
