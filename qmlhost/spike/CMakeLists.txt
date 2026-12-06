cmake_minimum_required(VERSION 3.21)
project(QmlHostSpike LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

find_package(Qt6 6.10 REQUIRED COMPONENTS Core Gui GuiPrivate Qml Quick)
qt_standard_project_setup()

qt_add_executable(QmlHostSpike main.cpp)
target_link_libraries(QmlHostSpike PRIVATE Qt6::Core Qt6::Gui Qt6::Qml Qt6::Quick Qt6::GuiPrivate user32 gdi32 shell32 dwmapi)
target_compile_definitions(QmlHostSpike PRIVATE UNICODE _UNICODE NOMINMAX WIN32_LEAN_AND_MEAN
    SPIKE_QML_DIR="${CMAKE_CURRENT_SOURCE_DIR}/qml")
# Console subsystem on purpose: the spike is a CLI harness.
