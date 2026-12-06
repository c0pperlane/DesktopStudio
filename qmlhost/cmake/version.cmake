# Desktop Studio version resource for QmlHost.exe and QmlHostCore.exe (verify.ps1 checks that every
# shipped exe carries the build version). build.ps1 passes -DQMLHOST_DS_VERSION=<a.b.c.d> on every
# configure, taken from DESKTOPSTUDIO_VERSION; a standalone build gets 0.2.0.0 like runtime\build.ps1.
set(QMLHOST_DS_VERSION "0.2.0.0" CACHE STRING "Desktop Studio build version (four numbers)")
if (NOT QMLHOST_DS_VERSION MATCHES "^[0-9]+\\.[0-9]+\\.[0-9]+\\.[0-9]+$")
	message(FATAL_ERROR "QMLHOST_DS_VERSION must have four numbers: ${QMLHOST_DS_VERSION}")
endif()
set(DS_VERSION "${QMLHOST_DS_VERSION}")
string(REPLACE "." "," DS_VERSION_COMMA "${DS_VERSION}")

function(qmlhost_version_resource target name description)
	set(DS_NAME "${name}")
	set(DS_DESCRIPTION "${description}")
	set(rc "${CMAKE_CURRENT_BINARY_DIR}/version-${name}.rc")
	configure_file("${QMLHOST_SOURCE_DIR}/cmake/version.rc.in" "${rc}" @ONLY)
	target_sources(${target} PRIVATE "${rc}")
endfunction()

qmlhost_version_resource(QmlHost QmlHost "Desktop Studio QML shell host")
qmlhost_version_resource(quickshell QmlHostCore "Desktop Studio QML shell host (Qt)")
qmlhost_version_resource(ds-shim ds-shim "Desktop Studio QML command shim")
