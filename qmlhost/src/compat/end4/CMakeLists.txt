# end_4 dots-hyprland (ii / waffle) compat overlay + vendored `rounded-polygon-qmljs` submodule
# (Apache-2.0, populated when a GitHub ZIP download has an empty `modules/common/widgets/shapes`).
qt_add_resources(quickshell "end4_overlay"
	PREFIX "/qmlhost/overlays"
	BASE ${CMAKE_CURRENT_SOURCE_DIR}
	FILES ${CMAKE_CURRENT_SOURCE_DIR}/end4-ii.json
)

set(_end4_shapes_dir ${QMLHOST_SOURCE_DIR}/third_party/rounded-polygon-qmljs)
qt_add_resources(quickshell "end4_vendor_shapes"
	PREFIX "/qmlhost/vendor/end4-shapes"
	BASE ${_end4_shapes_dir}
	FILES
		${_end4_shapes_dir}/LICENSE
		${_end4_shapes_dir}/ShapeCanvas.qml
		${_end4_shapes_dir}/material-shapes.js
		${_end4_shapes_dir}/geometry/offset.js
		${_end4_shapes_dir}/graphics/matrix.js
		${_end4_shapes_dir}/shapes/corner-rounding.js
		${_end4_shapes_dir}/shapes/cubic.js
		${_end4_shapes_dir}/shapes/feature-mapping.js
		${_end4_shapes_dir}/shapes/feature.js
		${_end4_shapes_dir}/shapes/float-mapping.js
		${_end4_shapes_dir}/shapes/morph.js
		${_end4_shapes_dir}/shapes/point.js
		${_end4_shapes_dir}/shapes/polygon-measure.js
		${_end4_shapes_dir}/shapes/rounded-corner.js
		${_end4_shapes_dir}/shapes/rounded-polygon.js
		${_end4_shapes_dir}/shapes/utils.js
)
