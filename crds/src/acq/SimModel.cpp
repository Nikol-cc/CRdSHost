#include "SimModel.h"

#include <algorithm>
#include <cmath>

namespace crds {

double tau0Seconds(const SimParams &p)
{
    return p.cavityLength_m / (kLightSpeed_m * (1.0 - p.mirrorR));
}

double lorentzPeakNorm(double nu, double center, double hwhm)
{
    const double x = (nu - center) / hwhm;
    return 1.0 / (1.0 + x * x);
}

int scanPointCount(const SimParams &p)
{
    if (!(p.scanStep > 0.0) || !(p.scanStop > p.scanStart))
        return 1;
    return static_cast<int>(std::floor((p.scanStop - p.scanStart) / p.scanStep + 1e-9)) + 1;
}

double scanWavenumber(const SimParams &p, int index)
{
    return p.scanStart + index * p.scanStep;
}

SimModel::SimModel(const SimParams &p) : m_p(p), m_rng(p.seed) {}

void SimModel::setParams(const SimParams &p)
{
    const bool reseed = p.seed != m_p.seed;
    m_p = p;
    if (reseed)
        m_rng.seed(p.seed);
    // 关闭随机游走时一并清掉已累积的游走量，否则它要按 600 s 时间常数才衰减掉，
    // 空腔标定等“浓度置 0”的场景里仍会残留吸收
    if (p.concWalk_ppm <= 0.0)
        m_walk = 0.0;
}

void SimModel::advanceTo(double t_s)
{
    const double dtWalk = t_s - m_walkTime;
    if (dtWalk <= 0.0)
        return;
    m_walk += m_p.concWalk_ppm * std::sqrt(dtWalk) * m_norm(m_rng);
    // 弱回归，防止长时间运行后漂得太远
    m_walk *= std::exp(-dtWalk / 600.0);
    m_walkTime = t_s;
}

double SimModel::trueConcentration(double t_s) const
{
    double c = m_p.concentration_ppm + m_walk;
    if (m_p.concDriftPeriod_s > 0.0)
        c += m_p.concDriftAmp_ppm * std::sin(2.0 * kPi * t_s / m_p.concDriftPeriod_s);
    return std::max(0.0, c);
}

double SimModel::trueAlpha(double wavenumber, double t_s) const
{
    return trueConcentration(t_s) * m_p.kPeak * lorentzPeakNorm(wavenumber, m_p.lineCenter, m_p.lineHWHM);
}

double SimModel::trueTau(double wavenumber, double t_s) const
{
    return 1.0 / (1.0 / tau0Seconds(m_p) + kLightSpeed_cm * trueAlpha(wavenumber, t_s));
}

void SimModel::generate(const AcqConfig &cfg, double t_s, double wavenumber, Record &out)
{
    const int n = cfg.recordLength;
    const double dt = 1.0 / cfg.sampleRate;
    out.dt = dt;
    out.preTrigger = cfg.preTrigger;
    out.wavenumber = wavenumber;
    out.signal.resize(static_cast<size_t>(n));
    out.ttl.resize(static_cast<size_t>(n));

    advanceTo(t_s);
    const double tau = trueTau(wavenumber, t_s);
    const double amp = m_p.amplitude_V * (1.0 + m_p.amplitudeJitter * m_norm(m_rng));
    const double tOff = m_p.tOff_us * 1e-6;
    const double ttlW = m_p.ttlWidth_us * 1e-6;
    const float noise = static_cast<float>(m_p.noise_V);
    const float base = static_cast<float>(m_p.baseline_V);
    const bool rising = cfg.edge == TriggerEdge::Rising;
    const float ttlHi = static_cast<float>(m_p.ttlHigh_V);

    // 用递推算指数，避免每点调用 exp
    const double q = std::exp(-dt / tau);
    double decay = 1.0;
    bool decaying = false;

    for (int i = 0; i < n; ++i) {
        const double t = (i - cfg.preTrigger) * dt;  // 相对触发时刻
        double s;
        if (m_p.faultChannelOpen) {
            s = 0.0;
        } else if (t < tOff) {
            s = amp;  // 激光尚未关断：腔内光强处于平台
        } else {
            if (!decaying) {
                decay = std::exp(-(t - tOff) / tau);
                decaying = true;
            } else {
                decay *= q;
            }
            s = amp * decay;
        }
        out.signal[static_cast<size_t>(i)] =
            (m_p.faultChannelOpen ? 0.0f : base) + static_cast<float>(s) + noise * m_norm(m_rng);

        const bool high = (t >= 0.0 && t < ttlW);
        const bool level = rising ? high : !high;
        out.ttl[static_cast<size_t>(i)] = (level ? ttlHi : 0.0f) + 0.01f * m_norm(m_rng);
    }

    // 脉冲毛刺
    if (!m_p.faultChannelOpen && m_uni(m_rng) < m_p.spikeProb) {
        const int count = 1 + static_cast<int>(m_uni(m_rng) * 3.0);
        for (int k = 0; k < count; ++k) {
            const int idx = cfg.preTrigger + static_cast<int>(m_uni(m_rng) * (n - cfg.preTrigger - 1));
            const double sign = m_uni(m_rng) < 0.5 ? -1.0 : 1.0;
            out.signal[static_cast<size_t>(idx)] += static_cast<float>(sign * m_p.spikeAmp_V);
        }
    }
}

} // namespace crds
