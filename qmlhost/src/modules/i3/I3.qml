pragma Singleton

// Quickshell.I3.I3 stub: no i3/Sway IPC on Windows. Always inert (no fake data).
import QtQml
import DesktopStudio.QmlHost

QtObject {
	id: root

	readonly property string socketPath: ""
	readonly property I3Workspace focusedWorkspace: null
	// Never null so unguarded `I3.focusedMonitor.name` does not throw.
	readonly property I3Monitor focusedMonitor: inertMonitor
	readonly property ObjectListModel monitors: ObjectListModel {}
	readonly property ObjectListModel workspaces: ObjectListModel {}

	signal rawEvent(QtObject event)
	signal connected()

	function dispatch(request) {
		StubHost.unsupported("Quickshell.I3", "I3.dispatch");
	}
	function refreshMonitors() {}
	function refreshWorkspaces() {}
	function findWorkspaceByName(name) {
		return null;
	}
	function findMonitorByName(name) {
		return null;
	}
	function monitorFor(screen) {
		return inertMonitor;
	}

	readonly property I3Monitor _inertMonitor: I3Monitor {
		id: inertMonitor
	}

	Component.onCompleted: StubHost.used("Quickshell.I3", "I3")
}
