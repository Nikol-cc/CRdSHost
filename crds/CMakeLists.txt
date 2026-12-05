# CRDS 仿真闭环（方案 003）
# 顶层 CMakeLists.txt 里加一行：add_subdirectory(crds)
cmake_minimum_required(VERSION 3.16)
project(CrdsS1 LANGUAGES CXX)

option(CRDS_BUILD_UI "构建 Qt 界面（关闭后只编译算法核心和测试）" ON)
option(CRDS_BUILD_TESTS "构建核心测试" ON)

if(NOT CMAKE_CXX_STANDARD)
    set(CMAKE_CXX_STANDARD 17)
    set(CMAKE_CXX_STANDARD_REQUIRED ON)
endif()

find_package(Threads REQUIRED)

# ---- 纯 C++ 核心：采集抽象 / 仿真 / NI-DAQmx / 预处理 / 算法 / 引擎 / TXT 与 TDMS 存储 ----
add_library(crds_core STATIC
    src/acq/AcqTypes.cpp      src/acq/AcqTypes.h
    src/acq/IDigitizer.h
    src/acq/SimModel.cpp      src/acq/SimModel.h
    src/acq/SimDigitizer.cpp  src/acq/SimDigitizer.h
    src/acq/DaqmxApi.cpp      src/acq/DaqmxApi.h
    src/acq/DaqmxDigitizer.cpp src/acq/DaqmxDigitizer.h
    src/acq/DigitizerFactory.cpp src/acq/DigitizerFactory.h
    src/dsp/Dsp.cpp           src/dsp/Dsp.h
    src/algo/ExpFit.cpp       src/algo/ExpFit.h
    src/algo/Analysis.h
    src/algo/Voigt.cpp        src/algo/Voigt.h
    src/algo/Json.cpp         src/algo/Json.h
    src/algo/GasLibrary.cpp   src/algo/GasLibrary.h
    src/engine/Results.cpp    src/engine/Results.h
    src/engine/CrdsEngine.cpp src/engine/CrdsEngine.h
    src/engine/Tdms.cpp       src/engine/Tdms.h
    # 录制时写原始波形 TDMS（S2.4b）
    src/engine/RawTdms.cpp    src/engine/RawTdms.h
    src/engine/Xlsx.cpp       src/engine/Xlsx.h
    # 外部辅助设备：辅助传感器、激光扫描（S2.9a）
    src/acq/AuxDevices.cpp    src/acq/AuxDevices.h
    # 6363 AO 激光扫描电压、DO 出光开关（S2.9b-1）
    src/acq/DaqmxLaserControl.cpp src/acq/DaqmxLaserControl.h
    # 离线批量分析：TDMS / TXT 导入、批量拟合、筛选统计、导出（S2.7a）
    src/engine/BatchAnalysis.cpp src/engine/BatchAnalysis.h
    # 离线批量分析界面支撑：选文件夹收集文件、列表去重、后台线程运行（S2.7b）
    src/engine/BatchRunner.cpp src/engine/BatchRunner.h
    # 报警判定、定时备份（S2.8b-1）
    src/engine/Alarms.cpp     src/engine/Alarms.h
    src/engine/Backup.cpp     src/engine/Backup.h
    # 报警接入：引擎输出 → 报警判定、浓度来源、状态文字（S2.8b-2a）
    src/engine/AlarmFeed.cpp  src/engine/AlarmFeed.h
)
target_include_directories(crds_core PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/src)
# CMAKE_DL_LIBS：Linux 上 dlopen 所需的 libdl（Windows 为空）
target_link_libraries(crds_core PUBLIC Threads::Threads ${CMAKE_DL_LIBS})
if(MSVC)
    target_compile_options(crds_core PRIVATE /W4 /utf-8)
else()
    target_compile_options(crds_core PRIVATE -Wall -Wextra -Wpedantic)
endif()

if(CRDS_BUILD_TESTS)
    enable_testing()
    add_executable(crds_core_tests tests/core_tests.cpp)
    target_link_libraries(crds_core_tests PRIVATE crds_core)
    if(MSVC)
        target_compile_options(crds_core_tests PRIVATE /utf-8)
    endif()
    add_test(NAME crds_core_tests COMMAND crds_core_tests)

    # NI-DAQmx 采集卡（样机 PCIe-6363）：假驱动函数表，无需真卡
    add_executable(crds_daqmx_tests tests/daqmx_tests.cpp)
    target_link_libraries(crds_daqmx_tests PRIVATE crds_core)
    if(MSVC)
        target_compile_options(crds_daqmx_tests PRIVATE /utf-8)
    endif()
    add_test(NAME crds_daqmx_tests COMMAND crds_daqmx_tests)

    # 采集卡工厂（S2.3）：类型切换、按序列号选卡、驱动缺失、驱动函数表共享所有权
    add_executable(crds_factory_tests tests/factory_tests.cpp)
    target_link_libraries(crds_factory_tests PRIVATE crds_core)
    if(MSVC)
        target_compile_options(crds_factory_tests PRIVATE /utf-8)
    endif()
    add_test(NAME crds_factory_tests COMMAND crds_factory_tests)

    # 与 FPGA 前期仿真参考向量交叉验证拟合与反演（参考向量存在时才加入）
    get_filename_component(CRDS_FPGA_VECTORS "${CMAKE_CURRENT_SOURCE_DIR}/../firmware/reference/vectors" ABSOLUTE)
    if(EXISTS "${CRDS_FPGA_VECTORS}/samples_q20.mem" AND EXISTS "${CRDS_FPGA_VECTORS}/trace_results.csv")
        add_executable(crds_fpga_ref_tests tests/fpga_ref_tests.cpp)
        target_link_libraries(crds_fpga_ref_tests PRIVATE crds_core)
        target_compile_definitions(crds_fpga_ref_tests PRIVATE CRDS_FPGA_VECTORS_DIR="${CRDS_FPGA_VECTORS}")
        if(MSVC)
            target_compile_options(crds_fpga_ref_tests PRIVATE /utf-8)
        endif()
        add_test(NAME crds_fpga_ref_tests COMMAND crds_fpga_ref_tests)
    endif()

    # TDMS 写入 / 读取（S2.4a）：手工拼字节对照、往返、截断、坏文件
    add_executable(crds_tdms_tests tests/tdms_tests.cpp)
    target_link_libraries(crds_tdms_tests PRIVATE crds_core)
    if(MSVC)
        target_compile_options(crds_tdms_tests PRIVATE /utf-8)
    endif()
    add_test(NAME crds_tdms_tests COMMAND crds_tdms_tests)

    # TDMS 读写器的 UTF-8 路径：中文目录 / 文件名的读写、错误信息、批量分析导入（#50，回归价值在 Windows）
    add_executable(crds_tdms_path_tests tests/tdms_path_tests.cpp)
    target_link_libraries(crds_tdms_path_tests PRIVATE crds_core)
    if(MSVC)
        target_compile_options(crds_tdms_path_tests PRIVATE /utf-8)
    endif()
    add_test(NAME crds_tdms_path_tests COMMAND crds_tdms_path_tests)

    # 录制原始波形 TDMS：两种模式、批量分析读回、分卷、不覆盖、写入失败只停 TDMS、只读（S2.4b）
    add_executable(crds_rawtdms_tests tests/rawtdms_tests.cpp)
    target_link_libraries(crds_rawtdms_tests PRIVATE crds_core)
    if(MSVC)
        target_compile_options(crds_rawtdms_tests PRIVATE /utf-8)
    endif()
    add_test(NAME crds_rawtdms_tests COMMAND crds_rawtdms_tests)

    # Voigt 线型与拟合、谱线拼接、积分面积浓度（S2.5a）
    add_executable(crds_voigt_tests tests/voigt_tests.cpp)
    target_link_libraries(crds_voigt_tests PRIVATE crds_core)
    if(MSVC)
        target_compile_options(crds_voigt_tests PRIVATE /utf-8)
    endif()
    add_test(NAME crds_voigt_tests COMMAND crds_voigt_tests)

    # 气体标定库：JSON 读写、线强温度修正、谱线参数、端到端浓度（S2.5b-1）
    add_executable(crds_gas_tests tests/gas_tests.cpp)
    target_link_libraries(crds_gas_tests PRIVATE crds_core)
    target_compile_definitions(crds_gas_tests PRIVATE
        CRDS_GAS_EXAMPLE="${CMAKE_CURRENT_SOURCE_DIR}/data/gas_library.example.json")
    if(MSVC)
        target_compile_options(crds_gas_tests PRIVATE /utf-8)
    endif()
    add_test(NAME crds_gas_tests COMMAND crds_gas_tests)

    # Excel（.xlsx）写入：列名、CRC、XML 转义、ZIP 结构（独立解析器核对）、上限与错误（S2.8a）
    add_executable(crds_xlsx_tests tests/xlsx_tests.cpp)
    target_link_libraries(crds_xlsx_tests PRIVATE crds_core)
    if(MSVC)
        target_compile_options(crds_xlsx_tests PRIVATE /utf-8)
    endif()
    add_test(NAME crds_xlsx_tests COMMAND crds_xlsx_tests)

    # 外部辅助设备：通道校验、仿真读数与故障、元数据、激光扫描（S2.9a）
    add_executable(crds_aux_tests tests/aux_tests.cpp)
    target_link_libraries(crds_aux_tests PRIVATE crds_core)
    if(MSVC)
        target_compile_options(crds_aux_tests PRIVATE /utf-8)
    endif()
    add_test(NAME crds_aux_tests COMMAND crds_aux_tests)

    # NI-DAQmx 激光控制：AO 扫描电压、DO 出光开关、出错处理、扫描（S2.9b-1，假驱动）
    add_executable(crds_daqmx_laser_tests tests/daqmx_laser_tests.cpp)
    target_link_libraries(crds_daqmx_laser_tests PRIVATE crds_core)
    if(MSVC)
        target_compile_options(crds_daqmx_laser_tests PRIVATE /utf-8)
    endif()
    add_test(NAME crds_daqmx_laser_tests COMMAND crds_daqmx_laser_tests)

    # 离线批量分析：TDMS / TXT 导入、批量拟合、筛选统计、取消、坏文件、导出 Excel（S2.7a）
    add_executable(crds_batch_tests tests/batch_tests.cpp)
    target_link_libraries(crds_batch_tests PRIVATE crds_core)
    if(MSVC)
        target_compile_options(crds_batch_tests PRIVATE /utf-8)
    endif()
    add_test(NAME crds_batch_tests COMMAND crds_batch_tests)

    # 离线批量分析界面支撑：收集文件、去重、总进度、后台运行 / 取消 / 析构（S2.7b）
    add_executable(crds_batchrunner_tests tests/batchrunner_tests.cpp)
    target_link_libraries(crds_batchrunner_tests PRIVATE crds_core)
    if(MSVC)
        target_compile_options(crds_batchrunner_tests PRIVATE /utf-8)
    endif()
    add_test(NAME crds_batchrunner_tests COMMAND crds_batchrunner_tests)

    # 报警判定：浓度超限、光路失锁、采集中断、确认、复位、时钟回拨（S2.8b-1）
    add_executable(crds_alarm_tests tests/alarm_tests.cpp)
    target_link_libraries(crds_alarm_tests PRIVATE crds_core)
    if(MSVC)
        target_compile_options(crds_alarm_tests PRIVATE /utf-8)
    endif()
    add_test(NAME crds_alarm_tests COMMAND crds_alarm_tests)

    # 报警接入：接收计数、拟合质量、浓度来源、τ0 未标定、故障弹窗去重、状态文字（S2.8b-2a）
    add_executable(crds_alarmfeed_tests tests/alarmfeed_tests.cpp)
    target_link_libraries(crds_alarmfeed_tests PRIVATE crds_core)
    if(MSVC)
        target_compile_options(crds_alarmfeed_tests PRIVATE /utf-8)
    endif()
    add_test(NAME crds_alarmfeed_tests COMMAND crds_alarmfeed_tests)

    # 定时备份：增量镜像、只读属性、中文路径、目录互相包含时拒绝、定时器（S2.8b-1）
    add_executable(crds_backup_tests tests/backup_tests.cpp)
    target_link_libraries(crds_backup_tests PRIVATE crds_core)
    if(MSVC)
        target_compile_options(crds_backup_tests PRIVATE /utf-8)
    endif()
    add_test(NAME crds_backup_tests COMMAND crds_backup_tests)
endif()

# ---- Qt 界面 ----
if(CRDS_BUILD_UI)
    set(CMAKE_AUTOMOC ON)
    find_package(QT NAMES Qt6 Qt5 REQUIRED COMPONENTS Widgets)
    find_package(Qt${QT_VERSION_MAJOR} REQUIRED COMPONENTS Widgets)

    add_library(crds_ui STATIC
        src/ui/FramePlotWidget.cpp src/ui/FramePlotWidget.h
        src/ui/CrdsEngineQt.cpp    src/ui/CrdsEngineQt.h
        src/ui/ParamPage.cpp       src/ui/ParamPage.h
        src/ui/ScopePage.cpp       src/ui/ScopePage.h
        src/ui/AnalysisPage.cpp    src/ui/AnalysisPage.h
        src/ui/BatchPage.cpp       src/ui/BatchPage.h
        src/ui/CrdsWorkbench.cpp   src/ui/CrdsWorkbench.h
    )
    target_link_libraries(crds_ui PUBLIC crds_core Qt${QT_VERSION_MAJOR}::Widgets)
    target_include_directories(crds_ui PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/src)
    if(MSVC)
        target_compile_options(crds_ui PRIVATE /W4 /utf-8)
    else()
        target_compile_options(crds_ui PRIVATE -Wall -Wextra)
    endif()

    # 独立可运行的工作台程序，不依赖现有 MainWindow
    add_executable(CRdSWorkbench WIN32 src/ui/workbench_main.cpp)
    target_link_libraries(CRdSWorkbench PRIVATE crds_ui)
    if(MSVC)
        target_compile_options(CRdSWorkbench PRIVATE /utf-8)
    endif()
endif()

# 导出一帧仿真数据和一条吸收谱为 CSV，离线核对算法（不需要 Qt）
if(CRDS_BUILD_TESTS)
    add_executable(crds_dump_example tools/dump_example.cpp)
    target_link_libraries(crds_dump_example PRIVATE crds_core)
    if(MSVC)
        target_compile_options(crds_dump_example PRIVATE /utf-8)
    endif()

    # 写一个 TDMS 示例文件，配合 tools/tdms_check.py 与 npTDMS 核对互通（docs/tdms.md 第 4 节）
    add_executable(crds_tdms_example tools/tdms_example.cpp)
    target_link_libraries(crds_tdms_example PRIVATE crds_core)
    if(MSVC)
        target_compile_options(crds_tdms_example PRIVATE /utf-8)
    endif()
endif()
