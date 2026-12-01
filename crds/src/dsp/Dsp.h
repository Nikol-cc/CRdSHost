// 实时信号预处理（规格书 3.5）：叠加平均、去毛刺、拟合区间检测
#pragma once

#include "../acq/AcqTypes.h"

#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <mutex>
#include <string>
#include <vector>

namespace crds {

// ---- 有界队列：满了丢最旧的，并计数 ----
template <typename T>
class BoundedQueue {
public:
    explicit BoundedQueue(size_t capacity = 4096) : m_capacity(capacity ? capacity : 1) {}

    // 返回 true 表示为了放入新元素丢弃了一个旧元素
    bool push(T item)
    {
        bool dropped = false;
        {
            std::lock_guard<std::mutex> lk(m_mutex);
            if (m_closed)
                return false;
            if (m_items.size() >= m_capacity) {
                m_items.pop_front();
                ++m_dropped;
                dropped = true;
            }
            m_items.push_back(std::move(item));
        }
        m_cv.notify_one();
        return dropped;
    }

    // 超时或已关闭且为空时返回 false
    template <typename Rep, typename Period>
    bool pop(T &out, std::chrono::duration<Rep, Period> timeout)
    {
        std::unique_lock<std::mutex> lk(m_mutex);
        if (!m_cv.wait_for(lk, timeout, [this] { return !m_items.empty() || m_closed; }))
            return false;
        if (m_items.empty())
            return false;
        out = std::move(m_items.front());
        m_items.pop_front();
        return true;
    }

    void close()
    {
        {
            std::lock_guard<std::mutex> lk(m_mutex);
            m_closed = true;
        }
        m_cv.notify_all();
    }

    void reopen()
    {
        std::lock_guard<std::mutex> lk(m_mutex);
        m_closed = false;
        m_items.clear();
    }

    size_t size() const
    {
        std::lock_guard<std::mutex> lk(m_mutex);
        return m_items.size();
    }
    uint64_t dropped() const
    {
        std::lock_guard<std::mutex> lk(m_mutex);
        return m_dropped;
    }
    void setCapacity(size_t c)
    {
        std::lock_guard<std::mutex> lk(m_mutex);
        m_capacity = c ? c : 1;
    }

private:
    mutable std::mutex m_mutex;
    std::condition_variable m_cv;
    std::deque<T> m_items;
    size_t m_capacity;
    uint64_t m_dropped = 0;
    bool m_closed = false;
};

// ---- 叠加平均 ----
// 波数（scanIndex/scanCycle）、参数版本或波形长度变化时，丢弃未凑满的部分，保证一组平均只含同一条件的数据
class Averager {
public:
    void setCount(int n);
    int count() const { return m_n; }
    void reset();
    int pending() const { return m_have; }
    uint64_t discarded() const { return m_discarded; }
    // 凑满 count 条时返回 true，并把平均结果写到 out（元数据取本组第一条）
    bool add(const Record &r, Record &out);

private:
    int m_n = 1;
    int m_have = 0;
    uint64_t m_discarded = 0;
    Record m_first;
    std::vector<double> m_sum;
    std::vector<double> m_ttlSum;
};

// ---- 去毛刺（Hampel 式）：偏离局部趋势超过 k 倍全局稳健 σ 的点，替换为窗口中位数 ----
// 返回替换的点数。只处理 [from, y.size())
int hampelFilter(std::vector<float> &y, int halfWindow = 3, double k = 5.0, int from = 0);

// ---- 拟合区间 ----
struct WindowParams {
    double guard_us = 0.5;     // 关断点之后再跳过的时间
    double endSigma = 0.0;     // >0：信号降到 基线+endSigma·σ 处截止；0：拟合到记录末尾（推荐，基线更准）
    double tailFraction = 0.1; // 记录末尾用来估计基线和噪声的比例
    double minAmplitudeSigma = 10.0; // 平台-基线 小于这么多 σ 视为无信号
    bool manual = false;       // 手动区间（相对触发时刻，µs）
    double manualStart_us = 2.0;
    double manualEnd_us = 150.0;
};

struct FitWindow {
    bool ok = false;
    int start = 0;          // 包含
    int end = 0;            // 不含
    int knee = 0;           // 估计的激光关断点
    double plateau = 0.0;   // V
    double baseline = 0.0;  // V
    double noise = 0.0;     // V，尾部噪声 σ（稳健估计）
    bool noSignal = false;
    std::string why;
};

FitWindow detectFitWindow(const std::vector<float> &y, double dt, int preTrigger, const WindowParams &p);

// 稳健统计
float medianOf(std::vector<float> v);
float robustSigma(const std::vector<float> &v, float median); // 1.4826·MAD

} // namespace crds
