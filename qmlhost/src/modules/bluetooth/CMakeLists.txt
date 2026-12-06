# Quickshell.Bluetooth: Windows backend (WinRT Windows.Devices.Bluetooth / Enumeration /
# Radios). C++ types in bluetooth.* / backend.*; the enum holders stay QML singletons.
# --fake-data keeps the deterministic samples (one adapter, Headphones + Mouse).
qmlhost_qml_module(qmlhost-mod-bluetooth
	URI Quickshell.Bluetooth
	SOURCES bluetooth.hpp bluetooth.cpp backend.hpp backend.cpp ../winsvc/winsvc.hpp
	SINGLETONS BluetoothAdapterState.qml BluetoothDeviceState.qml
	DEPENDS qmlhost-mod-support
)
qs_add_module_deps_light(qmlhost-mod-bluetooth quickshell-core)
target_include_directories(qmlhost-mod-bluetooth PRIVATE ${QS_DIR}/src)
target_compile_definitions(qmlhost-mod-bluetooth PRIVATE UNICODE _UNICODE NOMINMAX WIN32_LEAN_AND_MEAN)
target_link_libraries(qmlhost-mod-bluetooth PRIVATE windowsapp ole32)
