// Voigt 线型、Voigt 拟合、多周期谱线拼接、积分面积算浓度（规格书 3.6-2、3.6-3；方案 004 S2.5a）
// 纯 C++17，不依赖 Qt 和第三方库
//
// 单位约定：频率轴用波数 cm⁻¹；吸收系数 α 用 cm⁻¹；积分面积 ∫α dν 用 cm⁻²；
// 线强 S 用 cm/molecule（HITRAN 约定）；温度 K；压力 Pa
#pragma once

#include <string>
#include <vector>

namespace crds {
namespace voigt {

// Faddeeva 函数 w(z) 的实部 K(x, y)（Voigt 函数），y ≥ 0
// Humlíček 1982 W4 四区有理近似，相对精度约 1e-4
double voigtK(double x, double y);

// 面积归一化的 Voigt 线型 V(ν)，∫V dν = 1，单位 1/cm⁻¹
// gammaD：多普勒（高斯）半高半宽 HWHM，必须 > 0；gammaL：洛伦兹 HWHM，≥ 0
double profile(double nu, double nu0, double gammaD, double gammaL);

// 多普勒 HWHM（cm⁻¹）：γD = ν0/c · sqrt(2 ln2 · kB T / m)
double dopplerHwhm(double nu0_cm, double temperature_K, double mass_amu);

// 压力展宽洛伦兹 HWHM（cm⁻¹）：γL = γref · (p / 1 atm) · (Tref / T)^n，Tref = 296 K
// gammaRef_cm_per_atm：参考温度下的展宽系数（HITRAN γair / γself）
double lorentzHwhm(double gammaRef_cm_per_atm, double tempExponent, double pressure_Pa, double temperature_K);

// 积分面积算浓度（ppm，体积分数 × 1e6）
// 分子数密度 N = A / S（molecule/cm³）；总数密度 N_tot = p / (kB T)
// 线强 S 必须是测量温度下的值（温度修正由气体标定库负责，S2.5b）
// 参数非法（S ≤ 0、T ≤ 0、p ≤ 0）时返回 0
double concentrationPpmFromArea(double area_cm2, double lineStrength_cm_per_molecule,
                                double temperature_K, double pressure_Pa);

// 浓度（ppm）→ 积分面积（cm⁻²），concentrationPpmFromArea 的反函数，仿真和测试用
double areaFromConcentrationPpm(double ppm, double lineStrength_cm_per_molecule,
                                double temperature_K, double pressure_Pa);

// ---- 拟合 ----
// 模型 y(ν) = A·V(ν; ν0, γD, γL) + b0 + b1·(ν − νc)，νc 为数据频率中点
enum class Baseline { None, Constant, Linear };

struct VoigtFitOptions {
    int maxIterations = 100;
    double tolerance = 1e-10;     // 相对残差平方和变化
    double optimalityTolerance = 1e-3; // 收敛判据：在结束点做一步 Gauss–Newton，预测残差平方和还能下降的比例上限
    Baseline baseline = Baseline::Linear;
    bool fixGammaD = false;       // 多普勒宽度由温度和分子质量算出时固定
    double gammaD = 0.0;          // fixGammaD 时使用；否则 > 0 作为初值，≤ 0 自动估计
    bool fixGammaL = false;
    double gammaL = -1.0;         // fixGammaL 时使用（≥ 0）；否则 ≥ 0 作为初值，< 0 自动估计
    bool keepCurves = true;       // 输出 model / residual
};

struct VoigtFitResult {
    bool ok = false;
    bool converged = false;
    double area = 0.0;        // A，cm⁻²（y 为 α 时）
    double center = 0.0;      // ν0
    double gammaD = 0.0;      // 多普勒 HWHM
    double gammaL = 0.0;      // 洛伦兹 HWHM
    double b0 = 0.0, b1 = 0.0;
    double nuRef = 0.0;       // 基线斜率的参考频率 νc
    double peak = 0.0;        // 线型峰值 A·V(ν0)
    double areaStdErr = 0.0;  // A 的标准误（协方差矩阵估计）
    double centerStdErr = 0.0;
    double r2 = 0.0;
    double rss = 0.0;
    double sigma = 0.0;       // 残差标准差
    double optimality = 0.0;  // 结束点的收敛度量：Gauss–Newton 预测残差平方和还能下降的比例（极小值处为 0）
    int iterations = 0;
    int points = 0;
    std::vector<double> model;
    std::vector<double> residual;
    std::string why;
};

// nu 必须严格单调（递增或递减均可）且全部有限；y 中非有限值视为输入错误
// 只有结束点确实是极小值（optimality ≤ optimalityTolerance）才算收敛；残差不再下降但线性模型
// 预测仍可明显下降（阻尼过大、约束或初值很差造成的停滞）时返回 ok = false，不给出“成功”的错误结果
VoigtFitResult fitVoigt(const double *nu, const double *y, int n,
                        const VoigtFitOptions &opt = VoigtFitOptions());

// ---- 多周期谱线拼接 ----
// 波长扫描时每个扫描周期得到一段 (ν, y)，各段 ν 范围可以不同、可以重叠、顺序任意
// 按 binWidth 把所有点分到等宽频率格里取平均，输出按 ν 递增排列（空格子不输出）
struct SpectrumPoint {
    double nu = 0.0;
    double y = 0.0;
};

struct StitchedPoint {
    double nu = 0.0;   // 格内各点 ν 的平均
    double y = 0.0;    // 格内各点 y 的平均
    double stddev = 0.0; // 格内 y 的样本标准差（只有 1 点时为 0）
    int count = 0;
};

// binWidth ≤ 0 或非有限时返回空并写 why；非有限的点跳过（计入 *skipped）
std::vector<StitchedPoint> stitchSpectra(const std::vector<std::vector<SpectrumPoint>> &periods,
                                         double binWidth, int *skipped = nullptr,
                                         std::string *why = nullptr);

} // namespace voigt
} // namespace crds
