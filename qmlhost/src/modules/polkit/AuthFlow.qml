// Quickshell.Services.Polkit.AuthFlow stub (uncreatable upstream). Inert defaults.
// Identity (C++-only upstream) has no stub type; identities is always empty.
import QtQml
import DesktopStudio.QmlHost

QtObject {
	property string message: ""
	property string iconName: ""
	property string actionId: ""
	property string cookie: ""
	property list<QtObject> identities
	property QtObject selectedIdentity: null
	property bool isResponseRequired: false
	property string inputPrompt: ""
	property bool responseVisible: false
	property string supplementaryMessage: ""
	property bool supplementaryIsError: false
	property bool isCompleted: false
	property bool isSuccessful: false
	property bool isCancelled: false
	property bool failed: false

	signal authenticationSucceeded()
	signal authenticationFailed()
	signal authenticationRequestCancelled()

	function submit(value) {
		StubHost.unsupported("Quickshell.Services.Polkit", "AuthFlow.submit");
	}
	function cancelAuthenticationRequest() {}

	Component.onCompleted: StubHost.used("Quickshell.Services.Polkit", "AuthFlow")
}
