// Quickshell.Services.Pipewire.PwNodePeakMonitor stub.
// Peaks are zero; under fakeData a fixed level (0.4) per channel of the node.
import QtQml
import DesktopStudio.QmlHost

QtObject {
	id: root

	property PwNode node: null
	property bool enabled: true
	readonly property list<int> channels: root.node && root.node.audio ? root.node.audio.channels : []
	readonly property list<real> peaks: root.channels.map(() => StubHost.fakeData && root.enabled ? 0.4 : 0)
	readonly property real peak: root.peaks.length > 0 ? Math.max(...root.peaks) : 0

	Component.onCompleted: StubHost.used("Quickshell.Services.Pipewire", "PwNodePeakMonitor")
}
