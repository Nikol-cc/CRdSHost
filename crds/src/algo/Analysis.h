// 统计、光学参数反演、浓度、卡尔曼滤波（规格书 3.6-2、3.6-3）
#pragma once

#include <cmath>
#include <cstdint>

namespace crds {

// Welford 在线统计
class RunningStats {
public:
    void add(double x)
    {
        ++m_n;
        const double d = x - m_mean;
        m_mean += d / static_cast<double>(m_n);
        m_m2 += d * (x - m_mean);
    }
    void reset() { *this = RunningStats(); }
    uint64_t count() const { return m_n; }
    double mean() const { return m_mean; }
    double variance() const { return m_n > 1 ? m_m2 / static_cast<double>(m_n - 1) : 0.0; } // 样本方差
    double stddev() const { return std::sqrt(variance()); }

private:
    uint64_t m_n = 0;
    double m_mean = 0.0;
    double m_m2 = 0.0;
};

// 物理常量配置（规格书 3.4-1）
struct PhysParams {
    double cavityLength_m = 0.5;
    double sampleIndex = 1.0;           // 样品折射率（无样品为 1）
    double sampleThickness_m = 0.0;     // 样品厚度
    double detectorResponse_V_per_W = 1.0e4; // 探测器响应
    double frontMirrorT = 5e-5;         // 前腔镜透射率
    double tau0_us = 0.0;               // 空腔衰荡时间；0 表示尚未标定
    double kPeak = 5e-10;               // 气体峰值吸收系数 / 浓度，cm^-1/ppm（气体标定库）
    int repeatGroups = 10;              // 固定波长下每多少组有效拟合做一次统计
};

namespace optics {

constexpr double kC_m = 2.99792458e8;
constexpr double kC_cm = 2.99792458e10;

// 空腔：R = 1 - L/(c·τ0)
inline double mirrorReflectivity(double cavityLength_m, double tau0_s)
{
    return tau0_s > 0.0 ? 1.0 - cavityLength_m / (kC_m * tau0_s) : 0.0;
}

// 吸收系数 α = (1/c)(1/τ - 1/τ0)，cm^-1
inline double absorptionCoeff(double tau_s, double tau0_s)
{
    if (!(tau_s > 0.0) || !(tau0_s > 0.0))
        return 0.0;
    return (1.0 / tau_s - 1.0 / tau0_s) / kC_cm;
}

// 腔内样品的单程附加损耗 ℓ = (L_opt/c)(1/τ - 1/τ0)，L_opt = L + (n-1)d
// 含样品吸收和表面散射，两者拆分需要额外参考测量（S2）
inline double singlePassLoss(double tau_s, double tau0_s, const PhysParams &p)
{
    if (!(tau_s > 0.0) || !(tau0_s > 0.0))
        return 0.0;
    const double lOpt = p.cavityLength_m + (p.sampleIndex - 1.0) * p.sampleThickness_m;
    return lOpt / kC_m * (1.0 / tau_s - 1.0 / tau0_s);
}

inline double sampleTransmittance(double tau_s, double tau0_s, const PhysParams &p)
{
    return 1.0 - singlePassLoss(tau_s, tau0_s, p);
}

// 浓度（ppm）：峰值吸收 / 单位浓度峰值吸收。S2 改为 Voigt 积分面积
inline double concentrationPpm(double alpha_cm, double kPeak)
{
    return kPeak > 0.0 ? alpha_cm / kPeak : 0.0;
}

} // namespace optics

// 一维卡尔曼滤波，随机游走模型：x_k = x_{k-1} + w，z_k = x_k + v
class Kalman1D {
public:
    Kalman1D(double q = 0.05, double r = 4.0) : m_q(q), m_r(r) {}
    void setNoise(double q, double r)
    {
        m_q = q;
        m_r = r;
    }
    void reset() { m_init = false; }
    double update(double z)
    {
        if (!m_init) {
            m_x = z;
            m_p = m_r;
            m_init = true;
            return m_x;
        }
        m_p += m_q;
        const double k = m_p / (m_p + m_r);
        m_x += k * (z - m_x);
        m_p *= (1.0 - k);
        return m_x;
    }
    double value() const { return m_x; }
    double variance() const { return m_p; }

private:
    double m_q, m_r;
    double m_x = 0.0, m_p = 0.0;
    bool m_init = false;
};

} // namespace crds
