# Linux command layer (see commands.hpp): handlers compiled into QmlHostCore, plus ds-shim.exe,
# the multicall forwarder that bash (and Process) reach under each command name.
target_sources(quickshell PRIVATE
	${CMAKE_CURRENT_SOURCE_DIR}/commands.hpp
	${CMAKE_CURRENT_SOURCE_DIR}/commands.cpp
	${CMAKE_CURRENT_SOURCE_DIR}/h_hypr.cpp
	${CMAKE_CURRENT_SOURCE_DIR}/h_net.cpp
	${CMAKE_CURRENT_SOURCE_DIR}/h_media.cpp
	${CMAKE_CURRENT_SOURCE_DIR}/h_system.cpp
	${CMAKE_CURRENT_SOURCE_DIR}/h_caelestia.cpp
	${CMAKE_CURRENT_SOURCE_DIR}/caelestia_auto.hpp
	${CMAKE_CURRENT_SOURCE_DIR}/caelestia_autoscheme.cpp
	${CMAKE_CURRENT_SOURCE_DIR}/palette.hpp
	${CMAKE_CURRENT_SOURCE_DIR}/palette.cpp
	${CMAKE_CURRENT_SOURCE_DIR}/material.hpp
	${CMAKE_CURRENT_SOURCE_DIR}/material.cpp
	${CMAKE_CURRENT_SOURCE_DIR}/material_spec.hpp
	${CMAKE_CURRENT_SOURCE_DIR}/material_spec.cpp
	${CMAKE_CURRENT_SOURCE_DIR}/minish.cpp
	${CMAKE_CURRENT_SOURCE_DIR}/selftest_commands.cpp
	${CMAKE_CURRENT_SOURCE_DIR}/selftest_caelestia.cpp
)
# The caelestia CLI's bundled colour schemes (caelestia-dots/cli data/schemes, GPL-3).
file(GLOB_RECURSE QMLHOST_CAELESTIA_SCHEMES RELATIVE ${QMLHOST_SOURCE_DIR}/src/compat/caelestia/schemes
	CONFIGURE_DEPENDS ${QMLHOST_SOURCE_DIR}/src/compat/caelestia/schemes/*.txt)
set(_scheme_files)
foreach(f ${QMLHOST_CAELESTIA_SCHEMES})
	list(APPEND _scheme_files ${QMLHOST_SOURCE_DIR}/src/compat/caelestia/schemes/${f})
	set_source_files_properties(${QMLHOST_SOURCE_DIR}/src/compat/caelestia/schemes/${f} PROPERTIES QT_RESOURCE_ALIAS ${f})
endforeach()
qt_add_resources(quickshell "caelestia-schemes" PREFIX "/qmlhost/caelestia/schemes" FILES ${_scheme_files})
target_link_libraries(quickshell PRIVATE qmlhost-mcu)
target_link_libraries(quickshell PRIVATE powrprof wbemuuid dxva2 ole32 oleaut32 comsuppw
	qmlhost-mod-hyprland qmlhost-mod-networking qmlhost-mod-pipewire qmlhost-mod-mpris qmlhost-desktop)

add_executable(ds-shim ${QMLHOST_SOURCE_DIR}/src/shim/ds-shim.cpp)
target_compile_definitions(ds-shim PRIVATE UNICODE _UNICODE NOMINMAX WIN32_LEAN_AND_MEAN)
set_target_properties(ds-shim PROPERTIES MSVC_RUNTIME_LIBRARY "MultiThreaded" AUTOMOC OFF)
target_link_libraries(ds-shim PRIVATE shell32)
if (MSVC)
	target_link_options(ds-shim PRIVATE /ENTRY:wmainCRTStartup /SUBSYSTEM:CONSOLE)
endif()
add_dependencies(quickshell ds-shim)
