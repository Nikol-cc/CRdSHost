// 仿真采集卡：在独立线程里按重复频率生成衰荡波形
#pragma once

#include "IDigitizer.h"
#include "SimModel.h"

#include <atomic>
#include <mutex>
#include <thread>

namespace crds {

class SimDigitizer : public IDigitizer {
public:
    SimDigitizer();
    ~SimDigitizer() override;

    std::string model() const override { return "CRDS-SIM (仿真采集卡)"; }
    bool open(const std::string &serial, std::string *err) override;
    void close() override;
    std::vector<SelfTestItem> selfTest(const AcqConfig &cfg) override;
    bool configure(const AcqConfig &cfg, std::string *err) override;
    bool start() override;
    void stop() override;
    bool running() const override { return m_running.load(); }

    // 运行中可随时修改，下一条波形生效（线程安全）
    // 返回本次设置对应的参数版本号；之后生成的波形 Record::configVersion 都不小于它
    uint64_t setSimParams(const SimParams &p);
    SimParams simParams() const;

    // 仿真真值（用于界面对照和测试）
    double trueTauNow() const { return m_trueTau.load(); }
    double trueConcentrationNow() const { return m_trueConc.load(); }

private:
    void run();

    mutable std::mutex m_mutex;
    SimParams m_params;
    bool m_paramsDirty = true;
    uint64_t m_paramsVersion = 0;
    AcqConfig m_cfg;
    bool m_opened = false;
    std::atomic<bool> m_running{false};
    std::atomic<bool> m_stop{false};
    std::thread m_thread;
    std::atomic<double> m_trueTau{0.0};
    std::atomic<double> m_trueConc{0.0};
};

} // namespace crds
