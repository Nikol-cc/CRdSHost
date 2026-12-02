// Voigt 线型、Voigt 拟合、多周期谱线拼接、积分面积浓度（S2.5a）
#include "algo/Voigt.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>

using namespace crds;
using namespace crds::voigt;

namespace {

int g_checks = 0;
int g_failed = 0;

void check(bool cond, const char *what, int line)
{
    ++g_checks;
    if (!cond) {
        ++g_failed;
        std::printf("  失败（第 %d 行）：%s\n", line, what);
    }
}
#define CHECK(c) check((c), #c, __LINE__)

bool nearRel(double a, double b, double rel)
{
    return std::fabs(a - b) <= rel * std::fabs(b);
}

// 确定性高斯噪声（LCG + Box–Muller），不同平台结果一致
class Noise {
public:
    explicit Noise(uint64_t seed) : m_s(seed) {}
    double uniform()
    {
        m_s = m_s * 6364136223846793005ULL + 1442695040888963407ULL;
        return (static_cast<double>(m_s >> 11) + 0.5) / 9007199254740992.0;
    }
    double gauss()
    {
        const double u1 = uniform(), u2 = uniform();
        return std::sqrt(-2.0 * std::log(u1)) * std::cos(6.283185307179586 * u2);
    }

private:
    uint64_t m_s;
};

void testVoigtK()
{
    std::printf("Voigt 函数 K(x, y) 对照参考值\n");
    // 参考值：scipy.special.wofz(x + iy).real
    struct Ref {
        double x, y, k;
    } refs[] = {
        {1.0, 1.0, 0.30474420525691254},
        {0.0, 1.0, 0.427583576155807},
        {3.0, 0.5, 0.037126366054692383},
        {0.5, 0.01, 0.7723450184100668},
        {6.0, 0.1, 0.001637027778205248},
        {2.0, 0.2, 0.05953129731381417},
        {10.0, 3.0, 0.01572177869915237},
    };
    for (const auto &r : refs)
        CHECK(nearRel(voigtK(r.x, r.y), r.k, 2e-4));
    // 关于 x 对称
    CHECK(voigtK(-2.0, 0.2) == voigtK(2.0, 0.2));
    // y = 0：纯高斯 exp(-x²)
    for (int i = 0; i <= 8; ++i) {
        const double x = 0.5 * i;
        CHECK(std::fabs(voigtK(x, 0.0) - std::exp(-x * x)) < 1e-4);
    }
    // x = 0：K(0, y) = erfcx(y) = exp(y²)·erfc(y)
    for (double y : {0.05, 0.3, 1.0, 2.5, 4.0}) {
        const double ref = std::exp(y * y) * std::erfc(y);
        CHECK(nearRel(voigtK(0.0, y), ref, 2e-4));
    }
    // 远翼：K → y / (√π (x² + y²))（洛伦兹极限）
    CHECK(nearRel(voigtK(50.0, 1.0), 1.0 / (std::sqrt(3.141592653589793) * (2500.0 + 1.0)), 1e-3));
    // 非有限输入
    CHECK(std::isnan(voigtK(std::nan(""), 1.0)));
}

void testProfileNormalization()
{
    std::printf("线型面积归一化与极限\n");
    // 高斯为主：±20 γD 内积分为 1
    {
        const double gD = 0.01, gL = 1e-5;
        const int n = 40001;
        const double w = 20.0 * gD, h = 2.0 * w / (n - 1);
        double s = 0.0;
        for (int i = 0; i < n; ++i) {
            const double v = profile(-w + i * h, 0.0, gD, gL);
            s += (i == 0 || i == n - 1) ? 0.5 * v : v;
        }
        s *= h;
        // 洛伦兹尾巴在 ±W 外的面积 ≈ 2γL/(πW)
        CHECK(std::fabs(s + 2.0 * gL / (3.141592653589793 * w) - 1.0) < 2e-4);
    }
    // 洛伦兹为主：±2000 γL，补上远翼解析面积
    {
        const double gD = 0.001, gL = 0.05;
        const int n = 400001;
        const double w = 2000.0 * gL, h = 2.0 * w / (n - 1);
        double s = 0.0;
        for (int i = 0; i < n; ++i) {
            const double v = profile(-w + i * h, 0.0, gD, gL);
            s += (i == 0 || i == n - 1) ? 0.5 * v : v;
        }
        s *= h;
        CHECK(std::fabs(s + 2.0 * gL / (3.141592653589793 * w) - 1.0) < 1e-3);
    }
    // 纯高斯峰值：sqrt(ln2/π)/γD
    CHECK(nearRel(profile(1.0, 1.0, 0.02, 0.0), std::sqrt(std::log(2.0) / 3.141592653589793) / 0.02, 1e-4));
    // 洛伦兹极限峰值：1/(π γL)（γD ≪ γL）
    CHECK(nearRel(profile(0.0, 0.0, 1e-4, 0.1), 1.0 / (3.141592653589793 * 0.1), 2e-3));
    // 非法宽度
    CHECK(profile(0.0, 0.0, 0.0, 0.1) == 0.0);
    CHECK(profile(0.0, 0.0, -1.0, 0.1) == 0.0);
}

void testWidthsAndConcentration()
{
    std::printf("多普勒 / 洛伦兹宽度、积分面积浓度\n");
    // CH4 6046.9636 cm⁻¹、296 K、16.0313 amu：参考值由 numpy 按同一公式算出
    CHECK(nearRel(dopplerHwhm(6046.9636, 296.0, 16.0313), 0.009305140976827754, 1e-6));
    CHECK(dopplerHwhm(6046.9636, 0.0, 16.0313) == 0.0);
    CHECK(dopplerHwhm(6046.9636, 296.0, 0.0) == 0.0);
    // 参考温度、1 atm：γL = γref
    CHECK(nearRel(lorentzHwhm(0.07, 0.75, 101325.0, 296.0), 0.07, 1e-12));
    // 半个大气压、592 K、n = 0.5：0.07·0.5·sqrt(0.5)
    CHECK(nearRel(lorentzHwhm(0.07, 0.5, 50662.5, 592.0), 0.07 * 0.5 * std::sqrt(0.5), 1e-12));
    CHECK(lorentzHwhm(0.07, 0.75, 101325.0, 0.0) == 0.0);

    // 296 K、1 atm 时总数密度 2.4793715795194085e19 cm⁻³（numpy 参考）
    // 2 ppm、S = 1e-20 → A = 2e-6·N_tot·S
    const double S = 1e-20;
    const double a = areaFromConcentrationPpm(2.0, S, 296.0, 101325.0);
    CHECK(nearRel(a, 2e-6 * 2.4793715795194085e19 * S, 1e-9));
    CHECK(nearRel(concentrationPpmFromArea(a, S, 296.0, 101325.0), 2.0, 1e-12));
    // 压力减半、面积不变：浓度加倍
    CHECK(nearRel(concentrationPpmFromArea(a, S, 296.0, 50662.5), 4.0, 1e-12));
    // 非法参数返回 0
    CHECK(concentrationPpmFromArea(a, 0.0, 296.0, 101325.0) == 0.0);
    CHECK(concentrationPpmFromArea(a, S, 0.0, 101325.0) == 0.0);
    CHECK(concentrationPpmFromArea(a, S, 296.0, 0.0) == 0.0);
    CHECK(concentrationPpmFromArea(std::nan(""), S, 296.0, 101325.0) == 0.0);
}

struct Synth {
    std::vector<double> nu, y;
};

Synth makeLine(int n, double nuLo, double nuHi, double area, double nu0, double gD, double gL,
               double b0, double b1, double noise, uint64_t seed)
{
    Synth s;
    Noise rng(seed);
    const double ref = 0.5 * (nuLo + nuHi);
    for (int i = 0; i < n; ++i) {
        const double v = nuLo + (nuHi - nuLo) * i / (n - 1);
        s.nu.push_back(v);
        s.y.push_back(area * profile(v, nu0, gD, gL) + b0 + b1 * (v - ref) + noise * rng.gauss());
    }
    return s;
}

void testFitNoiseless()
{
    std::printf("无噪声 Voigt 拟合\n");
    // 吸收系数量级：峰值 ~1e-7 cm⁻¹，基线 ~1e-8 cm⁻¹
    const double area = 2e-9, nu0 = 6046.9636, gD = 0.0093, gL = 0.012;
    const Synth s = makeLine(401, 6046.8, 6047.1, area, nu0, gD, gL, 3e-8, 2e-8, 0.0, 1);
    VoigtFitResult r = fitVoigt(s.nu.data(), s.y.data(), 401);
    CHECK(r.ok);
    CHECK(r.converged);
    CHECK(nearRel(r.area, area, 1e-4));
    CHECK(std::fabs(r.center - nu0) < 1e-6);
    CHECK(nearRel(r.gammaD, gD, 1e-3));
    CHECK(nearRel(r.gammaL, gL, 1e-3));
    CHECK(nearRel(r.b0, 3e-8, 1e-4));
    CHECK(nearRel(r.b1, 2e-8, 1e-3));
    CHECK(r.r2 > 0.999999);
    CHECK(r.model.size() == 401u && r.residual.size() == 401u);
    std::printf("  迭代 %d 次，A=%.6e，ν0=%.7f，γD=%.6f，γL=%.6f\n", r.iterations, r.area, r.center, r.gammaD,
                r.gammaL);

    // 频率轴递减同样可以拟合
    Synth d = s;
    std::vector<double> nuR(d.nu.rbegin(), d.nu.rend()), yR(d.y.rbegin(), d.y.rend());
    VoigtFitResult rr = fitVoigt(nuR.data(), yR.data(), 401);
    CHECK(rr.ok);
    CHECK(nearRel(rr.area, area, 1e-4));

    // 固定多普勒宽度（由温度和分子质量算出）
    VoigtFitOptions o;
    o.fixGammaD = true;
    o.gammaD = gD;
    VoigtFitResult rf = fitVoigt(s.nu.data(), s.y.data(), 401, o);
    CHECK(rf.ok);
    CHECK(rf.gammaD == gD);
    CHECK(nearRel(rf.area, area, 1e-4));
    CHECK(nearRel(rf.gammaL, gL, 1e-3));

    // 纯高斯线（γL = 0）：γL 应收敛到 ~0，面积正确
    const Synth g = makeLine(301, -1.0, 1.0, 1.0, 0.1, 0.15, 0.0, 0.0, 0.0, 0.0, 2);
    VoigtFitOptions og;
    og.baseline = Baseline::None;
    VoigtFitResult rg = fitVoigt(g.nu.data(), g.y.data(), 301, og);
    CHECK(rg.ok);
    CHECK(nearRel(rg.area, 1.0, 1e-3));
    CHECK(rg.gammaL >= 0.0 && rg.gammaL < 2e-3);
    if (!rg.ok)
        std::printf("  纯高斯：%s，迭代 %d 次，γL=%.3e，rss=%.3e，optimality=%.3e\n", rg.why.c_str(), rg.iterations,
                    rg.gammaL, rg.rss, rg.optimality);

    // 常数基线
    const Synth c = makeLine(301, -1.0, 1.0, 0.5, -0.05, 0.08, 0.1, 0.2, 0.0, 0.0, 3);
    VoigtFitOptions oc;
    oc.baseline = Baseline::Constant;
    VoigtFitResult rc = fitVoigt(c.nu.data(), c.y.data(), 301, oc);
    CHECK(rc.ok);
    CHECK(nearRel(rc.area, 0.5, 1e-4));
    CHECK(nearRel(rc.b0, 0.2, 1e-4));
    CHECK(rc.b1 == 0.0);
}

void testFitNoisy()
{
    std::printf("带噪声 Voigt 拟合（统计一致性）\n");
    const double area = 1.0, nu0 = 0.02, gD = 0.1, gL = 0.08;
    int within = 0;
    const int trials = 40;
    double sumArea = 0.0;
    for (int t = 0; t < trials; ++t) {
        // 峰值约 3.3，噪声 0.05 → 峰值信噪比约 66
        const Synth s = makeLine(501, -1.5, 1.5, area, nu0, gD, gL, 0.1, 0.05, 0.05, 100 + static_cast<uint64_t>(t));
        VoigtFitResult r = fitVoigt(s.nu.data(), s.y.data(), 501);
        CHECK(r.ok);
        CHECK(r.areaStdErr > 0.0);
        CHECK(std::fabs(r.center - nu0) < 5.0 * r.centerStdErr + 1e-12);
        if (std::fabs(r.area - area) <= 2.0 * r.areaStdErr)
            ++within;
        sumArea += r.area;
        // 残差标准差应接近噪声
        CHECK(r.sigma > 0.04 && r.sigma < 0.06);
    }
    // 2σ 区间应覆盖约 95%；40 次里至少 32 次
    std::printf("  2σ 覆盖 %d/%d，平均面积 %.5f\n", within, trials, sumArea / trials);
    CHECK(within >= 32);
    CHECK(std::fabs(sumArea / trials - area) < 0.01);
}

void testFitBadInput()
{
    std::printf("拟合输入检查\n");
    std::vector<double> nu = {0, 1, 2, 3, 4, 5, 6, 7, 8, 9}, y(10, 0.0);
    y[5] = 1.0;
    // 点数不足（6 个自由参数至少 9 点）
    CHECK(!fitVoigt(nu.data(), y.data(), 8).ok);
    CHECK(fitVoigt(nu.data(), y.data(), 8).why == "拟合点数不足");
    CHECK(!fitVoigt(nullptr, y.data(), 10).ok);
    // 非单调
    {
        std::vector<double> bad = nu;
        bad[4] = bad[3];
        const VoigtFitResult r = fitVoigt(bad.data(), y.data(), 10);
        CHECK(!r.ok);
        CHECK(r.why == "频率轴不是严格单调");
    }
    // 非有限
    {
        std::vector<double> bad = y;
        bad[2] = std::nan("");
        const VoigtFitResult r = fitVoigt(nu.data(), bad.data(), 10);
        CHECK(!r.ok);
        CHECK(r.why == "数据含非有限值");
    }
    // 平坦数据：没有峰
    {
        std::vector<double> flat(10, 0.3);
        const VoigtFitResult r = fitVoigt(nu.data(), flat.data(), 10);
        CHECK(!r.ok);
        CHECK(r.why == "未找到吸收峰（数据不高于基线）");
    }
    // 固定宽度参数非法
    {
        VoigtFitOptions o;
        o.fixGammaD = true;
        o.gammaD = 0.0;
        CHECK(!fitVoigt(nu.data(), y.data(), 10, o).ok);
        VoigtFitOptions o2;
        o2.fixGammaL = true;
        o2.gammaL = -1.0;
        CHECK(!fitVoigt(nu.data(), y.data(), 10, o2).ok);
    }
    // 只有一个点高出的尖峰：不崩溃，结果有限
    {
        const VoigtFitResult r = fitVoigt(nu.data(), y.data(), 10);
        CHECK(std::isfinite(r.area) && std::isfinite(r.center));
    }
    // 达到迭代上限
    {
        const Synth s = makeLine(201, -1.0, 1.0, 1.0, 0.0, 0.1, 0.1, 0.0, 0.0, 0.01, 7);
        VoigtFitOptions o;
        o.maxIterations = 1;
        const VoigtFitResult r = fitVoigt(s.nu.data(), s.y.data(), 201, o);
        CHECK(!r.ok);
        CHECK(!r.converged);
    }
    // 不输出曲线
    {
        const Synth s = makeLine(201, -1.0, 1.0, 1.0, 0.0, 0.1, 0.1, 0.0, 0.0, 0.0, 8);
        VoigtFitOptions o;
        o.keepCurves = false;
        const VoigtFitResult r = fitVoigt(s.nu.data(), s.y.data(), 201, o);
        CHECK(r.ok);
        CHECK(r.model.empty() && r.residual.empty());
    }
}

// 回归（PR #36 审查 P2）：初值偏大时不能把阻尼造成的停滞当成收敛
void testFitStagnation()
{
    std::printf("初值偏大：停滞不能判为成功\n");
    // 审查给出的复现：[-1, 1] 上 401 点，A = 1e-9、ν0 = 0、γD = γL = 0.01、常数 1e-8，只给 γD 初值 0.1
    std::vector<double> nu, y;
    for (int i = 0; i < 401; ++i) {
        const double v = -1.0 + 2.0 * i / 400;
        nu.push_back(v);
        y.push_back(1e-9 * profile(v, 0.0, 0.01, 0.01) + 1e-8);
    }
    {
        VoigtFitOptions o;
        o.gammaD = 0.1;
        const VoigtFitResult r = fitVoigt(nu.data(), y.data(), 401, o);
        // 修复前：ok = true、面积 1.828e-9（偏高 83%）、R² = 0.617
        CHECK(r.ok);
        CHECK(r.converged);
        CHECK(nearRel(r.area, 1e-9, 1e-4));
        CHECK(nearRel(r.gammaD, 0.01, 1e-3));
        CHECK(r.r2 > 0.999999);
        CHECK(r.optimality <= o.optimalityTolerance);
        std::printf("  γD 初值 0.1：迭代 %d 次，A=%.6e，γD=%.6f，γL=%.6f\n", r.iterations, r.area, r.gammaD, r.gammaL);
    }
    // 各种初值：要么拟合正确，要么明确失败；不允许“成功”但结果错误
    int okCount = 0, failCount = 0;
    bool noFalseSuccess = true, failHasReason = true;
    for (double g0 : {0.001, 0.003, 0.03, 0.1, 0.3, 1.0}) {
        for (double l0 : {-1.0, 0.0, 0.1}) {
            VoigtFitOptions o;
            o.gammaD = g0;
            o.gammaL = l0;
            const VoigtFitResult r = fitVoigt(nu.data(), y.data(), 401, o);
            if (r.ok) {
                ++okCount;
                if (!nearRel(r.area, 1e-9, 1e-3) || !(r.r2 > 0.9999)) {
                    noFalseSuccess = false;
                    std::printf("  错误的成功：γD0=%g γL0=%g A=%.4e R²=%.4f\n", g0, l0, r.area, r.r2);
                }
            } else {
                ++failCount;
                if (r.why.empty() || r.converged)
                    failHasReason = false;
            }
        }
    }
    std::printf("  18 组初值：成功 %d，明确失败 %d\n", okCount, failCount);
    CHECK(noFalseSuccess);
    CHECK(failHasReason);
    // 线宽初值比真实线宽大 100 倍：必须报失败（修复前报成功）
    {
        VoigtFitOptions o;
        o.gammaD = 1.0;
        const VoigtFitResult r = fitVoigt(nu.data(), y.data(), 401, o);
        CHECK(!r.ok);
        CHECK(!r.converged);
        CHECK(r.optimality > o.optimalityTolerance);
    }
    // 正常拟合的收敛度量远小于门槛
    {
        const Synth s = makeLine(501, -1.5, 1.5, 1.0, 0.02, 0.1, 0.08, 0.1, 0.05, 0.05, 111);
        const VoigtFitResult r = fitVoigt(s.nu.data(), s.y.data(), 501);
        CHECK(r.ok);
        CHECK(r.optimality < 1e-4);
    }
}

// 回归（PR #36 Windows CI）：γL 收敛到下界 0 的谱线（纯高斯 + 微小噪声）
// 修复前：LM 先解后把 γL 投影到 0，其余参数的步子是按 γL 继续下降算的，在边界上来回锯齿，
// 残差每步只降一点点，既达不到“相对变化 < tolerance”，又不停滞，最后报“达到迭代上限”。
// 无噪声数据在 GCC 上恰好拟合到残差为 0 而掩盖了问题，MSVC 舍入不同就失败
void testFitGammaLAtBound()
{
    std::printf("γL 收敛到下界 0：纯高斯 + 微小噪声\n");
    int fails = 0, maxIt = 0;
    double worstArea = 0.0;
    for (double noise : {1e-15, 1e-12, 3e-9, 3e-5}) {
        for (int bl = 0; bl < 3; ++bl) {
            for (double l0 : {-1.0, 0.0, 1e-8, 0.01, 0.05}) {
                for (uint64_t seed = 1; seed <= 3; ++seed) {
                    const double b0 = bl == 0 ? 0.0 : 0.2;
                    const Synth s = makeLine(301, -1.0, 1.0, 1.0, 0.1, 0.15, 0.0, b0, 0.0, noise, 500 + seed);
                    VoigtFitOptions o;
                    o.baseline = bl == 0 ? Baseline::None : (bl == 1 ? Baseline::Constant : Baseline::Linear);
                    o.gammaL = l0;
                    const VoigtFitResult r = fitVoigt(s.nu.data(), s.y.data(), 301, o);
                    if (!r.ok) {
                        if (fails < 3)
                            std::printf("  噪声 %g 基线 %d γL0 %g：%s，迭代 %d 次，optimality=%.3e\n", noise, bl, l0,
                                        r.why.c_str(), r.iterations, r.optimality);
                        ++fails;
                        continue;
                    }
                    maxIt = std::max(maxIt, r.iterations);
                    worstArea = std::max(worstArea, std::fabs(r.area - 1.0));
                    CHECK(r.gammaL >= 0.0 && r.gammaL < 1e-3);
                    CHECK(r.optimality <= o.optimalityTolerance);
                }
            }
        }
    }
    std::printf("  180 组：失败 %d，最多迭代 %d 次，面积最大偏差 %.2e\n", fails, maxIt, worstArea);
    CHECK(fails == 0);
    CHECK(maxIt <= 40);
    CHECK(worstArea < 1e-3);

    // γL 起作用的下界不影响“停滞”判定：线宽初值大 100 倍仍必须报失败
    {
        const Synth s = makeLine(401, -1.0, 1.0, 1.0, 0.0, 0.01, 0.0, 0.0, 0.0, 1e-9, 9);
        VoigtFitOptions o;
        o.gammaD = 1.0;
        o.gammaL = 0.0;
        const VoigtFitResult r = fitVoigt(s.nu.data(), s.y.data(), 401, o);
        CHECK(r.ok ? nearRel(r.area, 1.0, 1e-3) : !r.why.empty());
    }
}

// 回归（PR #36 Windows CI 第 2 次）：无噪声纯高斯线拟合到残差只剩舍入误差后，不能耗尽迭代次数。
// Windows 日志：迭代 100 次，γL=3.0e-23，rss=1.4e-44，optimality=0，报“达到迭代上限”。
// 原因：残差已到舍入误差量级，但 γL 在 1e-22 量级上逐步减小，rss 每步的相对降幅仍很大，
// 永远达不到“相对变化 < tolerance”。修复：rss ≤ 1e-24·数据离差平方和时直接判为收敛。
// 舍入路径因平台而异，所以用多组中心 / 线宽 / 基线 / γL 初值，并对数据做 0～2 ulp 的确定性扰动，
// 覆盖到各平台可能落入的情形（修复前在 Linux GCC 上 864 组中有 12 组失败，签名与 Windows 日志一致）
void testFitNoiselessRoundoff()
{
    std::printf("无噪声纯高斯：残差到舍入误差量级即收敛\n");
    int total = 0, fails = 0, maxIt = 0;
    double worstArea = 0.0;
    for (int pert = 0; pert < 8; ++pert) {
        for (double c : {0.1, -0.03, 0.0, 0.27}) {
            for (double gD : {0.15, 0.07, 0.2}) {
                for (int bl = 0; bl < 3; ++bl) {
                    for (double l0 : {-1.0, 0.0, 0.01}) {
                        std::vector<double> nu, y;
                        uint64_t st = static_cast<uint64_t>(pert) * 7919u + 1u;
                        for (int i = 0; i < 301; ++i) {
                            const double v = -1.0 + 2.0 * i / 300;
                            double yy = profile(v, c, gD, 0.0) + (bl != 0 ? 0.2 : 0.0);
                            if (pert != 0) {
                                st = st * 6364136223846793005ULL + 1442695040888963407ULL;
                                const int k = static_cast<int>((st >> 33) % 5u) - 2;
                                for (int j = 0; j < std::abs(k); ++j)
                                    yy = std::nextafter(yy, k > 0 ? 1e9 : -1e9);
                            }
                            nu.push_back(v);
                            y.push_back(yy);
                        }
                        VoigtFitOptions o;
                        o.baseline = bl == 0 ? Baseline::None : (bl == 1 ? Baseline::Constant : Baseline::Linear);
                        o.gammaL = l0;
                        const VoigtFitResult r = fitVoigt(nu.data(), y.data(), 301, o);
                        ++total;
                        if (!r.ok) {
                            if (fails < 3)
                                std::printf("  扰动 %d ν0 %g γD %g 基线 %d γL0 %g：%s，迭代 %d 次，γL=%.3e，rss=%.3e\n",
                                            pert, c, gD, bl, l0, r.why.c_str(), r.iterations, r.gammaL, r.rss);
                            ++fails;
                            continue;
                        }
                        maxIt = std::max(maxIt, r.iterations);
                        worstArea = std::max(worstArea, std::fabs(r.area - 1.0));
                        CHECK(r.converged);
                        CHECK(r.gammaL >= 0.0 && r.gammaL < 1e-6);
                        CHECK(std::fabs(r.center - c) < 1e-6);
                    }
                }
            }
        }
    }
    std::printf("  %d 组：失败 %d，最多迭代 %d 次，面积最大偏差 %.2e\n", total, fails, maxIt, worstArea);
    CHECK(total == 864);
    CHECK(fails == 0);
    CHECK(maxIt <= 40);
    CHECK(worstArea < 1e-6);
}

void testStitch()
{
    std::printf("多周期谱线拼接\n");
    // 三个扫描周期，频率范围部分重叠、顺序打乱，每周期内点距 0.01，格宽 0.05
    std::vector<std::vector<SpectrumPoint>> periods(3);
    for (int p = 0; p < 3; ++p) {
        const double start = 0.1 * p;  // 0.0 / 0.1 / 0.2
        for (int i = 29; i >= 0; --i) {  // 倒序写入
            const double v = start + 0.01 * i + 0.002;
            periods[static_cast<size_t>(p)].push_back({v, 2.0 * v + (p == 1 ? 0.01 : -0.01)});
        }
    }
    int skipped = -1;
    std::string why = "x";
    auto out = stitchSpectra(periods, 0.05, &skipped, &why);
    CHECK(skipped == 0);
    CHECK(why.empty());
    CHECK(!out.empty());
    int total = 0;
    bool sorted = true, linear = true;
    for (size_t i = 0; i < out.size(); ++i) {
        total += out[i].count;
        if (i > 0 && !(out[i].nu > out[i - 1].nu))
            sorted = false;
        // 格内 y ≈ 2ν（各周期偏移 ±0.01，混合格可能偏一点）
        if (std::fabs(out[i].y - 2.0 * out[i].nu) > 0.011)
            linear = false;
    }
    CHECK(total == 90);
    CHECK(sorted);
    CHECK(linear);
    // 第一个格只有周期 0 的 5 个点（ν = 0.002 … 0.042）
    CHECK(out.front().count == 5);
    CHECK(std::fabs(out.front().nu - 0.022) < 1e-12);
    CHECK(std::fabs(out.front().y - (2.0 * 0.022 - 0.01)) < 1e-12);
    CHECK(out.front().stddev > 0.0);
    // 范围 0.002 … 0.492：共 10 个格
    CHECK(out.size() == 10u);

    // 非有限点跳过并计数
    std::vector<std::vector<SpectrumPoint>> withNan = {{{0.0, 1.0}, {std::nan(""), 2.0}, {0.01, std::nan("")}, {0.02, 3.0}}};
    out = stitchSpectra(withNan, 1.0, &skipped);
    CHECK(skipped == 2);
    CHECK(out.size() == 1u);
    CHECK(out[0].count == 2);
    CHECK(std::fabs(out[0].y - 2.0) < 1e-12);

    // 单点格标准差为 0
    out = stitchSpectra({{{0.0, 1.0}, {5.0, 3.0}}}, 1.0);
    CHECK(out.size() == 2u && out[0].stddev == 0.0 && out[1].stddev == 0.0);

    // 格宽非法
    out = stitchSpectra(periods, 0.0, &skipped, &why);
    CHECK(out.empty());
    CHECK(why == "拼接格宽必须大于 0");
    CHECK(stitchSpectra(periods, std::nan("")).empty());
    // 空输入
    CHECK(stitchSpectra({}, 0.1).empty());
    CHECK(stitchSpectra({{}, {}}, 0.1).empty());
}

void testEndToEnd()
{
    std::printf("端到端：合成吸收谱 → 拼接 → 拟合 → 浓度\n");
    // 2 ppm、S = 1.5e-21 cm/molecule、296 K、1 atm；γD 由温度质量算出，γL = 0.06 cm⁻¹/atm
    const double T = 296.0, p = 101325.0, S = 1.5e-21, ppm = 2.0;
    const double nu0 = 6046.9636;
    const double gD = dopplerHwhm(nu0, T, 16.0313);
    const double gL = lorentzHwhm(0.06, 0.75, p, T);
    const double area = areaFromConcentrationPpm(ppm, S, T, p);
    const double peak = area * profile(nu0, nu0, gD, gL);
    std::printf("  γD=%.5f γL=%.5f A=%.4e 峰值 α=%.3e cm⁻¹\n", gD, gL, area, peak);

    // 4 个扫描周期，每周期 300 点，各自起点略有错开，噪声为峰值的 1%
    Noise rng(42);
    std::vector<std::vector<SpectrumPoint>> periods(4);
    for (int k = 0; k < 4; ++k) {
        const double lo = nu0 - 0.4 + 0.0007 * k, hi = nu0 + 0.4 - 0.0005 * k;
        for (int i = 0; i < 300; ++i) {
            const double v = lo + (hi - lo) * i / 299;
            const double a = area * profile(v, nu0, gD, gL) + 1e-9 + 5e-10 * (v - nu0) + 0.01 * peak * rng.gauss();
            periods[static_cast<size_t>(k)].push_back({v, a});
        }
    }
    const auto st = stitchSpectra(periods, 0.004);
    std::vector<double> nu, y;
    for (const auto &s : st) {
        nu.push_back(s.nu);
        y.push_back(s.y);
    }
    VoigtFitOptions o;
    o.fixGammaD = true;
    o.gammaD = gD;
    const VoigtFitResult r = fitVoigt(nu.data(), y.data(), static_cast<int>(nu.size()), o);
    CHECK(r.ok);
    const double c = concentrationPpmFromArea(r.area, S, T, p);
    std::printf("  拼接后 %zu 点，拟合 γL=%.5f，浓度 %.4f ppm（真值 %.1f）\n", nu.size(), r.gammaL, c, ppm);
    CHECK(std::fabs(c - ppm) < 0.02 * ppm);
    CHECK(std::fabs(r.center - nu0) < 2e-4);
    CHECK(nearRel(r.gammaL, gL, 0.05));
}

} // namespace

int main()
{
    testVoigtK();
    testProfileNormalization();
    testWidthsAndConcentration();
    testFitNoiseless();
    testFitNoisy();
    testFitBadInput();
    testFitStagnation();
    testFitGammaLAtBound();
    testFitNoiselessRoundoff();
    testStitch();
    testEndToEnd();
    std::printf("%d 项检查，%d 项失败\n", g_checks, g_failed);
    return g_failed == 0 ? 0 : 1;
}
