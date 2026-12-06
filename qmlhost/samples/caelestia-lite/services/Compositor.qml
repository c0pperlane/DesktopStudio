pragma Singleton
import QtQuick
import Quickshell.Hyprland

// Workspace state from Quickshell.Hyprland. On Windows the module is a stub: empty unless
// rendered with --fake-data, in which case it shows five sample workspaces.
QtObject {
	readonly property var workspaces: Hyprland.workspaces.values
	readonly property int workspaceCount: Math.max(5, workspaces.reduce((m, w) => Math.max(m, w.id), 0))
	readonly property int focusedId: Hyprland.focusedWorkspace ? Hyprland.focusedWorkspace.id : 1
	readonly property var occupied: workspaces.filter(w => w.toplevels.count > 0 || w.lastIpcObject.windows > 0).map(w => w.id)
}
