# Quickshell.Wayland on Windows.
#   C++ (layershell.*): WlrLayershell attached properties -> Windows PanelWindow backend,
#                       WlrLayer / WlrKeyboardFocus enums, BackgroundEffect (inert).
#   C++ (idle.*): IdleMonitor (GetLastInputInfo), IdleInhibitor (SetThreadExecutionState).
#   C++ (toplevel.*): ToplevelManager / Toplevel from the desktop model (src/modules/desktop).
#   C++ (screencopy.*, capture_win.*): ScreencopyView via Windows.Graphics.Capture (GDI fallback).
#   QML: WlSessionLock + WlSessionLockSurface (lockMode, see support/sessionlock.hpp),
#        ShortcutInhibitor (stub).
qmlhost_qml_module(qmlhost-mod-wayland
	URI Quickshell.Wayland
	SOURCES layershell.hpp layershell.cpp idle.hpp idle.cpp toplevel.hpp toplevel.cpp
		screencopy.hpp screencopy.cpp capture_win.hpp capture_win.cpp
	QML_FILES ShortcutInhibitor.qml WlSessionLock.qml WlSessionLockSurface.qml
	DEPENDS qmlhost-mod-support qmlhost-desktop quickshell-core quickshell-window
)
# toplevel.*: Quickshell core (ObjectModel) headers.
target_include_directories(qmlhost-mod-wayland PRIVATE ${QS_DIR}/src)
target_compile_definitions(qmlhost-mod-wayland PRIVATE UNICODE _UNICODE NOMINMAX WIN32_LEAN_AND_MEAN)
target_link_libraries(qmlhost-mod-wayland PRIVATE Qt::GuiPrivate d3d11 dxgi user32 gdi32 runtimeobject windowsapp)
