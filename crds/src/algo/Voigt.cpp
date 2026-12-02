#include "Voigt.h"

#include <algorithm>
#include <cmath>
#include <complex>
#include <limits>

namespace crds {
namespace voigt {

namespace {

constexpr double kLn2 = 0.69314718055994530942;
constexpr double kPi = 3.14159265358979323846;
constexpr double kBoltzmann = 1.380649e-23;     // J/K
constexpr double kAmu = 1.66053906660e-27;      // kg
constexpr double kC_m = 2.99792458e8;           // m/s
constexpr double kAtm_Pa = 101325.0;
constexpr double kTref_K = 296.0;
constexpr int kMaxParams = 6;  // A, ν0, γD, γL, b0, b1

// 解 m×m 线性方程组（m ≤ 6），部分主元高斯消元；奇异时返回 false
bool solve(double a[kMaxParams][kMaxParams], double b[kMaxParams], int m, double x[kMaxParams])
{
    for (int c = 0; c < m; ++c) {
        int piv = c;
        for (int r = c + 1; r < m; ++r)
            if (std::fabs(a[r][c]) > std::fabs(a[piv][c]))
                piv = r;
        if (!(std::fabs(a[piv][c]) > 1e-300))
            return false;
        if (piv != c) {
            for (int k = 0; k < m; ++k)
                std::swap(a[c][k], a[piv][k]);
            std::swap(b[c], b[piv]);
        }
        for (int r = c + 1; r < m; ++r) {
            const double f = a[r][c] / a[c][c];
            for (int k = c; k < m; ++k)
                a[r][k] -= f * a[c][k];
            b[r] -= f * b[c];
        }
    }
    for (int r = m - 1; r >= 0; --r) {
        double s = b[r];
        for (int k = r + 1; k < m; ++k)
            s -= a[r][k] * x[k];
        x[r] = s / a[r][r];
        if (!std::isfinite(x[r]))
            return false;
    }
    return true;
}

double medianOf(std::vector<double> v)
{
    if (v.empty())
        return 0.0;
    const size_t h = v.size() / 2;
    std::nth_element(v.begin(), v.begin() + static_cast<std::ptrdiff_t>(h), v.end());
    return v[h];
}

// 参数下标
enum { kA = 0, kNu0 = 1, kGD = 2, kGL = 3, kB0 = 4, kB1 = 5 };

struct Model {
    double nuRef = 0.0;
    double operator()(const double p[kMaxParams], double nu) const
    {
        return p[kA] * profile(nu, p[kNu0], p[kGD], p[kGL]) + p[kB0] + p[kB1] * (nu - nuRef);
    }
};

double rssOf(const Model &f, const double p[kMaxParams], const double *nu, const double *y, int n)
{
    double s = 0.0;
    for (int i = 0; i < n; ++i) {
        const double r = y[i] - f(p, nu[i]);
        s += r * r;
    }
    return s;
}

// 雅可比一行：A、b0、b1 解析求导；ν0、γD、γL 用中心差分（步长相对线宽）
void jacobianRow(const Model &f, const double p[kMaxParams], double nu, double j[kMaxParams])
{
    const double v = profile(nu, p[kNu0], p[kGD], p[kGL]);
    j[kA] = v;
    j[kB0] = 1.0;
    j[kB1] = nu - f.nuRef;
    const double width = p[kGD] + p[kGL];
    const double h = 1e-5 * width;
    j[kNu0] = p[kA] * (profile(nu, p[kNu0] + h, p[kGD], p[kGL]) - profile(nu, p[kNu0] - h, p[kGD], p[kGL])) / (2 * h);
    {
        // γD > 0：步长不超过 γD 的一半，避免差分越界
        const double hd = std::min(h, 0.5 * p[kGD]);
        j[kGD] = p[kA] * (profile(nu, p[kNu0], p[kGD] + hd, p[kGL]) - profile(nu, p[kNu0], p[kGD] - hd, p[kGL])) / (2 * hd);
    }
    if (p[kGL] > h) {
        j[kGL] = p[kA] * (profile(nu, p[kNu0], p[kGD], p[kGL] + h) - profile(nu, p[kNu0], p[kGD], p[kGL] - h)) / (2 * h);
    } else {
        // γL 贴近 0：用前向差分
        j[kGL] = p[kA] * (profile(nu, p[kNu0], p[kGD], p[kGL] + h) - v) / h;
    }
}

} // namespace

double voigtK(double x, double y)
{
    if (!std::isfinite(x) || !std::isfinite(y))
        return std::numeric_limits<double>::quiet_NaN();
    if (y < 0.0)
        y = 0.0;
    // K(x, y) 关于 x 偶对称：统一用 |x| 计算，结果严格对称，不依赖各平台复数运算的舍入
    x = std::fabs(x);
    using C = std::complex<double>;
    const C t(y, -x);
    const double s = std::fabs(x) + y;
    C w;
    if (s >= 15.0) {
        // 区域 I
        w = t * 0.5641896 / (0.5 + t * t);
    } else if (s >= 5.5) {
        // 区域 II
        const C u = t * t;
        w = t * (1.410474 + u * 0.5641896) / (0.75 + u * (3.0 + u));
    } else if (y >= 0.195 * std::fabs(x) - 0.176) {
        // 区域 III
        w = (16.4955 + t * (20.20933 + t * (11.96482 + t * (3.778987 + t * 0.5642236))))
            / (16.4955 + t * (38.82363 + t * (39.27121 + t * (21.69274 + t * (6.699398 + t)))));
    } else {
        // 区域 IV
        const C u = t * t;
        const C num = t * (36183.31 - u * (3321.9905 - u * (1540.787 - u * (219.0313 - u * (35.76683 - u * (1.320522 - u * 0.56419))))));
        const C den = 32066.6 - u * (24322.84 - u * (9022.228 - u * (2186.181 - u * (364.2191 - u * (61.57037 - u * (1.841439 - u))))));
        w = std::exp(u) - num / den;
    }
    return w.real();
}

double profile(double nu, double nu0, double gammaD, double gammaL)
{
    if (!(gammaD > 0.0))
        return 0.0;
    const double sl = std::sqrt(kLn2);
    const double x = sl * (nu - nu0) / gammaD;
    const double y = sl * std::max(0.0, gammaL) / gammaD;
    return std::sqrt(kLn2 / kPi) / gammaD * voigtK(x, y);
}

double dopplerHwhm(double nu0_cm, double temperature_K, double mass_amu)
{
    if (!(nu0_cm > 0.0) || !(temperature_K > 0.0) || !(mass_amu > 0.0))
        return 0.0;
    return nu0_cm / kC_m * std::sqrt(2.0 * kLn2 * kBoltzmann * temperature_K / (mass_amu * kAmu));
}

double lorentzHwhm(double gammaRef_cm_per_atm, double tempExponent, double pressure_Pa, double temperature_K)
{
    if (!(gammaRef_cm_per_atm >= 0.0) || !(pressure_Pa >= 0.0) || !(temperature_K > 0.0))
        return 0.0;
    return gammaRef_cm_per_atm * (pressure_Pa / kAtm_Pa) * std::pow(kTref_K / temperature_K, tempExponent);
}

namespace {
// 总分子数密度 molecule/cm³
double totalNumberDensity(double temperature_K, double pressure_Pa)
{
    return pressure_Pa / (kBoltzmann * temperature_K) * 1e-6;
}
} // namespace

double concentrationPpmFromArea(double area_cm2, double lineStrength, double temperature_K, double pressure_Pa)
{
    if (!(lineStrength > 0.0) || !(temperature_K > 0.0) || !(pressure_Pa > 0.0) || !std::isfinite(area_cm2))
        return 0.0;
    const double n = area_cm2 / lineStrength;
    return n / totalNumberDensity(temperature_K, pressure_Pa) * 1e6;
}

double areaFromConcentrationPpm(double ppm, double lineStrength, double temperature_K, double pressure_Pa)
{
    if (!(lineStrength > 0.0) || !(temperature_K > 0.0) || !(pressure_Pa > 0.0) || !std::isfinite(ppm))
        return 0.0;
    return ppm * 1e-6 * totalNumberDensity(temperature_K, pressure_Pa) * lineStrength;
}

VoigtFitResult fitVoigt(const double *nu, const double *y, int n, const VoigtFitOptions &opt)
{
    VoigtFitResult res;
    res.points = n;

    // ---- 自由参数 ----
    bool freeP[kMaxParams] = {true, true, !opt.fixGammaD, !opt.fixGammaL,
                              opt.baseline != Baseline::None, opt.baseline == Baseline::Linear};
    int idx[kMaxParams];
    int m = 0;
    for (int k = 0; k < kMaxParams; ++k)
        if (freeP[k])
            idx[m++] = k;

    if (!nu || !y || n < m + 3) {
        res.why = "拟合点数不足";
        return res;
    }
    if (opt.fixGammaD && !(opt.gammaD > 0.0 && std::isfinite(opt.gammaD))) {
        res.why = "固定多普勒宽度时 gammaD 必须大于 0";
        return res;
    }
    if (opt.fixGammaL && !(opt.gammaL >= 0.0 && std::isfinite(opt.gammaL))) {
        res.why = "固定洛伦兹宽度时 gammaL 必须不小于 0";
        return res;
    }
    for (int i = 0; i < n; ++i) {
        if (!std::isfinite(nu[i]) || !std::isfinite(y[i])) {
            res.why = "数据含非有限值";
            return res;
        }
    }
    const double dir = nu[n - 1] > nu[0] ? 1.0 : -1.0;
    for (int i = 1; i < n; ++i) {
        if (!((nu[i] - nu[i - 1]) * dir > 0.0)) {
            res.why = "频率轴不是严格单调";
            return res;
        }
    }
    const double nuMin = std::min(nu[0], nu[n - 1]);
    const double nuMax = std::max(nu[0], nu[n - 1]);
    const double span = nuMax - nuMin;

    Model f;
    f.nuRef = 0.5 * (nuMin + nuMax);

    // ---- 初值：两端估基线，峰值位置估中心，半高宽估线宽 ----
    double p[kMaxParams] = {};
    {
        const int edge = std::max(3, n / 10);
        std::vector<double> l(y, y + edge), r(y + n - edge, y + n);
        double nl = 0.0, nr = 0.0;
        for (int i = 0; i < edge; ++i) {
            nl += nu[i];
            nr += nu[n - 1 - i];
        }
        nl /= edge;
        nr /= edge;
        const double el = medianOf(l), er = medianOf(r);
        if (opt.baseline == Baseline::Linear) {
            p[kB1] = (er - el) / (nr - nl);
            p[kB0] = el + p[kB1] * (f.nuRef - nl);
        } else if (opt.baseline == Baseline::Constant) {
            std::vector<double> both(l);
            both.insert(both.end(), r.begin(), r.end());
            p[kB0] = medianOf(both);
        }
    }
    int ip = 0;
    double peak = -std::numeric_limits<double>::infinity();
    for (int i = 0; i < n; ++i) {
        const double d = y[i] - (p[kB0] + p[kB1] * (nu[i] - f.nuRef));
        if (d > peak) {
            peak = d;
            ip = i;
        }
    }
    if (!(peak > 0.0)) {
        res.why = "未找到吸收峰（数据不高于基线）";
        return res;
    }
    double hwhm = 0.0;
    {
        auto base = [&](int i) { return p[kB0] + p[kB1] * (nu[i] - f.nuRef); };
        double left = std::numeric_limits<double>::quiet_NaN(), right = left;
        for (int i = ip; i > 0; --i) {
            const double d0 = y[i] - base(i), d1 = y[i - 1] - base(i - 1);
            if (d1 < 0.5 * peak) {
                const double t = (d0 - 0.5 * peak) / (d0 - d1);
                left = nu[i] + t * (nu[i - 1] - nu[i]);
                break;
            }
        }
        for (int i = ip; i < n - 1; ++i) {
            const double d0 = y[i] - base(i), d1 = y[i + 1] - base(i + 1);
            if (d1 < 0.5 * peak) {
                const double t = (d0 - 0.5 * peak) / (d0 - d1);
                right = nu[i] + t * (nu[i + 1] - nu[i]);
                break;
            }
        }
        const double hl = std::isfinite(left) ? std::fabs(nu[ip] - left) : 0.0;
        const double hr = std::isfinite(right) ? std::fabs(right - nu[ip]) : 0.0;
        if (hl > 0.0 && hr > 0.0)
            hwhm = 0.5 * (hl + hr);
        else
            hwhm = std::max(hl, hr);
        if (!(hwhm > 0.0))
            hwhm = span / 4.0;
        // 至少一个采样间隔，避免初值比点距还窄
        hwhm = std::max(hwhm, span / std::max(1, n - 1));
    }
    p[kNu0] = nu[ip];
    if (opt.fixGammaD)
        p[kGD] = opt.gammaD;
    else
        p[kGD] = opt.gammaD > 0.0 ? opt.gammaD : hwhm / 1.6;
    if (opt.fixGammaL)
        p[kGL] = opt.gammaL;
    else if (opt.gammaL >= 0.0)
        p[kGL] = opt.gammaL;
    else if (opt.fixGammaD)
        p[kGL] = std::max(0.1 * hwhm, hwhm - p[kGD]);
    else
        p[kGL] = hwhm / 1.6;
    {
        const double v0 = profile(p[kNu0], p[kNu0], p[kGD], p[kGL]);
        p[kA] = v0 > 0.0 ? peak / v0 : 0.0;
    }

    // ---- Levenberg–Marquardt ----
    // 数据离差平方和：残差已到舍入误差量级（无噪声数据完全拟合）时收敛度量没有意义
    double tss = 0.0;
    {
        double mean = 0.0;
        for (int i = 0; i < n; ++i)
            mean += y[i];
        mean /= n;
        for (int i = 0; i < n; ++i)
            tss += (y[i] - mean) * (y[i] - mean);
    }
    // 在 p 处累加 JᵀJ、Jᵀr
    auto buildNormal = [&](double JTJ[kMaxParams][kMaxParams], double JTr[kMaxParams]) {
        for (int a = 0; a < m; ++a) {
            JTr[a] = 0.0;
            for (int b = 0; b < m; ++b)
                JTJ[a][b] = 0.0;
        }
        for (int i = 0; i < n; ++i) {
            double j[kMaxParams];
            jacobianRow(f, p, nu[i], j);
            const double r = y[i] - f(p, nu[i]);
            for (int a = 0; a < m; ++a) {
                JTr[a] += j[idx[a]] * r;
                for (int b = a; b < m; ++b)
                    JTJ[a][b] += j[idx[a]] * j[idx[b]];
            }
        }
        for (int a = 0; a < m; ++a)
            for (int b = 0; b < a; ++b)
                JTJ[a][b] = JTJ[b][a];
    };
    // γL 在自由参数中的下标（不自由时为 -1）
    int gl = -1;
    for (int a = 0; a < m; ++a)
        if (idx[a] == kGL)
            gl = a;
    // 解二次模型的一步 A·d = g（A 为 JᵀJ，可带阻尼），并满足 γL + dγL ≥ 0：
    // 无约束的解会让 γL 变负时，γL 这一分量固定为走到 0（dγL = −γL），其余参数在此条件下重新求解。
    // 不能先解再把 γL 投影到 0：那样其余参数的步长是按 γL 继续下降算的，投影后步子变差，
    // 在 γL = 0 的边界上来回锯齿、收敛极慢（PR #36：纯高斯线在 Windows 上因此达不到收敛判据）
    auto boundedStep = [&](const double A[kMaxParams][kMaxParams], const double g[kMaxParams], double d[kMaxParams]) {
        double M[kMaxParams][kMaxParams], b[kMaxParams];
        for (int r = 0; r < m; ++r) {
            for (int c = 0; c < m; ++c)
                M[r][c] = A[r][c];
            b[r] = g[r];
            d[r] = 0.0;
        }
        if (!solve(M, b, m, d))
            return false;
        if (gl < 0 || !(p[kGL] + d[gl] < 0.0))
            return true;
        const double dgl = -p[kGL];
        int sub[kMaxParams];
        int k = 0;
        for (int a = 0; a < m; ++a)
            if (a != gl)
                sub[k++] = a;
        double x[kMaxParams] = {};
        for (int r = 0; r < k; ++r) {
            for (int c = 0; c < k; ++c)
                M[r][c] = A[sub[r]][sub[c]];
            b[r] = g[sub[r]] - A[sub[r]][gl] * dgl;
        }
        if (!solve(M, b, k, x))
            return false;
        for (int r = 0; r < k; ++r)
            d[sub[r]] = x[r];
        d[gl] = dgl;
        return true;
    };
    // 收敛度量：在当前点做一步完整的 Gauss–Newton（满足 γL ≥ 0），线性模型预测还能让残差平方和
    // 下降的比例 (2dᵀJᵀr − dᵀJᵀJd) / rss；真正的极小值处为 0（γL 贴在 0 且还想往负方向走时，
    // 该约束起作用，γL 固定在 0 后其余参数已是最优，同样为 0），阻尼过大造成的停滞处仍然很大
    // 残差平方和已到舍入误差量级（不超过数据离差平方和的 1e-24，即残差约为数据幅度的 1e-12）：
    // 模型已与数据吻合到浮点精度，本身就是收敛。这时相对变化 (rss − newRss)/rss 只是舍入噪声，
    // 可能每步都“降一大截”（例如 γL 在 1e-22 量级上逐步减小），永远达不到“相对变化 < tolerance”，
    // 必须单独判定（PR #36：无噪声纯高斯线在 Windows 上因此耗尽迭代次数）
    auto negligible = [&](double rssNow) { return !(rssNow > 1e-24 * tss); };
    auto optimalityOf = [&](const double JTJ[kMaxParams][kMaxParams], const double JTr[kMaxParams], double rssNow) {
        if (negligible(rssNow))
            return 0.0;
        double d[kMaxParams] = {};
        if (!boundedStep(JTJ, JTr, d))
            return std::numeric_limits<double>::infinity();
        double pred = 0.0;
        for (int r = 0; r < m; ++r) {
            pred += 2.0 * d[r] * JTr[r];
            for (int c = 0; c < m; ++c)
                pred -= d[r] * JTJ[r][c] * d[c];
        }
        return std::max(0.0, pred) / rssNow;
    };

    double rss = rssOf(f, p, nu, y, n);
    double lambda = 1e-3;
    int it = 0;
    bool converged = false;
    bool smallChange = false;  // 上一步残差相对变化已小于 tolerance
    bool stalled = false;      // 任何阻尼下都无法再降低残差
    for (; it < opt.maxIterations; ++it) {
        if (negligible(rss)) {
            converged = true;
            break;
        }
        double JTJ[kMaxParams][kMaxParams];
        double JTr[kMaxParams];
        buildNormal(JTJ, JTr);
        // 残差变化小只说明步长小（可能是阻尼过大），还要 Gauss–Newton 预测的可下降比例足够小才算收敛
        if (smallChange && optimalityOf(JTJ, JTr, rss) <= opt.optimalityTolerance) {
            converged = true;
            break;
        }

        bool improved = false;
        double newRss = rss;
        for (int tries = 0; tries < 16; ++tries) {
            double M[kMaxParams][kMaxParams], d[kMaxParams] = {};
            for (int a = 0; a < m; ++a) {
                for (int b = 0; b < m; ++b)
                    M[a][b] = JTJ[a][b];
                M[a][a] += lambda * std::max(JTJ[a][a], 1e-300);
            }
            if (!boundedStep(M, JTr, d)) {
                lambda *= 10.0;
                continue;
            }
            double cand[kMaxParams];
            std::copy(p, p + kMaxParams, cand);
            for (int a = 0; a < m; ++a)
                cand[idx[a]] += d[a];
            // 约束 γD > 0：一步最多把 γD 缩小到原来的 1/10（只截断这一个分量）。
            // 不能直接拒绝越界的步：那样只会不断加大阻尼，步长趋于 0 后被误判为收敛
            if (freeP[kGD] && cand[kGD] < 0.1 * p[kGD])
                cand[kGD] = 0.1 * p[kGD];
            // 约束 γL ≥ 0 已在 boundedStep 里处理；这里只防舍入造成的负零头
            if (freeP[kGL] && cand[kGL] < 0.0)
                cand[kGL] = 0.0;
            bool bad = !(cand[kGD] > 0.0);
            for (int k = 0; k < kMaxParams && !bad; ++k)
                bad = !std::isfinite(cand[k]);
            if (bad) {
                lambda *= 10.0;
                continue;
            }
            newRss = rssOf(f, cand, nu, y, n);
            if (newRss < rss) {
                std::copy(cand, cand + kMaxParams, p);
                lambda = std::max(lambda * 0.1, 1e-12);
                improved = true;
                break;
            }
            lambda *= 10.0;
        }
        if (!improved) {
            stalled = true;  // 是否真在极小值，下面按收敛度量判断
            break;
        }
        const double rel = (rss - newRss) / std::max(rss, std::numeric_limits<double>::min());
        rss = newRss;
        smallChange = rel < opt.tolerance;
    }

    // 结束点的收敛度量；停滞或最后一步变化已很小时，预测可下降比例足够小才算收敛；
    // 最后一步把残差降到舍入误差量级（循环在下一轮判定前结束）同样算收敛
    double JTJ[kMaxParams][kMaxParams];
    double JTr[kMaxParams];
    buildNormal(JTJ, JTr);
    res.optimality = optimalityOf(JTJ, JTr, rss);
    if (!converged && negligible(rss))
        converged = true;
    if (!converged && (stalled || smallChange))
        converged = res.optimality <= opt.optimalityTolerance;

    res.area = p[kA];
    res.center = p[kNu0];
    res.gammaD = p[kGD];
    res.gammaL = p[kGL];
    res.b0 = p[kB0];
    res.b1 = p[kB1];
    res.nuRef = f.nuRef;
    res.rss = rss;
    res.iterations = it;
    res.converged = converged;
    res.peak = p[kA] * profile(p[kNu0], p[kNu0], p[kGD], p[kGL]);
    res.sigma = std::sqrt(rss / std::max(1, n - m));

    res.r2 = tss > 0.0 ? 1.0 - rss / tss : 0.0;

    // 标准误：σ²·(JᵀJ)⁻¹ 的对角元（JᵀJ 为结束点的值）
    {
        auto stdErrOf = [&](int param) {
            int a = -1;
            for (int k = 0; k < m; ++k)
                if (idx[k] == param)
                    a = k;
            if (a < 0)
                return 0.0;
            double M[kMaxParams][kMaxParams], e[kMaxParams] = {}, x[kMaxParams] = {};
            for (int r = 0; r < m; ++r)
                for (int c = 0; c < m; ++c)
                    M[r][c] = JTJ[r][c];
            e[a] = 1.0;
            if (solve(M, e, m, x) && x[a] > 0.0)
                return res.sigma * std::sqrt(x[a]);
            return 0.0;
        };
        res.areaStdErr = stdErrOf(kA);
        res.centerStdErr = stdErrOf(kNu0);
    }

    if (opt.keepCurves) {
        res.model.resize(static_cast<size_t>(n));
        res.residual.resize(static_cast<size_t>(n));
        for (int i = 0; i < n; ++i) {
            const double mv = f(p, nu[i]);
            res.model[static_cast<size_t>(i)] = mv;
            res.residual[static_cast<size_t>(i)] = y[i] - mv;
        }
    }

    bool finite = true;
    for (int k = 0; k < kMaxParams; ++k)
        finite = finite && std::isfinite(p[k]);
    if (!finite) {
        res.why = "拟合不收敛";
    } else if (!converged && stalled) {
        res.why = "拟合停滞（残差无法继续下降，但未到极小值）";
    } else if (!converged) {
        res.why = "拟合未收敛（达到迭代上限）";
    } else if (!(p[kA] > 0.0)) {
        res.why = "拟合积分面积非正";
    } else if (p[kNu0] < nuMin || p[kNu0] > nuMax) {
        res.why = "拟合线中心超出数据频率范围";
    } else {
        res.ok = true;
    }
    return res;
}

std::vector<StitchedPoint> stitchSpectra(const std::vector<std::vector<SpectrumPoint>> &periods,
                                         double binWidth, int *skipped, std::string *why)
{
    std::vector<StitchedPoint> out;
    int skip = 0;
    if (!(binWidth > 0.0) || !std::isfinite(binWidth)) {
        if (why)
            *why = "拼接格宽必须大于 0";
        if (skipped)
            *skipped = 0;
        return out;
    }
    size_t total = 0;
    for (const auto &seg : periods)
        total += seg.size();
    std::vector<SpectrumPoint> all;
    all.reserve(total);
    for (const auto &seg : periods) {
        for (const auto &pt : seg) {
            if (std::isfinite(pt.nu) && std::isfinite(pt.y))
                all.push_back(pt);
            else
                ++skip;
        }
    }
    if (skipped)
        *skipped = skip;
    if (why)
        why->clear();
    if (all.empty())
        return out;
    std::sort(all.begin(), all.end(), [](const SpectrumPoint &a, const SpectrumPoint &b) { return a.nu < b.nu; });

    const double origin = all.front().nu;
    double curBin = std::floor((all.front().nu - origin) / binWidth);
    double sumNu = 0.0, mean = 0.0, m2 = 0.0;
    int cnt = 0;
    auto flush = [&]() {
        StitchedPoint s;
        s.nu = sumNu / cnt;
        s.y = mean;
        s.stddev = cnt > 1 ? std::sqrt(m2 / (cnt - 1)) : 0.0;
        s.count = cnt;
        out.push_back(s);
    };
    for (const auto &pt : all) {
        const double b = std::floor((pt.nu - origin) / binWidth);
        if (b != curBin && cnt > 0) {
            flush();
            sumNu = mean = m2 = 0.0;
            cnt = 0;
        }
        curBin = b;
        ++cnt;
        sumNu += pt.nu;
        const double d = pt.y - mean;
        mean += d / cnt;
        m2 += d * (pt.y - mean);
    }
    if (cnt > 0)
        flush();
    return out;
}

} // namespace voigt
} // namespace crds
