// Quickshell.Services.Polkit.PolkitAgent stub: no polkit on Windows. Never registers,
// never receives requests, `flow` stays null.
import QtQml
import DesktopStudio.QmlHost

QtObject {
	property string path: ""
	readonly property bool isRegistered: false
	readonly property bool isActive: false
	readonly property AuthFlow flow: null

	signal authenticationRequestStarted()

	Component.onCompleted: StubHost.used("Quickshell.Services.Polkit", "PolkitAgent")
}
