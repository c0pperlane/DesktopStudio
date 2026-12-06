# qmlhost-wm: Hyprland-compatible tiling window manager for --run (shell.json "tiling").
#   layout.*    pure layout engine (dwindle / master, gaps, floating, fullscreen, neighbours)
#   config.*    Hyprland config subset parser (hyprland.conf + Lua) and tiling.json
#   rules.*     which windows tile / float / are left alone (pure)
#   policy.hpp  what may change the tree (static decisions, clicks vs drops, stable min sizes) (pure)
#   elevatedhelper.*  client of the opt-in elevated helper (src/win/wmhelper.hpp) for admin windows
#   manager.*   Win32 side: DesktopModel windows, DWM borders, animations, dispatchers, keybinds
#   mousehook.* WH_MOUSE_LL for Win+drag (only while Win is held)
#   selftest_wm.*  --self-test checks and the layout diagrams
#   profiles/   built-in values for caelestia / end_4 when their hypr folder is not found
qt_add_library(qmlhost-wm STATIC
	layout.hpp layout.cpp
	config.hpp config.cpp
	rules.hpp rules.cpp
	policy.hpp
	elevatedhelper.hpp elevatedhelper.cpp
	manager.hpp manager.cpp
	mousehook.hpp mousehook.cpp
	selftest_wm.hpp selftest_wm.cpp
)
target_include_directories(qmlhost-wm PUBLIC ${QMLHOST_SOURCE_DIR}/src PRIVATE ${QS_DIR}/src)
target_compile_definitions(qmlhost-wm PRIVATE UNICODE _UNICODE NOMINMAX WIN32_LEAN_AND_MEAN)
target_link_libraries(qmlhost-wm
	PUBLIC Qt::Core Qt::Gui
	PRIVATE Qt::CorePrivate qmlhost-desktop qmlhost-mod-hyprland user32 dwmapi shell32 shcore advapi32)
target_link_libraries(quickshell PRIVATE qmlhost-wm)

set(_qmlhost_tiling_profiles
	${CMAKE_CURRENT_SOURCE_DIR}/profiles/caelestia.json
	${CMAKE_CURRENT_SOURCE_DIR}/profiles/end4.json)
qt_add_resources(quickshell "qmlhost_tiling_profiles"
	PREFIX "/qmlhost/tiling"
	BASE ${CMAKE_CURRENT_SOURCE_DIR}/profiles
	FILES ${_qmlhost_tiling_profiles}
)
