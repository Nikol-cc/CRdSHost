// 采集卡工厂：按配置创建仿真卡或 NI 采集卡，界面上切换（方案 004 第 3 节、第 6 节 S2.3）
// NI-DAQmx 驱动库按需加载一次并共享；工厂创建的 NI 采集卡持有驱动库的共享所有权，
// 工厂先销毁也不会让函数表悬空。纯 C++17，不依赖 Qt。
#pragma once

#include "DaqmxDigitizer.h"
#include "IDigitizer.h"

#include <memory>
#include <string>
#include <vector>

namespace crds {

enum class DigitizerKind { Sim, Daqmx };

// 模板 / QSettings 里用的字符串键："sim"、"daqmx"
const char *digitizerKindKey(DigitizerKind kind);
// 未知或空字符串回落为仿真卡
DigitizerKind digitizerKindFromKey(const std::string &key);

struct DigitizerChoice {
    DigitizerKind kind = DigitizerKind::Sim;
    std::string serial;        // 空 = 第一张卡；NI MAX 显示的十六进制可加 0x 前缀
    DaqmxOptions daqmx;        // 仅 NI-DAQmx 使用
    std::string daqmxLibrary;  // 空 = 平台默认库名（nicaiu.dll / libnidaqmx.so）
};

// 两个选择是否会得到同一张采集卡、同样的通道配置（相同则不必重建）
bool sameDigitizerChoice(const DigitizerChoice &a, const DigitizerChoice &b);

class DigitizerFactory {
public:
    DigitizerFactory();
    ~DigitizerFactory();
    DigitizerFactory(const DigitizerFactory &) = delete;
    DigitizerFactory &operator=(const DigitizerFactory &) = delete;

    // 测试用：以假函数表代替真驱动库；传空指针恢复加载真驱动库
    void setDaqmxApiForTest(std::shared_ptr<const daqmx::Api> api);

    // 枚举 NI-DAQmx 设备；驱动库加载失败或枚举失败时返回空并写 err
    std::vector<DaqmxDigitizer::DeviceInfo> listDaqmxDevices(const std::string &library, std::string *err);

    // 创建并打开采集卡（NI 卡按序列号选卡）。失败返回空指针，err 写明原因
    std::unique_ptr<IDigitizer> create(const DigitizerChoice &choice, std::string *err);

private:
    std::shared_ptr<const daqmx::Api> daqmxApi(const std::string &library, std::string *err);

    std::shared_ptr<const daqmx::Api> m_testApi;
    std::shared_ptr<daqmx::Library> m_lib;
    std::string m_libRequested;  // 加载 m_lib 时请求的路径（空 = 默认）
};

} // namespace crds
