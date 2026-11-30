#pragma once

#include <QObject>
#include <QPointF>
#include <deque>
#include <vector>

#include "core/Types.h"

// 曲线数据缓存（界面线程）。每个通道一个环形队列，点为 (时间秒, 数值)。
// 时间轴使用设备时间戳的增量，保证点间距真实；设备时间跳变/回绕异常时以本机时间重新对齐。
class DataStore : public QObject {
    Q_OBJECT
public:
    explicit DataStore(int capacityPerChannel = 200000, QObject *parent = nullptr);

    void append(const DataFrame &f);
    void clear();

    int channelCount() const { return int(m_series.size()); }
    const std::deque<QPointF> &series(int ch) const { return m_series[size_t(ch)]; }
    double latestX() const { return m_latestX; }
    double lastValue(int ch) const;

signals:
    void channelCountChanged(int count);

private:
    std::vector<std::deque<QPointF>> m_series;
    int m_capacity;
    double m_latestX = 0;

    bool m_started = false;
    qint64 m_hostT0 = 0;
    quint32 m_lastDev = 0;
    double m_xAnchor = 0;    // 当前对齐段起点（秒）
    double m_devAccum = 0;   // 段内累计设备时间（毫秒）
};
