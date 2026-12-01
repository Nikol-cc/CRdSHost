# 主程序的 Qt Test 单元测试。每个 tst_*.cpp 是一个独立的测试程序，由 ctest 运行。
# 用法：crds_host_add_test(名称 [额外链接库...])，默认只链接 host_core。
find_package(Qt${QT_VERSION_MAJOR} REQUIRED COMPONENTS Test)

function(crds_host_add_test name)
    add_executable(${name} ${name}.cpp)
    target_link_libraries(${name} PRIVATE host_core Qt${QT_VERSION_MAJOR}::Test ${ARGN})
    crds_host_warnings(${name})
    add_test(NAME ${name} COMMAND ${name})
endfunction()

crds_host_add_test(tst_crc16)
crds_host_add_test(tst_placeholderprotocol)
crds_host_add_test(tst_datastore)
crds_host_add_test(tst_devicelink host_link)
