# Quickshell.DBusMenu stub inheriting real QsMenuHandle / QsMenuEntry types.
qmlhost_qml_module(qmlhost-mod-dbusmenu
	URI Quickshell.DBusMenu
	SOURCES dbusmenu.hpp dbusmenu.cpp
	DEPENDS qmlhost-mod-support quickshell-core
)
target_include_directories(qmlhost-mod-dbusmenu PRIVATE ${QS_DIR}/src)
