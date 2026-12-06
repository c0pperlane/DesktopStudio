// Quickshell.I3.I3Monitor stub (uncreatable upstream). Inert defaults.
import QtQml
import DesktopStudio.QmlHost

QtObject {
	// `id` is not assignable in a declaration; set `stubId` instead.
	property int stubId: -1
	property int id: stubId
	property string name: ""
	property bool power: false
	property QtObject activeWorkspace: null // I3Workspace
	readonly property QtObject focusedWorkspace: activeWorkspace // deprecated upstream alias
	property int x: 0
	property int y: 0
	property int width: 0
	property int height: 0
	property real scale: 1
	property bool focused: false
	property var lastIpcObject: ({})

	Component.onCompleted: StubHost.used("Quickshell.I3", "I3Monitor")
}
