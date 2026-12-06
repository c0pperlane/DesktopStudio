# M3Shapes (soramanew/m3shapes @ 32ad9ce3, Apache-2.0): Material 3 expressive shapes used by
# caelestia-shell (MaterialShape). Vendored in third_party/m3shapes (see its PATCHES.md) and
# built as a static QML module linked into QmlHostCore. Shaders get HLSL/GLSL/MSL (Qt default).
set(M3 ${QMLHOST_SOURCE_DIR}/third_party/m3shapes)

add_library(m3shapes-lib STATIC
	${M3}/src/core/Cubic.cpp ${M3}/src/core/Feature.cpp ${M3}/src/core/RoundedPolygon.cpp
	${M3}/src/morph/FloatMapping.cpp ${M3}/src/morph/PolygonMeasure.cpp
	${M3}/src/morph/FeatureMapping.cpp ${M3}/src/morph/Morph.cpp
	${M3}/src/shapes/Shapes.cpp ${M3}/src/shapes/MaterialShapes.cpp
)
target_include_directories(m3shapes-lib PUBLIC ${M3}/src)
target_link_libraries(m3shapes-lib PUBLIC Qt::Core Qt::Gui)
set_target_properties(m3shapes-lib PROPERTIES AUTOMOC OFF)
if (MSVC)
	target_compile_definitions(m3shapes-lib PUBLIC _USE_MATH_DEFINES)
endif()

qt_add_library(qmlhost-m3shapes STATIC)
qt_add_qml_module(qmlhost-m3shapes
	URI M3Shapes
	VERSION 1.0
	SOURCES
		${M3}/src/qml/MaterialShapeItem.hpp ${M3}/src/qml/MaterialShapeItem.cpp
		${M3}/src/qml/SmoothShapeMaterial.hpp ${M3}/src/qml/SmoothShapeMaterial.cpp
)
qt_add_shaders(qmlhost-m3shapes "m3shapes_shaders"
	PREFIX "/m3shapes"
	BASE "${M3}/src"
	FILES ${M3}/src/shaders/smoothshape.vert ${M3}/src/shaders/smoothshape.frag
)
target_include_directories(qmlhost-m3shapes PRIVATE ${M3}/src ${M3}/src/qml)
target_link_libraries(qmlhost-m3shapes PRIVATE Qt::Quick Qt::Qml m3shapes-lib)
target_link_libraries(quickshell PRIVATE qmlhost-m3shapesplugin)
