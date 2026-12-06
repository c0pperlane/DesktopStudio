# Quickshell.Services.Notifications on Windows: read-only mirror of Windows toasts
# (src/modules/desktop/notifsource.*); see notifications.hpp for the semantics.
qmlhost_qml_module(qmlhost-mod-notifications
	URI Quickshell.Services.Notifications
	SOURCES notifications.hpp notifications.cpp
	DEPENDS qmlhost-desktop quickshell-core
)
target_include_directories(qmlhost-mod-notifications PRIVATE ${QS_DIR}/src)
