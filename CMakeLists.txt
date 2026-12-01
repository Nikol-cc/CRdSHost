cmake_minimum_required(VERSION 3.16)
project(CRdSHost VERSION 0.1.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_AUTOMOC ON)

# 单元测试开关：同时控制本工程 tests/ 和 crds/ 子工程的核心测试
option(CRDS_BUILD_TESTS "构建单元测试（Qt Test 用例与 crds 核心测试）" ON)

# 优先 Qt6，没有则用 Qt5（需 5.15+）
find_package(QT NAMES Qt6 Qt5 REQUIRED COMPONENTS Core Widgets Network)
find_package(Qt${QT_VERSION_MAJOR} REQUIRED COMPONENTS Core Widgets Network)

# 统一的警告与编码选项。源码是 UTF-8，含中文字符串；头文件里也有中文字面量，
# 所以 /utf-8 对库的使用方同样需要（PUBLIC），/W4 只管本目标（PRIVATE）。
function(crds_host_warnings target)
    if(MSVC)
        target_compile_options(${target} PUBLIC /utf-8)
        target_compile_options(${target} PRIVATE /W4)
    else()
        target_compile_options(${target} PRIVATE -Wall -Wextra)
    endif()
endfunction()

# ---- host_core：数据类型、曲线缓存、录制、协议解析（只依赖 QtCore，可单独测试） ----
# 注：crds/ 子工程已占用 crds_core 这个目标名（CRDS 算法核心），这里用 host_core 区分。
add_library(host_core STATIC
    src/core/Types.h
    src/core/DataStore.h
    src/core/DataStore.cpp
    src/core/Recorder.h
    src/core/Recorder.cpp
    src/protocol/IProtocol.h
    src/protocol/Crc16.h
    src/protocol/PlaceholderProtocol.h
    src/protocol/PlaceholderProtocol.cpp
)
target_include_directories(host_core PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/src)
target_link_libraries(host_core PUBLIC Qt${QT_VERSION_MAJOR}::Core)
crds_host_warnings(host_core)

# ---- host_link：TCP/UDP 通信（依赖 QtNetwork，单独成库，core 测试不用拉网络模块） ----
add_library(host_link STATIC
    src/link/DeviceLink.h
    src/link/DeviceLink.cpp
)
target_link_libraries(host_link PUBLIC host_core Qt${QT_VERSION_MAJOR}::Network)
crds_host_warnings(host_link)

# ---- 主程序 ----
add_executable(CRdSHost
    src/main.cpp
    src/ui/MainWindow.h
    src/ui/MainWindow.cpp
    src/ui/PlotWidget.h
    src/ui/PlotWidget.cpp
    src/ui/LogModel.h
    src/ui/LogModel.cpp
)
target_link_libraries(CRdSHost PRIVATE
    host_link
    Qt${QT_VERSION_MAJOR}::Widgets)
crds_host_warnings(CRdSHost)

if(WIN32)
    set_target_properties(CRdSHost PROPERTIES WIN32_EXECUTABLE ON)
endif()

enable_testing()

# 本工程的 Qt Test 单元测试（tests/），ctest 运行
if(CRDS_BUILD_TESTS)
    add_subdirectory(tests)
endif()

# CRDS 仿真闭环（方案 docs/design/003-sim-loop.md）：算法核心、工作台程序和核心测试
add_subdirectory(crds)
