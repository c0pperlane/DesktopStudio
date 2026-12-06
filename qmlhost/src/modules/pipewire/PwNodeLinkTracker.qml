// Quickshell.Services.Pipewire.PwNodeLinkTracker: link groups (excluding monitors) that
// target a sink node or come from a source node, filtered from Pipewire.linkGroups.
import QtQml

QtObject {
	id: root

	property PwNode node: null
	readonly property list<QtObject> linkGroups: root.node !== null
		? Pipewire.linkGroups.values.filter(g => root.node.isSink ? g.target === root.node : g.source === root.node)
		: []
}
