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

// 空腔 τ0 所属采集卡的标识，随 τ0 一起保存：仿真卡为 "sim"；NI 卡为 "daqmx:<序列号>"，
// 序列号去掉 0x 前缀、前导零和首尾空格并转大写（"0x1a2b" 与 "1A2B" 是同一张卡）。
// 通道、TTL 开关等配置不影响标识。
// 按“选择”算：NI 卡序列号为空（第一张卡）时，打开前不知道会是哪张卡，返回空字符串（身份不明）
std::string calibrationKey(const DigitizerChoice &choice);
// 按已打开的采集卡算标识（推荐）：仿真卡 "sim"；NI 卡用打开后驱动读回的实际序列号，
// 与 calibrationKey(显式序列号的选择) 格式一致。空指针、未知类型、读不到序列号（为 0）时返回空字符串。
// 序列号留空时实际打开的是“当前枚举到的第一张卡”，换了设备后实际卡会变，所以标定值必须按实际卡绑定
std::string calibrationKeyOf(const IDigitizer *digitizer);
// 参数页保存的 τ0 能否用于当前采集卡：τ0 > 0，且标定时的采集卡标识非空并与当前一致。
// 标识为空（旧版本保存、来源不明、当前卡身份不明）一律视为不可用
bool tau0AppliesTo(double tau0_us, const std::string &calibratedKey, const std::string &currentKey);

class DigitizerFactory {
public:
    DigitizerFactory();
    ~DigitizerFactory();
    DigitizerFactory(const DigitizerFactory &) = delete;
    DigitizerFactory &operator=(const DigitizerFactory &) = delete;

    // 测试用：以假函数表代替真驱动库；传空指针恢复加载真驱动库
    void setDaqmxApiForTest(std::shared_ptr<const daqmx::Api> api);

    // 枚举 NI-DAQmx 设备；驱动库加载失败或枚举失败时返回空并写 err。
    // 只在选了 NI 卡时调用；仿真卡不需要也不应触发 NI 驱动
    std::vector<DaqmxDigitizer::DeviceInfo> listDaqmxDevices(const std::string &library, std::string *err);

    // 创建并打开采集卡（NI 卡按序列号选卡）。失败返回空指针，err 写明原因
    std::unique_ptr<IDigitizer> create(const DigitizerChoice &choice, std::string *err);

private:
    std::shared_ptr<const daqmx::Api> daqmxApi(const std::string &library, std::string *err);
    // 调用 DAQmx 出错时附在错误信息后的诊断：实际加载的驱动库文件（未加载时为空）
    std::string driverNote() const;

    std::shared_ptr<const daqmx::Api> m_testApi;
    std::shared_ptr<daqmx::Library> m_lib;
    std::string m_libRequested;  // 加载 m_lib 时请求的路径（空 = 默认）
};

} // namespace crds
