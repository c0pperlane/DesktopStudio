# Quickshell.Hyprland on Windows: virtual desktops as workspaces, EnumWindows/WinEvent toplevels,
# synthesized rawEvent lines, a dispatcher emulation, RegisterHotKey/keyboard-hook GlobalShortcut
# (with per-config default binds) and HyprlandFocusGrab (mouse hook + foreground events).
# Backends live in src/modules/desktop (qmlhost-desktop).
qmlhost_qml_module(qmlhost-mod-hyprland
	URI Quickshell.Hyprland
	SOURCES hyprland.hpp hyprland.cpp dispatch.cpp globalshortcut.hpp globalshortcut.cpp focusgrab.hpp focusgrab.cpp
	DEPENDS qmlhost-desktop quickshell-core quickshell-window
)
target_include_directories(qmlhost-mod-hyprland PRIVATE ${QS_DIR}/src)
target_compile_definitions(qmlhost-mod-hyprland PRIVATE UNICODE _UNICODE NOMINMAX WIN32_LEAN_AND_MEAN)
target_link_libraries(qmlhost-mod-hyprland PRIVATE user32)
