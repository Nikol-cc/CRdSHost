#include "Dsp.h"

#include <algorithm>
#include <cmath>

namespace crds {

// ---------------- Averager ----------------

void Averager::setCount(int n)
{
    n = std::clamp(n, 1, kMaxAverages);
    if (n != m_n) {
        m_n = n;
        reset();
    }
}

void Averager::reset()
{
    if (m_have > 0)
        m_discarded += static_cast<uint64_t>(m_have);
    m_have = 0;
}

bool Averager::add(const Record &r, Record &out)
{
    const bool sameGroup = m_have > 0 && r.signal.size() == m_first.signal.size()
                           && r.scanIndex == m_first.scanIndex && r.scanCycle == m_first.scanCycle
                           && r.preTrigger == m_first.preTrigger && r.dt == m_first.dt
                           && r.configVersion == m_first.configVersion;
    if (m_have > 0 && !sameGroup)
        reset();

    const size_t n = r.signal.size();
    if (m_have == 0) {
        m_first = r;
        m_sum.assign(n, 0.0);
        m_ttlSum.assign(r.ttl.size(), 0.0);
    }
    for (size_t i = 0; i < n; ++i)
        m_sum[i] += r.signal[i];
    for (size_t i = 0; i < r.ttl.size() && i < m_ttlSum.size(); ++i)
        m_ttlSum[i] += r.ttl[i];
    ++m_have;

    if (m_have < m_n)
        return false;

    out = m_first;  // 拷元数据
    const double inv = 1.0 / m_have;
    out.signal.resize(n);
    for (size_t i = 0; i < n; ++i)
        out.signal[i] = static_cast<float>(m_sum[i] * inv);
    out.ttl.resize(m_ttlSum.size());
    for (size_t i = 0; i < m_ttlSum.size(); ++i)
        out.ttl[i] = static_cast<float>(m_ttlSum[i] * inv);
    m_have = 0;
    return true;
}

// ---------------- 稳健统计 ----------------

float medianOf(std::vector<float> v)
{
    if (v.empty())
        return 0.0f;
    auto mid = v.begin() + static_cast<std::ptrdiff_t>(v.size() / 2);
    std::nth_element(v.begin(), mid, v.end());
    return *mid;
}

float robustSigma(const std::vector<float> &v, float median)
{
    std::vector<float> d(v.size());
    for (size_t i = 0; i < v.size(); ++i)
        d[i] = std::fabs(v[i] - median);
    return 1.4826f * medianOf(std::move(d));
}

// ---------------- 去毛刺 ----------------
// 先用 d_i = y_i - (y_{i-2}+y_{i+2})/2 找候选点：平滑指数曲线上 d≈0，毛刺处 |d| 很大。
// 阈值 = k·σ_d，σ_d 为 d 的全局稳健标准差（1.4826·MAD），比 7 点窗口内的 MAD 稳定得多，误判少。
// 候选点再用 (2h+1) 点窗口中位数替换，可去掉 1~3 点宽的毛刺。整体 O(n)。

int hampelFilter(std::vector<float> &y, int halfWindow, double k, int from)
{
    const int n = static_cast<int>(y.size());
    halfWindow = std::clamp(halfWindow, 2, 31);
    from = std::max(from, 0);
    const int i0 = std::max(from, halfWindow), i1 = n - halfWindow;
    if (i1 - i0 < 16)
        return 0;

    std::vector<float> d(static_cast<size_t>(i1 - i0));
    for (int i = i0; i < i1; ++i)
        d[static_cast<size_t>(i - i0)] =
            y[static_cast<size_t>(i)] - 0.5f * (y[static_cast<size_t>(i - 2)] + y[static_cast<size_t>(i + 2)]);
    const float dMed = medianOf(d);
    const float sigma = robustSigma(d, dMed);
    if (!(sigma > 0.0f))
        return 0;
    const float thr = static_cast<float>(k) * sigma;

    std::vector<int> cand;
    for (int i = i0; i < i1; ++i)
        if (std::fabs(d[static_cast<size_t>(i - i0)] - dMed) > thr)
            cand.push_back(i);
    if (cand.empty())
        return 0;

    const std::vector<float> src = y;  // 中位数基于原始数据，避免替换顺序影响结果
    float win[63];
    const int w = 2 * halfWindow + 1;
    // 毛刺旁边 ±2 的点也会被选为候选（d 里含毛刺），但它们本身偏离中位数不大，不替换
    int replaced = 0;
    for (int i : cand) {
        for (int j = 0; j < w; ++j)
            win[j] = src[static_cast<size_t>(i - halfWindow + j)];
        std::nth_element(win, win + halfWindow, win + w);
        if (std::fabs(src[static_cast<size_t>(i)] - win[halfWindow]) > thr) {
            y[static_cast<size_t>(i)] = win[halfWindow];
            ++replaced;
        }
    }
    return replaced;
}

// ---------------- 拟合区间 ----------------

FitWindow detectFitWindow(const std::vector<float> &y, double dt, int preTrigger, const WindowParams &p)
{
    FitWindow w;
    const int n = static_cast<int>(y.size());
    if (n < 32 || preTrigger < 0 || preTrigger >= n - 16) {
        w.why = "波形太短或触发位置无效";
        return w;
    }

    // 尾部估计基线和噪声
    const int tailLen = std::max(8, static_cast<int>(n * std::clamp(p.tailFraction, 0.02, 0.5)));
    std::vector<float> tail(y.end() - tailLen, y.end());
    w.baseline = medianOf(tail);
    w.noise = std::max(1e-12f, robustSigma(tail, static_cast<float>(w.baseline)));

    if (p.manual) {
        w.start = std::clamp(preTrigger + static_cast<int>(std::lround(p.manualStart_us * 1e-6 / dt)), 0, n);
        w.end = std::clamp(preTrigger + static_cast<int>(std::lround(p.manualEnd_us * 1e-6 / dt)), 0, n);
        w.knee = w.start;
        w.plateau = y[static_cast<size_t>(std::min(w.start, n - 1))];
        w.ok = w.end - w.start >= 16;
        if (!w.ok)
            w.why = "手动拟合区间太短（少于 16 点）";
        return w;
    }

    // 5 点滑动平均后找平台和关断点
    std::vector<float> s(static_cast<size_t>(n));
    for (int i = 0; i < n; ++i) {
        const int a = std::max(0, i - 2), b = std::min(n - 1, i + 2);
        double acc = 0.0;
        for (int j = a; j <= b; ++j)
            acc += y[static_cast<size_t>(j)];
        s[static_cast<size_t>(i)] = static_cast<float>(acc / (b - a + 1));
    }
    const auto itPeak = std::max_element(s.begin() + preTrigger, s.end());
    const int iPeak = static_cast<int>(itPeak - s.begin());
    // 平台取峰值附近的中位，减小噪声带来的偏高
    {
        std::vector<float> around;
        for (int i = std::max(preTrigger, iPeak - 10); i <= std::min(n - 1, iPeak + 10); ++i)
            around.push_back(s[static_cast<size_t>(i)]);
        w.plateau = std::max<double>(medianOf(around), w.baseline);
    }
    const double span = w.plateau - w.baseline;
    if (span < p.minAmplitudeSigma * w.noise) {
        w.noSignal = true;
        w.why = "信号幅值过低（可能通道断路或光路失锁）";
        return w;
    }

    auto firstBelow = [&](int from, double level) {
        for (int i = from; i < n; ++i)
            if (s[static_cast<size_t>(i)] < level)
                return i;
        return -1;
    };
    const int i90 = firstBelow(iPeak, w.baseline + 0.9 * span);
    const int i37 = i90 < 0 ? -1 : firstBelow(i90, w.baseline + std::exp(-1.0) * span);
    if (i90 < 0 || i37 < 0 || i37 <= i90) {
        w.why = "未找到衰减段（记录太短或信号未衰减）";
        return w;
    }
    // 指数衰减从 90% 到 1/e 用时 τ·(1-ln(1/0.9))，据此倒推关断点
    const double tauSamples = (i37 - i90) / (1.0 - std::log(1.0 / 0.9));
    w.knee = std::max(preTrigger, i90 - static_cast<int>(std::lround(tauSamples * std::log(1.0 / 0.9))));
    w.start = w.knee + static_cast<int>(std::lround(p.guard_us * 1e-6 / dt));
    if (p.endSigma > 0.0) {
        const int iEnd = firstBelow(w.start, w.baseline + p.endSigma * w.noise);
        w.end = iEnd < 0 ? n : iEnd;
    } else {
        w.end = n;
    }
    w.ok = w.end - w.start >= 16;
    if (!w.ok)
        w.why = "可拟合点数太少";
    return w;
}

} // namespace crds
