// CRDS 物理仿真模型：按腔参数和气体吸收生成衰荡波形
#pragma once

#include "AcqTypes.h"

#include <cstdint>
#include <random>

namespace crds {

struct SimParams {
    // 腔
    double cavityLength_m = 0.5;
    double mirrorR = 0.99995;          // 镜面反射率 → τ0 ≈ 33 µs
    // 波形
    double tOff_us = 1.0;              // 触发后激光关断延时
    double amplitude_V = 0.5;          // 平台幅值
    double amplitudeJitter = 0.02;     // 每次事件的幅值相对抖动
    double baseline_V = 0.002;
    double noise_V = 0.003;            // 高斯白噪声 σ
    double spikeProb = 0.05;           // 每条波形出现毛刺的概率
    double spikeAmp_V = 0.15;
    double ttlHigh_V = 3.3;
    double ttlWidth_us = 1.0;
    // 气体吸收（洛伦兹线型，S2 换 Voigt）
    double lineCenter = 6251.76;       // cm^-1
    double lineHWHM = 0.08;            // cm^-1
    double kPeak = 5e-10;              // 峰值吸收系数 / 浓度，cm^-1 / ppm
    double concentration_ppm = 420.0;
    double concDriftAmp_ppm = 5.0;     // 正弦漂移幅度
    double concDriftPeriod_s = 60.0;
    double concWalk_ppm = 0.3;         // 每秒随机游走 σ
    // 波长
    bool scan = false;
    double fixedWavenumber = 6251.76;
    double scanStart = 6251.20;
    double scanStop = 6252.32;
    double scanStep = 0.02;
    int fitsPerStep = 5;               // 每个波长点的重复测量组数（每组 = averages 条原始波形）
    // 故障注入
    bool faultChannelOpen = false;
    bool faultTriggerLost = false;
    bool faultDeviceLost = false;
    uint32_t seed = 12345;
};

constexpr double kLightSpeed_m = 2.99792458e8;
constexpr double kLightSpeed_cm = 2.99792458e10;
constexpr double kPi = 3.14159265358979323846;

double tau0Seconds(const SimParams &p);                 // L / (c(1-R))
double lorentzPeakNorm(double nu, double center, double hwhm); // 峰值归一为 1
int scanPointCount(const SimParams &p);
double scanWavenumber(const SimParams &p, int index);

class SimModel {
public:
    explicit SimModel(const SimParams &p = SimParams());

    void setParams(const SimParams &p);
    const SimParams &params() const { return m_p; }

    // 推进仿真时间（秒），更新浓度随机游走
    void advanceTo(double t_s);
    double trueConcentration(double t_s) const;
    double trueAlpha(double wavenumber, double t_s) const;  // cm^-1
    double trueTau(double wavenumber, double t_s) const;    // s

    // 生成一条波形。out.signal/ttl 会被重设大小；seq 等元数据由调用方填
    void generate(const AcqConfig &cfg, double t_s, double wavenumber, Record &out);

private:
    SimParams m_p;
    std::mt19937 m_rng;
    std::normal_distribution<float> m_norm{0.0f, 1.0f};
    std::uniform_real_distribution<double> m_uni{0.0, 1.0};
    double m_walk = 0.0;
    double m_walkTime = 0.0;
};

} // namespace crds
