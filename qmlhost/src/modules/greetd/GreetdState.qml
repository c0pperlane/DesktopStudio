pragma Singleton

// Quickshell.Services.Greetd.GreetdState enum holder.
import QtQml
import DesktopStudio.QmlHost

QtObject {
	enum Enum {
		Inactive = 0,
		Authenticating = 1,
		ReadyToLaunch = 2,
		Launching = 3,
		Launched = 4
	}

	function toString(value: int): string {
		switch (value) {
		case GreetdState.Authenticating: return "Authenticating";
		case GreetdState.ReadyToLaunch: return "ReadyToLaunch";
		case GreetdState.Launching: return "Launching";
		case GreetdState.Launched: return "Launched";
		case GreetdState.Inactive:
		default: return "Inactive";
		}
	}

	Component.onCompleted: StubHost.used("Quickshell.Services.Greetd", "GreetdState")
}
