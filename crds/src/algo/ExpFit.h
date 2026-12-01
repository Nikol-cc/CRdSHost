// 衰荡曲线非线性最小二乘拟合（规格书 3.6-1）
// 模型 y(t) = A·exp(-t/τ) + B，Levenberg–Marquardt，自实现，无第三方依赖
#pragma once

#include <string>
#include <vector>

namespace crds {

struct FitOptions {
    int maxIterations = 60;
    double tolerance = 1e-10;   // 相对残差平方和变化
    bool fitBaseline = true;    // false 时 B 固定为 fixedBaseline
    double fixedBaseline = 0.0;
    bool keepCurves = true;     // 是否输出 model / residual 数组（显示用）
};

struct FitResult {
    bool ok = false;
    double A = 0.0;          // V
    double tau = 0.0;        // s
    double B = 0.0;          // V
    double r2 = 0.0;         // 决定系数
    double rss = 0.0;        // 残差平方和
    double sigma = 0.0;      // 残差标准差 V
    double snr = 0.0;        // A / sigma
    double tauStdErr = 0.0;  // τ 的标准误（由协方差矩阵估计）s
    int iterations = 0;
    bool converged = false;  // 达到迭代上限仍未收敛时为 false，此时 ok 也为 false
    int points = 0;
    std::vector<float> model;
    std::vector<float> residual;
    std::string why;
};

// y 为拟合区间内的数据，第 0 点对应 t = 0
FitResult fitExponential(const float *y, int n, double dt, const FitOptions &opt = FitOptions());

} // namespace crds
