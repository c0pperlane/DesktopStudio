# Quickshell.Services.Mpris: Windows backend over the System Media Transport Controls
# (WinRT GlobalSystemMediaTransportControlsSessionManager, in-process). C++ types in
# mpris.* / smtc.*; the enum holders stay QML singletons.
# --fake-data keeps the deterministic sample player ("Music Player", playing).
qmlhost_qml_module(qmlhost-mod-mpris
	URI Quickshell.Services.Mpris
	SOURCES mpris.hpp mpris.cpp smtc.hpp smtc.cpp ../winsvc/winsvc.hpp
	SINGLETONS MprisPlaybackState.qml MprisLoopState.qml
	DEPENDS qmlhost-mod-support
)
qs_add_module_deps_light(qmlhost-mod-mpris quickshell-core)
target_include_directories(qmlhost-mod-mpris PRIVATE ${QS_DIR}/src)
target_compile_definitions(qmlhost-mod-mpris PRIVATE UNICODE _UNICODE NOMINMAX WIN32_LEAN_AND_MEAN)
target_link_libraries(qmlhost-mod-mpris PRIVATE windowsapp ole32)
