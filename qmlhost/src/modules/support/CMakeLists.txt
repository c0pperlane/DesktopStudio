# DesktopStudio.QmlHost: StubHost singleton + ObjectListModel, used by every stub module,
# and SessionLockHost (WlSessionLock lockMode, capture exclusion, keyboard hook, foreground guard),
# and idlestate (window suppression / item visibility shared with the host's idle governor).
qt_add_library(qmlhost-mod-support STATIC stubhost.cpp stubhost.hpp sessionlock.cpp sessionlock.hpp
	idlestate.cpp idlestate.hpp)

qt_add_qml_module(qmlhost-mod-support
	URI DesktopStudio.QmlHost
	VERSION 0.1
	DEPENDENCIES QtQml
)

target_link_libraries(qmlhost-mod-support PRIVATE Qt::Quick Qt::Qml)
target_link_libraries(quickshell PRIVATE qmlhost-mod-supportplugin)
target_link_libraries(qmlhost-mod-support PRIVATE user32 gdi32)
target_compile_definitions(qmlhost-mod-support PRIVATE NOMINMAX)
