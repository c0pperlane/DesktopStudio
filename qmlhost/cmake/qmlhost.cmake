# Helpers for QmlHost's own QML modules (src/modules/*).
#
# qmlhost_qml_module(<target> URI <uri>
#     [QML_FILES a.qml ...] [SINGLETONS S.qml ...] [SOURCES x.cpp x.hpp ...] [DEPENDS <targets>])
#
# Builds a static QML module and links its plugin into the QmlHostCore executable (target
# `quickshell`), so `import <uri>` resolves with no plugin DLL. qmldir and .qmltypes land in
# ${QT_QML_OUTPUT_DIRECTORY}/<uri path>/ and are staged into out\qt\qml for qmlls.
function(qmlhost_qml_module target)
	cmake_parse_arguments(PARSE_ARGV 1 arg "" "URI" "QML_FILES;SINGLETONS;SOURCES;DEPENDS")

	foreach(file IN LISTS arg_SINGLETONS)
		set_source_files_properties(${file} PROPERTIES QT_QML_SINGLETON_TYPE TRUE)
	endforeach()

	qt_add_library(${target} STATIC ${arg_SOURCES})

	set(qml_files ${arg_QML_FILES} ${arg_SINGLETONS})
	set(extra_args)
	if (qml_files)
		list(APPEND extra_args QML_FILES ${qml_files})
	endif()

	qt_add_qml_module(${target}
		URI ${arg_URI}
		VERSION 0.1
		DEPENDENCIES QtQuick
		IMPORTS DesktopStudio.QmlHost
		${extra_args}
	)

	target_include_directories(${target} PRIVATE ${QMLHOST_SOURCE_DIR}/src)
	target_link_libraries(${target} PRIVATE Qt::Quick Qt::Qml ${arg_DEPENDS})
	target_link_libraries(quickshell PRIVATE ${target}plugin)
endfunction()
