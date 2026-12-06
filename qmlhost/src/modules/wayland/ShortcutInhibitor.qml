// Quickshell.Wayland.ShortcutInhibitor stub: never active.
import QtQml
import DesktopStudio.QmlHost

QtObject {
	property bool enabled: false
	property QtObject window: null
	readonly property bool active: false

	signal cancelled()

	Component.onCompleted: StubHost.used("Quickshell.Wayland", "ShortcutInhibitor")
}
