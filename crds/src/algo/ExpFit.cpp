#include "ExpFit.h"

#include <algorithm>
#include <cmath>
#include <limits>

namespace crds {

namespace {

// 解 m×m 线性方程组（m ≤ 3），部分主元高斯消元；奇异时返回 false
bool solve(double a[3][3], double b[3], int m, double x[3])
{
    for (int c = 0; c < m; ++c) {
        int piv = c;
        for (int r = c + 1; r < m; ++r)
            if (std::fabs(a[r][c]) > std::fabs(a[piv][c]))
                piv = r;
        if (std::fabs(a[piv][c]) < 1e-300)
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
    }
    return true;
}

// exp(-k·i) 的递推，每 256 点重新同步一次，误差 ~1e-13
template <typename F>
void forEachDecay(int n, double k, F &&f)
{
    const double q = std::exp(-k);
    double e = 1.0;
    for (int i = 0; i < n; ++i) {
        if ((i & 255) == 0)
            e = std::exp(-k * i);
        f(i, e);
        e *= q;
    }
}

double rssOf(const float *y, int n, double A, double k, double B)
{
    double s = 0.0;
    forEachDecay(n, k, [&](int i, double e) {
        const double r = y[i] - (A * e + B);
        s += r * r;
    });
    return s;
}

} // namespace

FitResult fitExponential(const float *y, int n, double dt, const FitOptions &opt)
{
    FitResult res;
    res.points = n;
    const int m = opt.fitBaseline ? 3 : 2;
    if (!y || n < m + 4 || !(dt > 0.0)) {
        res.why = "拟合点数不足";
        return res;
    }

    // ---- 初值：尾部估基线，对数线性回归估 A、k（k 以"每采样点"为单位，条件数更好）----
    double B0 = opt.fixedBaseline;
    if (opt.fitBaseline) {
        const int tail = std::max(4, n / 10);
        std::vector<float> t(y + n - tail, y + n);
        std::nth_element(t.begin(), t.begin() + tail / 2, t.end());
        B0 = t[static_cast<size_t>(tail / 2)];
    }
    const double y0 = y[0] - B0;
    double k0 = 0.0, lnA0 = std::log(std::max(1e-12, y0));
    {
        // 加权 (w = (y-B)^2) 回归 ln(y-B) = lnA - k·i，只用明显高于基线的点
        double sw = 0, sx = 0, sy = 0, sxx = 0, sxy = 0;
        const double floor = std::max(0.05 * y0, 1e-12);
        for (int i = 0; i < n; ++i) {
            const double v = y[i] - B0;
            if (v <= floor)
                continue;
            const double w = v * v, lv = std::log(v);
            sw += w;
            sx += w * i;
            sy += w * lv;
            sxx += w * i * i;
            sxy += w * i * lv;
        }
        const double den = sw * sxx - sx * sx;
        if (sw > 0 && std::fabs(den) > 0) {
            const double slope = (sw * sxy - sx * sy) / den;
            lnA0 = (sy - slope * sx) / sw;
            k0 = -slope;
        }
        if (!(k0 > 0.0) || !std::isfinite(k0))
            k0 = 5.0 / n;
    }

    double p[3] = {std::exp(lnA0), k0, B0};  // A, k, B
    double rss = rssOf(y, n, p[0], p[1], opt.fitBaseline ? p[2] : B0);
    double lambda = 1e-3;
    int it = 0;
    bool converged = false;
    for (; it < opt.maxIterations; ++it) {
        // 组正规方程 JᵀJ δ = Jᵀr
        double JTJ[3][3] = {};
        double JTr[3] = {};
        const double A = p[0], k = p[1], B = opt.fitBaseline ? p[2] : B0;
        forEachDecay(n, k, [&](int i, double e) {
            const double j[3] = {e, -A * i * e, 1.0};
            const double r = y[i] - (A * e + B);
            for (int a = 0; a < m; ++a) {
                JTr[a] += j[a] * r;
                for (int b = a; b < m; ++b)
                    JTJ[a][b] += j[a] * j[b];
            }
        });
        for (int a = 0; a < m; ++a)
            for (int b = 0; b < a; ++b)
                JTJ[a][b] = JTJ[b][a];

        bool improved = false;
        double newRss = rss;
        for (int tries = 0; tries < 12; ++tries) {
            double M[3][3], g[3], d[3] = {};
            for (int a = 0; a < m; ++a) {
                for (int b = 0; b < m; ++b)
                    M[a][b] = JTJ[a][b];
                M[a][a] += lambda * JTJ[a][a];
                g[a] = JTr[a];
            }
            if (!solve(M, g, m, d)) {
                lambda *= 10.0;
                continue;
            }
            const double cand[3] = {p[0] + d[0], p[1] + d[1], opt.fitBaseline ? p[2] + d[2] : B0};
            if (cand[1] <= 0.0 || !std::isfinite(cand[0]) || !std::isfinite(cand[1])) {
                lambda *= 10.0;
                continue;
            }
            newRss = rssOf(y, n, cand[0], cand[1], cand[2]);
            if (newRss < rss) {
                p[0] = cand[0];
                p[1] = cand[1];
                p[2] = cand[2];
                lambda = std::max(lambda * 0.1, 1e-12);
                improved = true;
                break;
            }
            lambda *= 10.0;
        }
        if (!improved) {
            converged = true;  // 任何方向都无法再降低残差：已在极小值
            break;
        }
        const double rel = (rss - newRss) / std::max(rss, std::numeric_limits<double>::min());
        rss = newRss;
        if (rel < opt.tolerance) {
            converged = true;
            break;
        }
    }

    const double A = p[0], k = p[1], B = opt.fitBaseline ? p[2] : B0;
    if (!(k > 0.0) || !std::isfinite(A) || !std::isfinite(k)) {
        res.why = "拟合不收敛";
        return res;
    }

    // 决定系数、残差
    double mean = 0.0;
    for (int i = 0; i < n; ++i)
        mean += y[i];
    mean /= n;
    double tss = 0.0;
    for (int i = 0; i < n; ++i)
        tss += (y[i] - mean) * (y[i] - mean);

    if (opt.keepCurves) {
        res.model.resize(static_cast<size_t>(n));
        res.residual.resize(static_cast<size_t>(n));
    }
    // τ 标准误：σ²·(JᵀJ)⁻¹ 中 k 的对角元
    double JTJ[3][3] = {};
    forEachDecay(n, k, [&](int i, double e) {
        const double j[3] = {e, -A * i * e, 1.0};
        for (int a = 0; a < m; ++a)
            for (int b = 0; b < m; ++b)
                JTJ[a][b] += j[a] * j[b];
        if (opt.keepCurves) {
            const double mv = A * e + B;
            res.model[static_cast<size_t>(i)] = static_cast<float>(mv);
            res.residual[static_cast<size_t>(i)] = static_cast<float>(y[i] - mv);
        }
    });

    res.converged = converged;
    res.ok = A > 0.0 && converged;
    res.A = A;
    res.tau = dt / k;
    res.B = B;
    res.rss = rss;
    res.sigma = std::sqrt(rss / std::max(1, n - m));
    res.r2 = tss > 0.0 ? 1.0 - rss / tss : 0.0;
    res.snr = res.sigma > 0.0 ? A / res.sigma : 0.0;
    res.iterations = it;
    {
        double e1[3] = {0, 1, 0}, x[3] = {};
        if (solve(JTJ, e1, m, x) && x[1] > 0.0) {
            const double kStd = res.sigma * std::sqrt(x[1]);
            res.tauStdErr = dt * kStd / (k * k);  // dτ = dt·dk/k²
        }
    }
    if (!converged)
        res.why = "拟合未收敛（达到迭代上限，拟合区间可能相对衰荡时间太短）";
    else if (!res.ok)
        res.why = "拟合幅值非正";
    return res;
}

} // namespace crds
