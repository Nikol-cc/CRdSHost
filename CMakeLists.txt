cmake_minimum_required(VERSION 3.16)
project(CRdSHost VERSION 0.1.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_AUTOMOC ON)

# 优先 Qt6，没有则用 Qt5（需 5.15+）
find_package(QT NAMES Qt6 Qt5 REQUIRED COMPONENTS Widgets Network)
find_package(Qt${QT_VERSION_MAJOR} REQUIRED COMPONENTS Widgets Network)

set(SOURCES
    src/main.cpp
    src/core/Types.h
    src/core/DataStore.h
    src/core/DataStore.cpp
    src/core/Recorder.h
    src/core/Recorder.cpp
    src/protocol/IProtocol.h
    src/protocol/Crc16.h
    src/protocol/PlaceholderProtocol.h
    src/protocol/PlaceholderProtocol.cpp
    src/link/DeviceLink.h
    src/link/DeviceLink.cpp
    src/ui/MainWindow.h
    src/ui/MainWindow.cpp
    src/ui/PlotWidget.h
    src/ui/PlotWidget.cpp
    src/ui/LogModel.h
    src/ui/LogModel.cpp
)

add_executable(CRdSHost ${SOURCES})
target_include_directories(CRdSHost PRIVATE src)
target_link_libraries(CRdSHost PRIVATE
    Qt${QT_VERSION_MAJOR}::Widgets
    Qt${QT_VERSION_MAJOR}::Network)

if(WIN32)
    set_target_properties(CRdSHost PROPERTIES WIN32_EXECUTABLE ON)
endif()
if(MSVC)
    # 源码是 UTF-8，含中文字符串
    target_compile_options(CRdSHost PRIVATE /utf-8 /W4)
else()
    target_compile_options(CRdSHost PRIVATE -Wall -Wextra)
endif()

# CRDS 仿真闭环（方案 docs/design/003-sim-loop.md）：算法核心、工作台程序和核心测试
enable_testing()
add_subdirectory(crds)
