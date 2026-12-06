pragma Singleton

// Quickshell.Services.Greetd.Greetd stub: no greetd on Windows. Always unavailable.
import QtQml
import DesktopStudio.QmlHost

QtObject {
	readonly property bool available: false
	readonly property int state: GreetdState.Inactive
	readonly property string user: ""

	signal authMessage(string message, bool error, bool responseRequired, bool echoResponse)
	signal authFailure(string message)
	signal readyToLaunch()
	signal launched()
	signal error(string error)

	function createSession(user) {
		StubHost.unsupported("Quickshell.Services.Greetd", "Greetd.createSession");
	}
	function cancelSession() {}
	function respond(response) {
		StubHost.unsupported("Quickshell.Services.Greetd", "Greetd.respond");
	}
	function launch(command, environment, quit) {
		StubHost.unsupported("Quickshell.Services.Greetd", "Greetd.launch");
	}

	Component.onCompleted: StubHost.used("Quickshell.Services.Greetd", "Greetd")
}
