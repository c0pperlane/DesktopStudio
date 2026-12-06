# Google material-color-utilities, C++ port (Apache-2.0, see LICENSE and PATCHES.md).
# Used by src/commands/material*.cpp (caelestia's dynamic scheme generation).
file(GLOB_RECURSE QMLHOST_MCU_SOURCES CONFIGURE_DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/cpp/*.cc)
list(FILTER QMLHOST_MCU_SOURCES EXCLUDE REGEX "_test\\.cc$")

add_library(qmlhost-mcu STATIC ${QMLHOST_MCU_SOURCES})
target_include_directories(qmlhost-mcu PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
target_compile_features(qmlhost-mcu PUBLIC cxx_std_20)
set_target_properties(qmlhost-mcu PROPERTIES AUTOMOC OFF AUTOUIC OFF AUTORCC OFF POSITION_INDEPENDENT_CODE ON)
if (MSVC)
	target_compile_options(qmlhost-mcu PRIVATE /utf-8 /W0 /bigobj)
	target_compile_definitions(qmlhost-mcu PRIVATE _USE_MATH_DEFINES NOMINMAX _CRT_SECURE_NO_WARNINGS)
endif()
