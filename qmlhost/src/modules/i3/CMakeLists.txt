# Quickshell.I3 stub (inert; no fake data).
# Replace with a real Windows backend by adding SOURCES (C++ QML_ELEMENT types) and removing QML files.
qmlhost_qml_module(qmlhost-mod-i3
	URI Quickshell.I3
	SINGLETONS I3.qml
	QML_FILES I3Event.qml I3Workspace.qml I3Monitor.qml I3IpcListener.qml
)
