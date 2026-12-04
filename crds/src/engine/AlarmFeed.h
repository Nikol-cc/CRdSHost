// 报警接入（S2.8b-2a）：把引擎的输出（统计里的接收计数、每次拟合、扫描周期浓度、故障）
// 换算成 alarm::Monitor 的输入，并给出界面要用的状态文字。纯 C++17，不依赖 Qt。
// 线程：不加锁，与 Monitor 一样由界面线程独占调用（CrdsEngineQt 的信号都在界面线程发出）。
#pragma once

#include "Alarms.h"

#include <cstdint>
#include <string>
#include <vector>

namespace crds {
namespace alarm {

// 浓度超限用哪一个浓度。数值与参数页下拉框的下标一致（存在模板里），不要改顺序
enum class ConcSource {
    Kalman = 0,  // 卡尔曼平滑后的浓度（缺省）：随机噪声不容易误报
    Raw = 1,     // 未平滑的浓度：反应快，噪声大时要配合“连续超限点数”
};

// 一次拟合里报警关心的字段（由 FitRow 填，界面层负责换算，核心库不依赖结果类型）
struct FitSample {
    bool valid = false;          // 通过 R² 筛选
    double snr = 0.0;
    bool fixedWavelength = true; // 固定波长（scanIndex < 0）；扫描模式的浓度按周期给出
    double conc_ppm = 0.0;
    double concKalman_ppm = 0.0;
};

class Feed {
public:
    // 配置不合法时不生效，返回 false 并写 err（Monitor::setConfig 的规则）；浓度来源同样不变
    bool setConfig(const Config &c, ConcSource src, int64_t nowMs, std::string *err = nullptr);
    ConcSource concSource() const { return m_src; }

    // 采集开始 / 停止（Monitor::setRunning）。开始时接收计数的基准清零：引擎开始采集时统计重新从 0 计
    void setRunning(bool running, int64_t nowMs);
    bool running() const { return m_monitor.running(); }

    // 引擎统计里的“已接收原始波形条数”（界面约 0.5 s 收到一次）。与上次不同且大于 0 时视为收到数据：
    // 包括新一次采集重新计数后比上次小、但已经有数据的情况；计数不变或回到 0 不算。
    // 采集中收到“通道断路 / 无信号”故障后进入无信号状态：采集卡仍在送平直波形，计数照样增长，
    // 这时计数增长不算收到数据（不会把断路报警当成“采集恢复”清掉）；
    // 直到再有拟合结果（说明找到了衰荡信号）、重新开始采集或关闭采集中断报警才退出。
    // “复位报警”（monitor().reset）不退出：信号仍没有时，复位后超过无数据超时会再报采集中断
    void onReceivedCount(uint64_t received, int64_t nowMs);

    // 每次拟合：拟合质量用于光路失锁判定（同时视为收到数据，并退出无信号状态）。
    // 固定波长下，通过 R² 筛选的拟合按浓度来源取浓度做超限判定；扫描模式的浓度改由 onSpectrum 给出。
    // concAvailable 为 false（τ0 未标定、空腔标定中）时不做浓度判定：此时引擎给出的浓度是 0，没有意义
    void onFit(const FitSample &s, bool concAvailable, int64_t nowMs);
    // 扫描模式一个周期完成：本周期浓度、卡尔曼平滑后浓度
    void onSpectrum(double conc_ppm, double concKalman_ppm, bool concAvailable, int64_t nowMs);
    // 故障转给 Monitor；采集中的 ChannelOpen（采集中断报警开启时）同时进入无信号状态
    void onFault(FaultCode code, const std::string &detail, int64_t nowMs);
    bool noSignal() const { return m_noSignal; }
    void tick(int64_t nowMs);

    // 这个故障是否已由报警系统负责提示（报警打开时界面不再为它单独弹窗，避免一件事弹两个窗）：
    // 掉线 / 触发丢失 / 断路 → 采集中断报警开启时；低 SNR → 光路失锁报警开启时
    bool coversFault(FaultCode code) const;

    // 状态栏文字：“无报警”，或“报警：浓度超限、采集中断（已确认）”这样列出正在报警的类别
    std::string statusText() const;

    std::vector<Event> takeEvents() { return m_monitor.takeEvents(); }
    Monitor &monitor() { return m_monitor; }
    const Monitor &monitor() const { return m_monitor; }

private:
    Monitor m_monitor;
    ConcSource m_src = ConcSource::Kalman;
    uint64_t m_lastReceived = 0;
    bool m_noSignal = false;  // 通道断路 / 无信号：接收计数增长不算收到数据
};

} // namespace alarm
} // namespace crds
