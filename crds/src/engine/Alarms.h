// 报警判定（规格书 3.11-3：浓度超限、光路失锁、采集中断）
// 纯 C++17，不依赖 Qt。只做判定和状态：输入浓度、拟合质量、数据到达、故障、时钟，
// 输出“报警 / 恢复”事件和当前状态；声光、弹窗由界面层按事件和 soundOn() 实现。
// 线程：不加锁，由一个线程（通常是界面线程）独占调用。
#pragma once

#include "../acq/AcqTypes.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <string>
#include <vector>

namespace crds {
namespace alarm {

enum class Kind {
    Concentration = 0,  // 浓度超限（超上限或低于下限）
    OpticalLock,        // 光路失锁：有数据，但拟合质量持续不合格
    Acquisition,        // 采集中断：采集中长时间收不到数据，或采集卡报掉线 / 触发丢失 / 断路
};
constexpr int kKindCount = 3;

const char *kindName(Kind k);  // 中文名称，例如“浓度超限”

struct Config {
    // 浓度超限：连续 concConsecutive 个浓度点超出限值才报警；
    // 回到 [下限 + 回差, 上限 − 回差] 以内（同样连续 concConsecutive 个点）才恢复
    bool concHighEnabled = false;
    double concHigh_ppm = 100.0;
    bool concLowEnabled = false;
    double concLow_ppm = 0.0;
    double concHysteresis_ppm = 0.0;
    int concConsecutive = 3;

    // 光路失锁：连续 lockBadFits 次拟合不合格（未通过 R² 筛选，或 SNR < snrThreshold）报警，
    // 或者数据在持续到达、但超过 lockNoGoodFitMs 没有一次合格拟合也报警；
    // 连续 lockRecoverFits 次合格拟合后恢复
    bool lockEnabled = true;
    double snrThreshold = 50.0;
    int lockBadFits = 10;
    int lockRecoverFits = 3;
    int64_t lockNoGoodFitMs = 10000;

    // 采集中断：采集运行中超过 acqNoDataMs 没有收到任何数据报警；
    // 采集卡报 DeviceLost / TriggerLost / ChannelOpen 立即报警；运行中重新收到数据后恢复
    bool acqEnabled = true;
    int64_t acqNoDataMs = 3000;
};

// 返回空字符串表示合法，否则返回中文错误说明（指出哪一项）
std::string validate(const Config &c);

struct Event {
    Kind kind = Kind::Concentration;
    bool raised = true;      // true 报警；false 恢复
    int64_t timeMs = 0;      // 触发这次变化的输入时间
    double value = 0.0;      // 浓度报警为触发时的浓度（ppm）；其他为 0
    std::string message;     // 中文说明，可直接写日志 / 弹窗
};

class Monitor {
public:
    static constexpr size_t kMaxPendingEvents = 256;  // 未取走的事件上限，超出丢最旧的并计数

    Monitor();
    // 配置不合法时不生效，返回 false 并写 err。改配置会清零连续计数，但不清除已有报警，
    // 下一次输入按新配置判定；关闭某一类报警时，该类已有报警立即恢复（事件时间为 nowMs）
    bool setConfig(const Config &c, int64_t nowMs, std::string *err = nullptr);
    const Config &config() const { return m_cfg; }

    // 采集开始 / 停止。开始时重置计时基准和计数；停止后不再做超时判定，
    // 但已有报警保持（例如掉线导致的停止，报警要留给操作员看），由恢复条件或 reset() 清除
    void setRunning(bool running, int64_t nowMs);
    bool running() const { return m_running; }

    void onRecord(int64_t nowMs);                         // 收到一条原始数据
    // 一次拟合：是否通过 R² 筛选、SNR。同时视为收到数据（等同调用一次 onRecord）
    void onFit(bool valid, double snr, int64_t nowMs);
    void onConcentration(double ppm, int64_t nowMs);      // 一个浓度值（非有限值忽略）
    void onFault(FaultCode code, const std::string &detail, int64_t nowMs);
    void tick(int64_t nowMs);                             // 定时调用（建议 ≤ 500 ms 一次），做超时判定

    bool active(Kind k) const { return m_state[idx(k)].active; }
    bool acknowledged(Kind k) const { return m_state[idx(k)].acked; }
    bool anyActive() const;
    // 有报警且未确认：界面据此响铃 / 闪灯
    bool soundOn() const;
    void acknowledge(Kind k);   // 确认（消音），报警仍保持；恢复后再次报警需要重新确认
    void acknowledgeAll();
    // 清除全部报警和计数（操作员手动复位）；正在报警的类别各产生一条恢复事件
    void reset(int64_t nowMs);

    std::vector<Event> takeEvents();
    uint64_t droppedEvents() const { return m_dropped; }

private:
    struct State {
        bool active = false;
        bool acked = false;
    };
    static size_t idx(Kind k) { return static_cast<size_t>(k); }
    void raise(Kind k, int64_t t, double value, const std::string &msg);
    void clear(Kind k, int64_t t, const std::string &msg);
    void push(Event e);
    void evalTimeouts(int64_t t);

    Config m_cfg;
    std::array<State, kKindCount> m_state{};
    std::deque<Event> m_events;
    uint64_t m_dropped = 0;

    bool m_running = false;
    int64_t m_lastDataMs = 0;      // 最近一次收到数据（或开始采集）的时间
    int64_t m_lastGoodFitMs = 0;   // 最近一次合格拟合（或开始采集）的时间

    int m_concOutRun = 0;          // 连续超限点数
    int m_concInRun = 0;           // 报警中连续回到限内的点数
    int m_badFitRun = 0;
    int m_goodFitRun = 0;
};

// 按“.”作小数点格式化数值（与区域设置无关），%.*g 风格
std::string formatNumber(double v, int precision = 6);

} // namespace alarm
} // namespace crds
