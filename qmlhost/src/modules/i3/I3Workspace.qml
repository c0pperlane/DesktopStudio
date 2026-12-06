// Quickshell.I3.I3Workspace stub (uncreatable upstream). Inert defaults.
import QtQml
import DesktopStudio.QmlHost

QtObject {
	// `id` is not assignable in a declaration; set `stubId` instead.
	property int stubId: -1
	property int id: stubId
	property string name: ""
	property int number: -1
	readonly property int num: number // deprecated upstream alias
	property bool urgent: false
	property bool active: false
	property bool focused: false
	property QtObject monitor: null // I3Monitor
	property var lastIpcObject: ({})

	function activate() {
		StubHost.unsupported("Quickshell.I3", "I3Workspace.activate");
	}

	Component.onCompleted: StubHost.used("Quickshell.I3", "I3Workspace")
}
