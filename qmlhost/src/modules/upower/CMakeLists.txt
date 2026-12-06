# Quickshell.Services.UPower: Windows backend (IOCTL_BATTERY / GetSystemPowerStatus, power
# mode overlays). C++ types in upower.*; the enum holders stay QML singletons.
# --fake-data keeps the deterministic sample battery (76 %, discharging).
qmlhost_qml_module(qmlhost-mod-upower
	URI Quickshell.Services.UPower
	SOURCES upower.hpp upower.cpp ../winsvc/winsvc.hpp
	SINGLETONS UPowerDeviceState.qml UPowerDeviceType.qml PowerProfile.qml
		PerformanceDegradationReason.qml
	DEPENDS qmlhost-mod-support
)
qs_add_module_deps_light(qmlhost-mod-upower quickshell-core)
target_include_directories(qmlhost-mod-upower PRIVATE ${QS_DIR}/src)
target_compile_definitions(qmlhost-mod-upower PRIVATE UNICODE _UNICODE NOMINMAX WIN32_LEAN_AND_MEAN)
target_link_libraries(qmlhost-mod-upower PRIVATE setupapi powrprof user32)
