# Quickshell.Networking: Windows backend (WLAN API, IP Helper, INetworkListManager,
# Windows.Devices.Radios). C++ types in networking.* / backend.*; enum holders and the
# NetworkManager-only NMSettings stay QML.
# --fake-data keeps the deterministic samples (wlan0 on "HomeWifi").
qmlhost_qml_module(qmlhost-mod-networking
	URI Quickshell.Networking
	SOURCES networking.hpp networking.cpp backend.hpp backend.cpp ../winsvc/winsvc.hpp
	SINGLETONS NetworkConnectivity.qml NetworkBackendType.qml ConnectionState.qml
		ConnectionFailReason.qml DeviceType.qml WifiSecurityType.qml WifiDeviceMode.qml
	QML_FILES NMSettings.qml
	DEPENDS qmlhost-mod-support
)
qs_add_module_deps_light(qmlhost-mod-networking quickshell-core)
target_include_directories(qmlhost-mod-networking PRIVATE ${QS_DIR}/src)
target_compile_definitions(qmlhost-mod-networking PRIVATE UNICODE _UNICODE NOMINMAX WIN32_LEAN_AND_MEAN)
target_link_libraries(qmlhost-mod-networking PRIVATE wlanapi iphlpapi ole32 oleaut32 windowsapp)
