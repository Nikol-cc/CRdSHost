#include "AlarmFeed.h"

namespace crds {
namespace alarm {

bool Feed::setConfig(const Config &c, ConcSource src, int64_t nowMs, std::string *err)
{
    if (src != ConcSource::Kalman && src != ConcSource::Raw) {
        if (err)
            *err = "浓度报警的浓度来源无效";
        return false;
    }
    if (!m_monitor.setConfig(c, nowMs, err))
        return false;
    m_src = src;
    return true;
}

void Feed::setRunning(bool running, int64_t nowMs)
{
    if (running)
        m_lastReceived = 0;
    m_monitor.setRunning(running, nowMs);
}

void Feed::onReceivedCount(uint64_t received, int64_t nowMs)
{
    if (received == m_lastReceived)
        return;
    m_lastReceived = received;
    if (received > 0)
        m_monitor.onRecord(nowMs);
}

void Feed::onFit(const FitSample &s, bool concAvailable, int64_t nowMs)
{
    m_monitor.onFit(s.valid, s.snr, nowMs);
    // 未通过 R² 筛选的拟合不参与统计和卡尔曼，它的浓度也不拿来判超限
    if (concAvailable && s.fixedWavelength && s.valid)
        m_monitor.onConcentration(m_src == ConcSource::Kalman ? s.concKalman_ppm : s.conc_ppm, nowMs);
}

void Feed::onSpectrum(double conc_ppm, double concKalman_ppm, bool concAvailable, int64_t nowMs)
{
    if (concAvailable)
        m_monitor.onConcentration(m_src == ConcSource::Kalman ? concKalman_ppm : conc_ppm, nowMs);
}

void Feed::onFault(FaultCode code, const std::string &detail, int64_t nowMs)
{
    m_monitor.onFault(code, detail, nowMs);
}

void Feed::tick(int64_t nowMs)
{
    m_monitor.tick(nowMs);
}

bool Feed::coversFault(FaultCode code) const
{
    switch (code) {
    case FaultCode::DeviceLost:
    case FaultCode::TriggerLost:
    case FaultCode::ChannelOpen:
        return m_monitor.config().acqEnabled;
    case FaultCode::LowSnr:
        return m_monitor.config().lockEnabled;
    default:
        return false;
    }
}

std::string Feed::statusText() const
{
    std::string s;
    for (int i = 0; i < kKindCount; ++i) {
        const Kind k = static_cast<Kind>(i);
        if (!m_monitor.active(k))
            continue;
        if (!s.empty())
            s += "、";
        s += kindName(k);
        if (m_monitor.acknowledged(k))
            s += "（已确认）";
    }
    return s.empty() ? std::string("无报警") : "报警：" + s;
}

} // namespace alarm
} // namespace crds
