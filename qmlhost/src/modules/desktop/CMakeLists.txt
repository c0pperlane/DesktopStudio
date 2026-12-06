# qmlhost-desktop: process-wide Windows desktop backends shared by the QML modules
# Quickshell.Hyprland, Quickshell.Wayland (ToplevelManager), Quickshell.Services.SystemTray and
# Quickshell.Services.Notifications, plus `--notify-send` and the backend self-tests.
#   workspaces.*    virtual desktops (IVirtualDesktopManager + build-guarded internal interfaces)
#   desktopmodel.*  workspaces + EnumWindows/WinEvent toplevels + synthesized Hyprland events
#   trayfeed.*      Desktop Studio tray hook feed client (DesktopStudio.TrayFeed.1)
#   traymenu.*      tray menus read invisibly: #32768 (MN_GETHMENU) and custom-drawn (traymenu_uia.*: UI Automation)
#   trayquit.*      fallback tray entries (Close window / Quit / Force quit / app menu) + protected-process rules
#   notifsource.*   UserNotificationListener / wpndatabase.db read-only mirror
#   hotkeys.*       RegisterHotKey manager (GlobalShortcut), plus hook chords / Win tap
#   winkeys.*       WH_KEYBOARD_LL / WH_MOUSE_LL thread + the Win-tap state machine
#   shortcutdefaults.*  per-config default binds, shortcuts.json merge, Hyprland bind parser
#   focusgrablogic.hpp  HyprlandFocusGrab decisions (pure)
#   startguard.*    closes Start if it opens while the shell binds the Win tap; focus keeper
#   launchfollow.*  a launched app's window on another desktop comes to the current one (+ logic.hpp)
#   notifysend.*    notify-send equivalent (WinRT toasts)
#   winrt_bridge.*  the only C++/WinRT translation unit
qt_add_library(qmlhost-desktop STATIC
	common.hpp common.cpp
	workspaces.hpp workspaces.cpp
	switchanim.hpp switchanim.cpp
	desktopmodel.hpp desktopmodel.cpp
	trayfeed.hpp trayfeed.cpp
	traymenu.hpp traymenu.cpp traymenu_uia.hpp traymenu_uia.cpp selftest_traymenu.cpp
	trayquit.hpp trayquit.cpp
	hotkeys.hpp hotkeys.cpp
	winkeys.hpp winkeys.cpp
	shortcutdefaults.hpp shortcutdefaults.cpp
	focusgrablogic.hpp
	startguard.hpp startguard.cpp startguardlogic.hpp
	launchfollow.hpp launchfollow.cpp launchfollowlogic.hpp
	notifsource.hpp notifsource.cpp
	notifysend.hpp notifysend.cpp
	winrt_bridge.hpp winrt_bridge.cpp
	selftest_desktop.hpp selftest_desktop.cpp
)
target_include_directories(qmlhost-desktop PUBLIC ${QMLHOST_SOURCE_DIR}/src PRIVATE ${QS_DIR}/src)
target_compile_definitions(qmlhost-desktop PRIVATE UNICODE _UNICODE NOMINMAX WIN32_LEAN_AND_MEAN)
target_link_libraries(qmlhost-desktop
	PUBLIC Qt::Core Qt::Gui Qt::Qml
	PRIVATE ole32 oleaut32 oleacc user32 gdi32 msimg32 shell32 dwmapi advapi32 runtimeobject windowsapp)
# winsqlite3.dll is loaded at runtime from System32 (no import library).
target_link_libraries(quickshell PRIVATE qmlhost-desktop)

# GlobalShortcut default binds per known config (shortcutdefaults.hpp): :/qmlhost/shortcuts/<id>.json
set(_qmlhost_shortcut_defaults
	${QMLHOST_SOURCE_DIR}/src/compat/caelestia/shortcuts.json
	${QMLHOST_SOURCE_DIR}/src/compat/end4/shortcuts.json)
set_source_files_properties(${QMLHOST_SOURCE_DIR}/src/compat/caelestia/shortcuts.json PROPERTIES QT_RESOURCE_ALIAS caelestia.json)
set_source_files_properties(${QMLHOST_SOURCE_DIR}/src/compat/end4/shortcuts.json PROPERTIES QT_RESOURCE_ALIAS end4-ii.json)
qt_add_resources(quickshell "qmlhost_shortcut_defaults"
	PREFIX "/qmlhost/shortcuts"
	FILES ${_qmlhost_shortcut_defaults}
)
