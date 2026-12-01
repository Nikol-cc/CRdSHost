// NI-DAQmx 采集卡（样机：PCIe-6363，方案 004 第 0.1 节）
// 衰荡信号接 ai0；TTL 接 PFI0 作为数字边沿开始触发（可重触发），每个 TTL 边沿采一条 recordLength 点的衰荡。
// 可选同时采 TTL 波形（ai1），此时两路共享 6363 的多路复用 ADC，每路最高 0.5 MS/s。
// 纯 C++17，不依赖 Qt；驱动函数通过 daqmx::Api 函数表调用，测试里可换成假实现。
#pragma once

#include "DaqmxApi.h"
#include "IDigitizer.h"

#include <atomic>
#include <mutex>
#include <thread>

namespace crds {

struct DaqmxOptions {
    std::string signalChannel = "ai0";    // 衰荡信号
    bool acquireTtl = false;              // 是否同时采 TTL 波形
    std::string ttlChannel = "ai1";
    std::string triggerSource = "PFI0";  // TTL 数字触发输入
    daqmx::int32 terminalConfig = daqmx::Val_RSE;
    double rangeV = 10.0;                 // 输入量程 ±rangeV
    double readTimeoutS = 1.0;            // 单条记录等待时间
    int triggerLostAfterTimeouts = 3;     // 连续超时多少次判为触发丢失
    // 6363：单通道最快 2 MS/s，多通道合计最快 1 MS/s
    double maxSingleChannelRate = 2e6;
    double maxAggregateRate = 1e6;
};

class DaqmxDigitizer : public IDigitizer {
public:
    // api 由调用方持有（daqmx::Library 或测试假实现），生命周期须长于本对象
    explicit DaqmxDigitizer(const daqmx::Api *api, DaqmxOptions opt = {});
    ~DaqmxDigitizer() override;

    std::string model() const override;
    bool open(const std::string &serial, std::string *err) override;
    void close() override;
    std::vector<SelfTestItem> selfTest(const AcqConfig &cfg) override;
    bool configure(const AcqConfig &cfg, std::string *err) override;
    bool start() override;
    void stop() override;
    bool running() const override { return m_running.load(); }

    // 设备信息（open 之后有效）
    std::string deviceName() const { return m_device; }
    std::string productType() const { return m_product; }
    uint32_t serialNumber() const { return m_serial; }
    // 驱动读回的实际采样率（configure 之后有效）；与设定值可能不同
    double actualSampleRate() const { return m_actualRate; }
    // 当前配置下允许的最高采样率
    double maxSampleRate() const;

    struct DeviceInfo {
        std::string name;     // 例如 "Dev1"
        std::string product;  // 例如 "PCIe-6363"
        uint32_t serial = 0;
    };
    static std::vector<DeviceInfo> listDevices(const daqmx::Api &api, std::string *err);

private:
    bool check(daqmx::int32 code, const char *what, std::string *err) const;
    bool createTask(const AcqConfig &cfg, std::string *err);
    void clearTask();
    void run();

    const daqmx::Api *m_api;
    DaqmxOptions m_opt;
    std::string m_device;
    std::string m_product;
    uint32_t m_serial = 0;
    bool m_opened = false;

    AcqConfig m_cfg;
    bool m_configured = false;
    daqmx::TaskHandle m_task = nullptr;
    double m_actualRate = 0.0;

    std::atomic<bool> m_running{false};
    std::atomic<bool> m_stop{false};
    std::thread m_thread;
    uint64_t m_seq = 0;
};

} // namespace crds
