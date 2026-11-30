#include "core/DataStore.h"

#include <limits>

namespace {
constexpr quint32 kMaxDeviceGapMs = 60000;   // 相邻两帧设备时间差超过它视为跳变
}

DataStore::DataStore(int capacityPerChannel, QObject *parent)
    : QObject(parent), m_capacity(capacityPerChannel)
{
}

void DataStore::append(const DataFrame &f)
{
    if (!m_started) {
        m_started = true;
        m_hostT0 = f.hostTimeMs;
        m_lastDev = f.deviceTimeMs;
        m_xAnchor = 0;
        m_devAccum = 0;
    } else {
        const quint32 delta = f.deviceTimeMs - m_lastDev;   // 无符号相减自动处理 32 位回绕
        if (delta > kMaxDeviceGapMs) {
            // 设备重启或时间跳变：以本机时间重新对齐，但不早于已有最后一点
            m_xAnchor = qMax((f.hostTimeMs - m_hostT0) / 1000.0, m_latestX);
            m_devAccum = 0;
        } else {
            m_devAccum += delta;
        }
        m_lastDev = f.deviceTimeMs;
    }
    const double x = m_xAnchor + m_devAccum / 1000.0;
    m_latestX = x;

    const int n = f.values.size();
    if (n > channelCount()) {
        m_series.resize(size_t(n));
        emit channelCountChanged(n);
    }
    for (int i = 0; i < n; ++i) {
        auto &s = m_series[size_t(i)];
        s.emplace_back(x, double(f.values[i]));
        if (int(s.size()) > m_capacity)
            s.pop_front();
    }
}

void DataStore::clear()
{
    m_series.clear();
    m_started = false;
    m_latestX = 0;
    emit channelCountChanged(0);
}

double DataStore::lastValue(int ch) const
{
    if (ch < 0 || ch >= channelCount() || m_series[size_t(ch)].empty())
        return std::numeric_limits<double>::quiet_NaN();
    return m_series[size_t(ch)].back().y();
}
