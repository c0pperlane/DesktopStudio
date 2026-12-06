// Quickshell.Networking.NMSettings stub (uncreatable upstream). Inert defaults.
import QtQml
import DesktopStudio.QmlHost

QtObject {
	// `id` is not assignable in a declaration; set `stubId` instead.
	property string stubId: ""
	property string id: stubId
	property string uuid: ""

	signal loaded()
	signal settingsChanged(var settings)

	function clearSecrets() {
		StubHost.unsupported("Quickshell.Networking", "NMSettings.clearSecrets");
	}
	function forget() {
		StubHost.unsupported("Quickshell.Networking", "NMSettings.forget");
	}
	function write(settings) {
		StubHost.unsupported("Quickshell.Networking", "NMSettings.write");
	}
	function read() {
		return ({});
	}

	Component.onCompleted: StubHost.used("Quickshell.Networking", "NMSettings")
}
