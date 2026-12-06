# Quickshell.Services.SystemTray on Windows: items from Desktop Studio's Explorer tray hook feed
# (src/modules/desktop/trayfeed.*); see systemtray.hpp for the mapping.
qmlhost_qml_module(qmlhost-mod-systemtray
	URI Quickshell.Services.SystemTray
	SOURCES systemtray.hpp systemtray.cpp
	DEPENDS qmlhost-desktop quickshell-core
)
target_include_directories(qmlhost-mod-systemtray PRIVATE ${QS_DIR}/src)
target_compile_definitions(qmlhost-mod-systemtray PRIVATE UNICODE _UNICODE NOMINMAX WIN32_LEAN_AND_MEAN)
