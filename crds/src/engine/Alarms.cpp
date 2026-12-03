#include "Alarms.h"

#include <clocale>
#include <cmath>
#include <cstdio>
#include <utility>

namespace crds {
namespace alarm {

const char *kindName(Kind k)
{
    switch (k) {
    case Kind::Concentration: return "浓度超限";
    case Kind::OpticalLock: return "光路失锁";
    case Kind::Acquisition: return "采集中断";
    }
    return "未知报警";
}

std::string formatNumber(double v, int precision)
{
    if (std::isnan(v))
        return "NaN";
    if (std::isinf(v))
        return v > 0 ? "Inf" : "-Inf";
    if (precision < 1)
        precision = 1;
    if (precision > 17)
        precision = 17;
    char buf[64];
    std::snprintf(buf, sizeof(buf), "%.*g", precision, v);
    std::string s(buf);
    // printf 的小数点随 LC_NUMERIC 变化（Qt 在 Unix 上会按系统区域设置），统一换成“.”
    const std::lconv *lc = std::localeconv();
    const std::string dp = (lc && lc->decimal_point && lc->decimal_point[0]) ? lc->decimal_point : ".";
    if (dp != ".") {
        const size_t pos = s.find(dp);
        if (pos != std::string::npos)
            s.replace(pos, dp.size(), ".");
    }
    return s;
}

namespace {

bool finite(double v) { return std::isfinite(v); }

bool inRangeMs(int64_t v, int64_t lo, int64_t hi) { return v >= lo && v <= hi; }

std::string faultText(FaultCode code)
{
    switch (code) {
    case FaultCode::DeviceLost: return "采集卡掉线";
    case FaultCode::TriggerLost: return "触发丢失";
    case FaultCode::ChannelOpen: return "通道断路或无信号";
    default: return std::string();
    }
}

constexpr int kMaxConsecutive = 100000;
constexpr int64_t kMinTimeoutMs = 100;
constexpr int64_t kMaxTimeoutMs = 24LL * 3600 * 1000;

} // namespace

std::string validate(const Config &c)
{
    if (c.concHighEnabled && !finite(c.concHigh_ppm))
        return "浓度上限必须是有限数值";
    if (c.concLowEnabled && !finite(c.concLow_ppm))
        return "浓度下限必须是有限数值";
    if (!finite(c.concHysteresis_ppm) || c.concHysteresis_ppm < 0)
        return "浓度回差必须是不小于 0 的有限数值";
    if (c.concHighEnabled && c.concLowEnabled
        && !(c.concHigh_ppm - c.concLow_ppm > 2.0 * c.concHysteresis_ppm))
        return "浓度上限必须大于下限，且上下限之差要大于 2 倍回差";
    if (c.concConsecutive < 1 || c.concConsecutive > kMaxConsecutive)
        return "浓度连续超限点数必须在 1～100000 之间";
    if (!finite(c.snrThreshold) || c.snrThreshold < 0)
        return "光路失锁的 SNR 门限必须是不小于 0 的有限数值";
    if (c.lockBadFits < 1 || c.lockBadFits > kMaxConsecutive)
        return "光路失锁的连续不合格次数必须在 1～100000 之间";
    if (c.lockRecoverFits < 1 || c.lockRecoverFits > kMaxConsecutive)
        return "光路恢复的连续合格次数必须在 1～100000 之间";
    if (!inRangeMs(c.lockNoGoodFitMs, kMinTimeoutMs, kMaxTimeoutMs))
        return "光路失锁的无合格拟合超时必须在 100 ms～24 h 之间";
    if (!inRangeMs(c.acqNoDataMs, kMinTimeoutMs, kMaxTimeoutMs))
        return "采集中断的无数据超时必须在 100 ms～24 h 之间";
    return std::string();
}

Monitor::Monitor() = default;

bool Monitor::setConfig(const Config &c, int64_t nowMs, std::string *err)
{
    const std::string e = validate(c);
    if (!e.empty()) {
        if (err)
            *err = e;
        return false;
    }
    m_cfg = c;
    m_concOutRun = m_concInRun = 0;
    m_badFitRun = m_goodFitRun = 0;
    // 关闭的类别立即恢复（浓度：上下限都关闭）
    const int64_t t = nowMs;
    if (!m_cfg.concHighEnabled && !m_cfg.concLowEnabled)
        clear(Kind::Concentration, t, "浓度恢复正常：浓度报警已关闭");
    if (!m_cfg.lockEnabled)
        clear(Kind::OpticalLock, t, "光路失锁报警已关闭");
    if (!m_cfg.acqEnabled)
        clear(Kind::Acquisition, t, "采集中断报警已关闭");
    return true;
}

void Monitor::setRunning(bool running, int64_t nowMs)
{
    m_running = running;
    if (running) {
        m_lastDataMs = nowMs;
        m_lastGoodFitMs = nowMs;
        m_badFitRun = m_goodFitRun = 0;
        m_concOutRun = m_concInRun = 0;
    }
}

void Monitor::onRecord(int64_t nowMs)
{
    m_lastDataMs = nowMs;
    if (m_running && m_state[idx(Kind::Acquisition)].active)
        clear(Kind::Acquisition, nowMs, "采集恢复：重新收到数据");
}

void Monitor::onFit(bool valid, double snr, int64_t nowMs)
{
    onRecord(nowMs);  // 有拟合结果说明数据在到达
    const bool good = valid && finite(snr) && snr >= m_cfg.snrThreshold;
    if (good) {
        m_lastGoodFitMs = nowMs;
        m_badFitRun = 0;
        if (m_goodFitRun < kMaxConsecutive)
            ++m_goodFitRun;
        if (m_state[idx(Kind::OpticalLock)].active && m_goodFitRun >= m_cfg.lockRecoverFits)
            clear(Kind::OpticalLock, nowMs,
                  "光路恢复：连续 " + std::to_string(m_cfg.lockRecoverFits) + " 次拟合合格");
        return;
    }
    m_goodFitRun = 0;
    if (m_badFitRun < kMaxConsecutive)
        ++m_badFitRun;
    if (m_cfg.lockEnabled && !m_state[idx(Kind::OpticalLock)].active && m_badFitRun >= m_cfg.lockBadFits) {
        std::string why = valid ? std::string() : "，未通过 R² 筛选";
        raise(Kind::OpticalLock, nowMs, 0.0,
              "光路失锁：连续 " + std::to_string(m_cfg.lockBadFits) + " 次拟合不合格（最近一次 SNR "
                  + formatNumber(snr, 4) + "，门限 " + formatNumber(m_cfg.snrThreshold, 4) + why
                  + "），请检查光路");
    }
}

void Monitor::onConcentration(double ppm, int64_t nowMs)
{
    if (!finite(ppm))
        return;
    const Config &c = m_cfg;
    if (!c.concHighEnabled && !c.concLowEnabled)
        return;
    const bool high = c.concHighEnabled && ppm > c.concHigh_ppm;
    const bool low = c.concLowEnabled && ppm < c.concLow_ppm;
    const bool inside = (!c.concHighEnabled || ppm <= c.concHigh_ppm - c.concHysteresis_ppm)
        && (!c.concLowEnabled || ppm >= c.concLow_ppm + c.concHysteresis_ppm);

    m_concOutRun = (high || low) ? (m_concOutRun < kMaxConsecutive ? m_concOutRun + 1 : m_concOutRun) : 0;
    m_concInRun = inside ? (m_concInRun < kMaxConsecutive ? m_concInRun + 1 : m_concInRun) : 0;

    State &s = m_state[idx(Kind::Concentration)];
    if (!s.active && m_concOutRun >= c.concConsecutive) {
        const std::string n = std::to_string(c.concConsecutive);
        if (high)
            raise(Kind::Concentration, nowMs, ppm,
                  "浓度超上限：" + formatNumber(ppm) + " ppm > " + formatNumber(c.concHigh_ppm)
                      + " ppm（连续 " + n + " 个点）");
        else
            raise(Kind::Concentration, nowMs, ppm,
                  "浓度低于下限：" + formatNumber(ppm) + " ppm < " + formatNumber(c.concLow_ppm)
                      + " ppm（连续 " + n + " 个点）");
    } else if (s.active && m_concInRun >= c.concConsecutive) {
        clear(Kind::Concentration, nowMs, "浓度恢复正常：" + formatNumber(ppm) + " ppm");
    }
}

void Monitor::onFault(FaultCode code, const std::string &detail, int64_t nowMs)
{
    const std::string what = faultText(code);
    if (what.empty() || !m_cfg.acqEnabled)
        return;
    if (m_state[idx(Kind::Acquisition)].active)
        return;
    std::string msg = "采集中断：" + what;
    if (!detail.empty())
        msg += "（" + detail + "）";
    raise(Kind::Acquisition, nowMs, 0.0, msg);
}

void Monitor::tick(int64_t nowMs)
{
    evalTimeouts(nowMs);
}

void Monitor::evalTimeouts(int64_t t)
{
    // 系统时间往回调：以新时间为基准重新计时，不误报
    if (t < m_lastDataMs)
        m_lastDataMs = t;
    if (t < m_lastGoodFitMs)
        m_lastGoodFitMs = t;
    if (!m_running)
        return;

    const int64_t sinceData = t - m_lastDataMs;
    if (m_cfg.acqEnabled && !m_state[idx(Kind::Acquisition)].active && sinceData > m_cfg.acqNoDataMs)
        raise(Kind::Acquisition, t, 0.0,
              "采集中断：" + formatNumber(static_cast<double>(m_cfg.acqNoDataMs) / 1000.0, 4)
                  + " s 内未收到数据");

    // 数据还在到达（未超过无数据超时）但很久没有合格拟合：光路失锁；没有数据时归采集中断，不重复报
    const int64_t sinceGood = t - m_lastGoodFitMs;
    if (m_cfg.lockEnabled && !m_state[idx(Kind::OpticalLock)].active && sinceGood > m_cfg.lockNoGoodFitMs
        && sinceData <= m_cfg.acqNoDataMs) {
        // 失锁之前的合格拟合不能算进恢复确认：恢复必须是报警之后重新连续 lockRecoverFits 次合格
        m_goodFitRun = 0;
        raise(Kind::OpticalLock, t, 0.0,
              "光路失锁：" + formatNumber(static_cast<double>(m_cfg.lockNoGoodFitMs) / 1000.0, 4)
                  + " s 内没有合格的拟合（SNR ≥ " + formatNumber(m_cfg.snrThreshold, 4)
                  + " 且通过 R² 筛选），请检查光路");
    }
}

bool Monitor::anyActive() const
{
    for (const State &s : m_state)
        if (s.active)
            return true;
    return false;
}

bool Monitor::soundOn() const
{
    for (const State &s : m_state)
        if (s.active && !s.acked)
            return true;
    return false;
}

void Monitor::acknowledge(Kind k)
{
    State &s = m_state[idx(k)];
    if (s.active)
        s.acked = true;
}

void Monitor::acknowledgeAll()
{
    for (State &s : m_state)
        if (s.active)
            s.acked = true;
}

void Monitor::reset(int64_t nowMs)
{
    for (int i = 0; i < kKindCount; ++i)
        clear(static_cast<Kind>(i), nowMs, std::string(kindName(static_cast<Kind>(i))) + "：已手动复位");
    m_concOutRun = m_concInRun = 0;
    m_badFitRun = m_goodFitRun = 0;
    m_lastDataMs = nowMs;
    m_lastGoodFitMs = nowMs;
}

std::vector<Event> Monitor::takeEvents()
{
    std::vector<Event> out(m_events.begin(), m_events.end());
    m_events.clear();
    return out;
}

void Monitor::raise(Kind k, int64_t t, double value, const std::string &msg)
{
    State &s = m_state[idx(k)];
    if (s.active)
        return;
    s.active = true;
    s.acked = false;
    Event e;
    e.kind = k;
    e.raised = true;
    e.timeMs = t;
    e.value = value;
    e.message = msg;
    push(std::move(e));
}

void Monitor::clear(Kind k, int64_t t, const std::string &msg)
{
    State &s = m_state[idx(k)];
    if (!s.active)
        return;
    s.active = false;
    s.acked = false;
    Event e;
    e.kind = k;
    e.raised = false;
    e.timeMs = t;
    e.message = msg;
    push(std::move(e));
}

void Monitor::push(Event e)
{
    if (m_events.size() >= kMaxPendingEvents) {
        m_events.pop_front();
        ++m_dropped;
    }
    m_events.push_back(std::move(e));
}

} // namespace alarm
} // namespace crds
