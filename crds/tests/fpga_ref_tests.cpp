// 与 FPGA 前期仿真参考向量交叉验证（firmware/reference/vectors）。
// 参考向量由 firmware/reference/model/generate_vectors.py 生成：30 条曲线（3 波长 × 10 次），
// 每条 1200 点、0~160 µs，Q12.20 定点；trace_results.csv 给出双精度 Nelder–Mead 拟合的 τ（float_tau_us）
// 和对应吸收系数（float_lambda_cm_inv，τ0 = 50 µs）。
// 上位机的 LM 拟合与这套独立实现求的是同一个最小二乘问题，结果应一致到亚纳秒级。
// FPGA 定点结果（fixed_tau_us）受查表与固定迭代次数影响，个别曲线偏差达数百 ns，只打印不作断言。
#include "algo/Analysis.h"
#include "algo/ExpFit.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

#ifndef CRDS_FPGA_VECTORS_DIR
#error "需要定义 CRDS_FPGA_VECTORS_DIR"
#endif

namespace {

constexpr int kTraces = 30;
constexpr int kSamples = 1200;
constexpr double kTEnd_us = 160.0;
constexpr double kTau0_us = 50.0;
constexpr double kQ = 1048576.0;  // 2^20

struct RefRow {
    double generatedTau_us = 0;
    double floatTau_us = 0;
    double fixedTau_us = 0;
    double floatLambda_cm = 0;
};

std::vector<std::string> splitCsv(const std::string &line)
{
    std::vector<std::string> out;
    std::string cur;
    for (char c : line) {
        if (c == ',') {
            out.push_back(cur);
            cur.clear();
        } else if (c != '\r') {
            cur += c;
        }
    }
    out.push_back(cur);
    return out;
}

bool loadSamples(const std::string &path, std::vector<float> &out)
{
    std::ifstream f(path);
    if (!f)
        return false;
    std::string line;
    while (std::getline(f, line)) {
        if (!line.empty() && line.back() == '\r')
            line.pop_back();
        if (line.empty())
            continue;
        // 32 位二进制补码十六进制
        const auto u = static_cast<uint32_t>(std::stoul(line, nullptr, 16));
        const auto v = static_cast<int32_t>(u);
        out.push_back(static_cast<float>(v / kQ));
    }
    return true;
}

bool loadRefs(const std::string &path, std::vector<RefRow> &out)
{
    std::ifstream f(path);
    if (!f)
        return false;
    std::string line;
    if (!std::getline(f, line))
        return false;
    if (line.size() >= 3 && static_cast<unsigned char>(line[0]) == 0xEF)
        line.erase(0, 3);  // UTF-8 BOM
    const auto header = splitCsv(line);
    auto col = [&](const char *name) {
        for (size_t i = 0; i < header.size(); ++i)
            if (header[i] == name)
                return static_cast<int>(i);
        return -1;
    };
    const int cGen = col("generated_tau_us"), cFloat = col("float_tau_us"), cFixed = col("fixed_tau_us"),
              cLam = col("float_lambda_cm_inv");
    if (cGen < 0 || cFloat < 0 || cFixed < 0 || cLam < 0)
        return false;
    while (std::getline(f, line)) {
        const auto v = splitCsv(line);
        if (v.size() < header.size())
            continue;
        RefRow r;
        r.generatedTau_us = std::stod(v[size_t(cGen)]);
        r.floatTau_us = std::stod(v[size_t(cFloat)]);
        r.fixedTau_us = std::stod(v[size_t(cFixed)]);
        r.floatLambda_cm = std::stod(v[size_t(cLam)]);
        out.push_back(r);
    }
    return true;
}

} // namespace

int main()
{
    const std::string dir = CRDS_FPGA_VECTORS_DIR;
    std::vector<float> samples;
    std::vector<RefRow> refs;
    if (!loadSamples(dir + "/samples_q20.mem", samples) || !loadRefs(dir + "/trace_results.csv", refs)) {
        std::printf("FAIL 无法读取参考向量：%s\n", dir.c_str());
        return 1;
    }
    if (samples.size() != size_t(kTraces) * kSamples || refs.size() != size_t(kTraces)) {
        std::printf("FAIL 参考向量规模不符：样本 %zu（应 %d），曲线 %zu（应 %d）\n", samples.size(),
                    kTraces * kSamples, refs.size(), kTraces);
        return 1;
    }

    const double dt = kTEnd_us * 1e-6 / (kSamples - 1);  // numpy.linspace(0, 160, 1200)
    int failed = 0;
    double maxTauDiff_ns = 0, maxLamDiff = 0, maxFixedDiff_ns = 0;
    std::printf("trace  上位机τ/µs   双精度NM τ/µs  差/ns    FPGA定点τ/µs\n");
    for (int k = 0; k < kTraces; ++k) {
        const crds::FitResult r = crds::fitExponential(samples.data() + size_t(k) * kSamples, kSamples, dt);
        const RefRow &ref = refs[size_t(k)];
        const double tau_us = r.tau * 1e6;
        const double diff_ns = (tau_us - ref.floatTau_us) * 1e3;
        const double lam = crds::optics::absorptionCoeff(r.tau, kTau0_us * 1e-6);
        const double lamDiff = std::fabs(lam - ref.floatLambda_cm);
        maxTauDiff_ns = std::max(maxTauDiff_ns, std::fabs(diff_ns));
        maxLamDiff = std::max(maxLamDiff, lamDiff);
        maxFixedDiff_ns = std::max(maxFixedDiff_ns, std::fabs(ref.fixedTau_us - ref.floatTau_us) * 1e3);
        std::printf("%5d  %10.5f  %12.5f  %+7.3f  %10.5f\n", k, tau_us, ref.floatTau_us, diff_ns, ref.fixedTau_us);
        // 1 ns 门槛：两种独立实现收敛到同一最小值时实际差 < 0.1 ns
        if (!r.ok || std::fabs(diff_ns) > 1.0 || lamDiff > 5e-11) {
            std::printf("  FAIL trace %d：ok=%d τ 差 %.3f ns，吸收系数差 %.3e cm^-1\n", k, r.ok, diff_ns, lamDiff);
            ++failed;
        }
    }
    std::printf("\n上位机 LM vs 双精度 Nelder–Mead：最大 τ 差 %.3f ns，最大吸收系数差 %.3e cm^-1\n", maxTauDiff_ns,
                maxLamDiff);
    std::printf("（参考）FPGA Q12.20 定点 vs 双精度：最大 τ 差 %.1f ns\n", maxFixedDiff_ns);
    std::printf("%d 条曲线，%d 条失败\n", kTraces, failed);
    return failed == 0 ? 0 : 1;
}
