# Quickshell.Services.Pipewire: Windows backend over Core Audio (MMDevice endpoints,
# IAudioEndpointVolume, audio sessions as stream nodes). C++ types in pipewire.* / wasapi.*;
# enum holders, PwNodeLinkTracker and the inert PwNodePeakMonitor stay QML.
# --fake-data keeps the deterministic samples (Speakers, Microphone, Music Player stream).
qmlhost_qml_module(qmlhost-mod-pipewire
	URI Quickshell.Services.Pipewire
	SOURCES pipewire.hpp pipewire.cpp wasapi.hpp wasapi.cpp ../winsvc/winsvc.hpp
	SINGLETONS PwLinkState.qml PwNodeType.qml PwAudioChannel.qml
	QML_FILES PwNodeLinkTracker.qml PwNodePeakMonitor.qml
	DEPENDS qmlhost-mod-support
)
qs_add_module_deps_light(qmlhost-mod-pipewire quickshell-core)
target_include_directories(qmlhost-mod-pipewire PRIVATE ${QS_DIR}/src)
target_compile_definitions(qmlhost-mod-pipewire PRIVATE UNICODE _UNICODE NOMINMAX WIN32_LEAN_AND_MEAN)
target_link_libraries(qmlhost-mod-pipewire PRIVATE ole32 version shlwapi)
