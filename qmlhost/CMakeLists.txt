# Desktop Studio QmlHost: Quickshell-compatible QML shell host for Windows.
# Builds qt\QmlHostCore.exe (Qt, vendored Quickshell core, Windows backends, stub modules)
# and QmlHost.exe (tiny launcher, no Qt). Use build.ps1; it builds out-of-tree in %TEMP%.
cmake_minimum_required(VERSION 3.21)
project(QmlHost VERSION 0.1.0 LANGUAGES CXX C)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(QMLHOST_SOURCE_DIR ${CMAKE_CURRENT_SOURCE_DIR})
set(QS_DIR ${CMAKE_CURRENT_SOURCE_DIR}/third_party/quickshell)

if (NOT CMAKE_BUILD_TYPE)
	set(CMAKE_BUILD_TYPE Release)
endif()

# ---- launcher (no Qt) -------------------------------------------------------------
add_executable(QmlHost src/launcher/launcher.cpp src/win/locksettings.hpp src/win/wmhelper.hpp)
target_include_directories(QmlHost PRIVATE src)
# --lock-guardian / --restore-native-lock (src/win/locksettings.hpp)
target_link_libraries(QmlHost PRIVATE advapi32 user32 ole32 powrprof)
target_compile_definitions(QmlHost PRIVATE UNICODE _UNICODE NOMINMAX WIN32_LEAN_AND_MEAN)
set_target_properties(QmlHost PROPERTIES MSVC_RUNTIME_LIBRARY "MultiThreaded")

# ---- elevated WM helper (/SUBSYSTEM:WINDOWS, no Qt, no console window) ------------
add_executable(QmlHostWmHelper WIN32 src/launcher/wmhelper_main.cpp src/win/wmhelper.hpp)
target_include_directories(QmlHostWmHelper PRIVATE src)
target_link_libraries(QmlHostWmHelper PRIVATE advapi32 user32 ole32)
target_compile_definitions(QmlHostWmHelper PRIVATE UNICODE _UNICODE NOMINMAX WIN32_LEAN_AND_MEAN)
set_target_properties(QmlHostWmHelper PROPERTIES MSVC_RUNTIME_LIBRARY "MultiThreaded")

# ---- variables expected by the vendored Quickshell CMake ---------------------------
set(quickshell_VERSION "0.3.2")
set(quickshell_VERSION_MAJOR 0)
set(quickshell_VERSION_MINOR 3)
set(quickshell_VERSION_PATCH 2)
set(UNRELEASED_FEATURES "")
set(GIT_REVISION "9b0f339b19057f4731bf3b48293307d7ef241671")
set(DISTRIBUTOR "Desktop Studio")
set(CRASHREPORT_URL "")
set(QS_BUILD_OPTIONS "  Distributor: Desktop Studio (Windows port)")
set(CRASH_HANDLER OFF)
set(NO_PCH ON)
set(SOCKETS ON)
set(BUILD_TESTING OFF)
# Silences install-qml-module.cmake; we stage qmldir/qmltypes ourselves.
set(INSTALL_QMLDIR "${CMAKE_BINARY_DIR}/qml-install" CACHE STRING "" FORCE)

if (MSVC)
	add_compile_options(/permissive- /Zc:__cplusplus /Zc:preprocessor /utf-8 /EHsc /bigobj /W3
		/wd4996 /wd4267 /wd4244 /wd4005)
	add_compile_definitions(_CRT_SECURE_NO_WARNINGS)
endif()

find_package(Qt6 6.10 REQUIRED COMPONENTS Core Gui Qml Quick QuickControls2 Widgets ShaderTools Network)
set(QT_NO_PRIVATE_MODULE_WARNING ON)
find_package(Qt6 REQUIRED COMPONENTS QuickPrivate GuiPrivate ShaderToolsPrivate)

set(CMAKE_AUTOUIC OFF)
qt_standard_project_setup(REQUIRES 6.6)
set(QT_QML_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/qml_modules)

include(${QS_DIR}/cmake/install-qml-module.cmake)
include(${QS_DIR}/cmake/util.cmake)
include(${QS_DIR}/cmake/pch.cmake)
include(cmake/qmlhost.cmake)

# ---- QmlHostCore (target name must be `quickshell`: upstream subdirs link into it) ---
qt_add_executable(quickshell
	src/main.cpp
	src/host/hostcommon.hpp
	src/host/hostcommon.cpp
	src/host/qmllog.hpp
	src/host/qmllog.cpp
	src/host/status.hpp
	src/host/status.cpp
	src/host/screens.hpp
	src/host/screens.cpp
	src/host/launch.hpp
	src/host/launch.cpp
	src/host/render.cpp
	src/host/check.cpp
	src/host/selftest.cpp
	src/host/selftest_services.cpp
	src/host/selftest_lock.cpp
	src/host/selftest_nativelock.cpp
	src/host/nativelock.hpp
	src/host/nativelock.cpp
	src/win/locksettings.hpp
	src/host/selftest_cae3.cpp
	src/host/acceptance.cpp
	src/host/fonts.cpp
	src/host/shadercache.cpp
	src/host/watchdog.cpp
	src/host/perf.hpp
	src/host/perf.cpp
	src/host/selftest_perf.cpp
	src/host/gamemode.hpp
	src/host/gamemode.cpp
	src/host/selftest_gamemode.cpp
	src/host/compatoverlay.cpp
	src/host/appcatalog.cpp
	src/host/qmllstooling.cpp
	src/win/process_win.hpp
	src/win/process_win.cpp
	src/win/appbar.hpp
	src/win/appbar.cpp
	src/win/panelwindow.hpp
	src/win/panelwindow.cpp
)
set_target_properties(quickshell PROPERTIES OUTPUT_NAME QmlHostCore)
target_include_directories(quickshell PRIVATE src ${QS_DIR}/src)
target_compile_definitions(quickshell PRIVATE UNICODE _UNICODE NOMINMAX WIN32_LEAN_AND_MEAN
	QMLHOST_VERSION="${PROJECT_VERSION}")
target_link_libraries(quickshell PRIVATE
	Qt::Core Qt::Gui Qt::GuiPrivate Qt::Qml Qt::Quick Qt::QuickPrivate Qt::QuickControls2
	Qt::Widgets Qt::Network Qt::ShaderTools Qt::ShaderToolsPrivate quickshell-build
	user32 shell32 gdi32 dwmapi advapi32 crypt32 dbghelp version shlwapi dxgi d3d11 wtsapi32 powrprof ole32)

qt_add_resources(quickshell "qmlhost_data"
	PREFIX "/qmlhost"
	BASE src
	FILES src/capabilities.json
)

# Windows PanelWindow backend registration (engine plugin; OBJECT lib so the static
# registrar is never dropped by the linker).
add_library(qmlhost-win-init OBJECT src/win/init.cpp)
target_include_directories(qmlhost-win-init PRIVATE src ${QS_DIR}/src)
target_link_libraries(qmlhost-win-init PRIVATE Qt::Qml Qt::Quick Qt::QuickPrivate Qt::GuiPrivate)
target_link_libraries(quickshell PRIVATE qmlhost-win-init)

# ---- vendored Quickshell (third_party/quickshell, see PATCHES.md) ------------------
add_subdirectory(${QS_DIR}/src/build qs/build)
add_subdirectory(${QS_DIR}/src/core qs/core)
add_subdirectory(${QS_DIR}/src/debug qs/debug)
add_subdirectory(${QS_DIR}/src/ipc qs/ipc)
add_subdirectory(${QS_DIR}/src/window qs/window)
add_subdirectory(${QS_DIR}/src/io qs/io)
add_subdirectory(${QS_DIR}/src/widgets qs/widgets)
add_subdirectory(${QS_DIR}/src/ui qs/ui)
add_subdirectory(${QS_DIR}/src/windowmanager qs/windowmanager)

# ---- our QML modules ------------------------------------------------------------
add_subdirectory(src/modules/support)
# Windows desktop backends (virtual desktops, toplevels, tray feed, notifications, hotkeys).
add_subdirectory(src/modules/desktop)
foreach(mod wayland hyprland i3 dbusmenu bluetooth networking greetd mpris notifications pam
		pipewire polkit systemtray upower)
	add_subdirectory(src/modules/${mod})
endforeach()

# ---- compat overlays (Windows implementations of shells' native QML plugins) -------
# QMLHOST_WITH_CAELESTIA: caelestia-shell's Caelestia.* modules (third_party/caelestia-plugin).
option(QMLHOST_WITH_CAELESTIA "Build the Caelestia.* compat modules" ON)
if (QMLHOST_WITH_CAELESTIA)
	add_subdirectory(src/compat/caelestia)
endif()
add_subdirectory(src/compat/m3shapes)
add_subdirectory(src/compat/qtcompat)
# org.kde.kirigami (Icon) + org.kde.syntaxhighlighting (inert), used by end_4's dots-hyprland.
add_subdirectory(src/compat/kde)
# end_4 dots-hyprland compat overlay (XDG paths, /tmp).
add_subdirectory(src/compat/end4)
# Google material-color-utilities (C++, Apache-2.0): caelestia's dynamic schemes (src/commands/material*).
add_subdirectory(third_party/material-color-utilities)
# Linux command layer (hyprctl, nmcli, wl-copy... handlers, ds-shim.exe, built-in shell).
add_subdirectory(src/commands)
# Tiling window manager (Hyprland dwindle/master, DWM borders) for --run (shell.json "tiling").
add_subdirectory(src/wm)

# ---- Desktop Studio version resource (all exes; see cmake/version.cmake) ----------
include(cmake/version.cmake)
qmlhost_version_resource(QmlHostWmHelper QmlHostWmHelper "Desktop Studio QML elevated WM helper")
