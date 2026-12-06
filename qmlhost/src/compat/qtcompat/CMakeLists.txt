# Qt 6.11 QML surface on the Qt 6.10 deploy. Real shells (caelestia @77a7e1e) already use a few
# 6.11 additions; each polyfill module is imported alongside the Qt module that owns the type
# (qmlRegisterModuleImport in qtcompat.cpp), only when the deployed Qt is older than 6.11:
#   DesktopStudio.Compat.Qt611          -> QtQuick.Templates, QtQuick.Controls: DoubleSpinBox
# A type that already exists in the Qt module (e.g. RectangularShadow, which gained per-corner
# radii in 6.11) cannot be shadowed this way: the original always wins, even against a 6.11
# registration into the same URI. Those go through per-config compat overlays instead
# (src/compat/<shell>/overlay).
qt_add_library(qmlhost-qtcompat STATIC)
qt_add_qml_module(qmlhost-qtcompat
	URI DesktopStudio.Compat.Qt611
	VERSION 1.0
	DEPENDENCIES QtQuick QtQuick.Templates
	QML_FILES DoubleSpinBox.qml DoubleSpinBoxButton.qml
)
target_link_libraries(qmlhost-qtcompat PRIVATE Qt::Quick Qt::Qml)
target_link_libraries(quickshell PRIVATE qmlhost-qtcompatplugin)

add_library(qmlhost-qtcompat-init OBJECT qtcompat.cpp)
target_include_directories(qmlhost-qtcompat-init PRIVATE ${QMLHOST_SOURCE_DIR}/src ${QS_DIR}/src)
target_link_libraries(qmlhost-qtcompat-init PRIVATE Qt::Qml Qt::Quick)
target_link_libraries(quickshell PRIVATE qmlhost-qtcompat-init)
