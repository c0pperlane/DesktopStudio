// Quickshell.I3.I3IpcListener stub. `ipcEvent` is never emitted on Windows.
import QtQml
import DesktopStudio.QmlHost

QtObject {
	property list<string> subscriptions

	signal ipcEvent(QtObject event)

	Component.onCompleted: StubHost.used("Quickshell.I3", "I3IpcListener")
}
