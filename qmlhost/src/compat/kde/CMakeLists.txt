# KDE Frameworks compat modules (no KDE build): the subsets Quickshell configs use.
#   org.kde.kirigami            -> Icon (C++, kirigamiicon.*): theme / file / Windows exe icons
#   org.kde.syntaxhighlighting  -> SyntaxHighlighter + Repository: inert (plain text)
set_source_files_properties(Units.qml Theme.qml PROPERTIES QT_QML_SINGLETON_TYPE TRUE)
qt_add_library(qmlhost-kde-kirigami STATIC)
qt_add_qml_module(qmlhost-kde-kirigami
	URI org.kde.kirigami
	VERSION 2.0
	DEPENDENCIES QtQuick
	SOURCES kirigamiicon.hpp kirigamiicon.cpp
	QML_FILES Units.qml Theme.qml
)
target_compile_definitions(qmlhost-kde-kirigami PRIVATE UNICODE _UNICODE NOMINMAX WIN32_LEAN_AND_MEAN)
target_link_libraries(qmlhost-kde-kirigami PRIVATE Qt::Quick Qt::Qml ole32 shell32 gdi32)
target_link_libraries(quickshell PRIVATE qmlhost-kde-kirigamiplugin)

set_source_files_properties(syntaxhighlighting/Repository.qml PROPERTIES QT_QML_SINGLETON_TYPE TRUE)
qt_add_library(qmlhost-kde-syntax STATIC)
qt_add_qml_module(qmlhost-kde-syntax
	URI org.kde.syntaxhighlighting
	VERSION 1.0
	DEPENDENCIES QtQuick
	RESOURCE_PREFIX /qt/qml
	QML_FILES syntaxhighlighting/SyntaxHighlighter.qml syntaxhighlighting/Repository.qml
)
target_link_libraries(qmlhost-kde-syntax PRIVATE Qt::Quick Qt::Qml)
target_link_libraries(quickshell PRIVATE qmlhost-kde-syntaxplugin)
