// NI-DAQmx 激光控制（样机 PCIe-6363，S2.9b-1）：AO 输出激光扫描电压（规格书 3.9-3），DO 一根线控制出光（3.9-2）。
// 实现 ILaserControl（AuxDevices.h），可直接交给 LaserScanner 做波长扫描。说明见 docs/aux-devices.md 第 3 节。
// 纯 C++17，不依赖 Qt；驱动函数通过 daqmx::Api 函数表调用，测试里可换成假实现。
// 不加锁：由调用方保证同一时间只有一个线程使用（S2.9c 接入时由扫描定时器所在线程独占）。
#pragma once

#include "AuxDevices.h"
#include "DaqmxApi.h"

#include <string>

namespace crds {

// 6363 AO 的硬件输出范围 ±10 V
constexpr double kDaqmxAoLimitV = 10.0;

struct DaqmxLaserOptions {
    std::string device = "Dev1";       // NI MAX 里的设备名
    std::string aoChannel = "ao0";     // 扫描电压输出通道
    double minVoltage = -10.0;         // 允许输出的范围，必须在 ±10 V 以内；可按激光驱动器的输入范围收窄
    double maxVoltage = 10.0;
    // 出光控制线，必须是单根物理线，格式 "portN/lineM"，例如 "port0/line0"；
    // 不支持范围（line0:1）、列表（逗号）或整个端口。为空表示不由本卡控制出光，setEmission 返回 false
    std::string emissionLine;
    bool emissionActiveHigh = true;    // true：高电平出光；false：低电平出光
    double writeTimeoutS = 1.0;        // 单次写入超时
};

class DaqmxLaserControl : public ILaserControl {
public:
    // api 由调用方持有（daqmx::Library 或测试假实现），生命周期须长于本对象
    explicit DaqmxLaserControl(const daqmx::Api *api, DaqmxLaserOptions opt = {});
    ~DaqmxLaserControl() override;
    DaqmxLaserControl(const DaqmxLaserControl &) = delete;
    DaqmxLaserControl &operator=(const DaqmxLaserControl &) = delete;

    std::string model() const override;
    // 建 AO 按需输出任务；配置了出光控制线时另建 DO 任务并先输出“关断”（安全状态）。
    // 打开时不改变 AO 输出，voltage() 在第一次成功输出前为 NaN
    bool open(std::string *err) override;
    // 先关断出光（尽力而为），再清除任务
    void close() override;
    bool isOpen() const override { return m_open; }
    double minVoltage() const override { return m_opt.minVoltage; }
    double maxVoltage() const override { return m_opt.maxVoltage; }
    bool setVoltage(double volts, std::string *err) override;
    double voltage() const override { return m_voltage; }
    bool setEmission(bool on, std::string *err) override;
    bool emission() const override { return m_emission; }

    const DaqmxLaserOptions &options() const { return m_opt; }
    std::string aoPhysicalChannel() const;  // 例如 "Dev1/ao0"
    std::string doPhysicalLine() const;     // 例如 "Dev1/port0/line0"；未配置时为空

    // 校验选项；不合法时返回 false，err 写明哪一项
    static bool validateOptions(const DaqmxLaserOptions &opt, std::string *err);
    // 是否为单根数字线 "portN/lineM"（N、M 为 1～3 位数字，port / line 不区分大小写，不允许空白）。
    // DO 写入每根线需要一个字节，本类每次只写一个字节，所以配置必须严格对应一根物理线
    static bool isSingleDigitalLine(const std::string &line);

private:
    bool check(daqmx::int32 code, const std::string &what, std::string *err) const;
    bool writeEmission(bool on, std::string *err);
    void clearTasks();

    const daqmx::Api *m_api;
    DaqmxLaserOptions m_opt;
    daqmx::TaskHandle m_aoTask = nullptr;
    daqmx::TaskHandle m_doTask = nullptr;
    bool m_open = false;
    bool m_emission = false;
    double m_voltage;
};

} // namespace crds
