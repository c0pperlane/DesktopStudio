// Quickshell.Wayland.WlSessionLockSurface on Windows: a full-screen, focusable, topmost panel on
// the Overlay layer, created by WlSessionLock for each screen (`screen` is set by the lock).
// The lock behaviour (capture exclusion, foreground guard, key blocking) is in WlSessionLock.qml
// and src/modules/support/sessionlock.hpp.
import QtQuick
import Quickshell

PanelWindow {
	id: root

	readonly property bool backingWindowVisible: root.visible

	visible: false
	color: "black"
	focusable: true
	exclusionMode: ExclusionMode.Ignore
	WlrLayershell.layer: WlrLayer.Overlay
	WlrLayershell.keyboardFocus: WlrKeyboardFocus.Exclusive
	WlrLayershell.namespace: "quickshell:lock"
	anchors {
		left: true
		right: true
		top: true
		bottom: true
	}
}
