// CRDS 核心算法测试（方案 003 第 8 节）。纯 C++，ctest 直接运行，不依赖 Qt。
#include "../src/acq/SimDigitizer.h"
#include "../src/algo/Analysis.h"
#include "../src/algo/ExpFit.h"
#include "../src/dsp/Dsp.h"
#include "../src/engine/CrdsEngine.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <functional>
#include <mutex>
#include <random>
#include <string>
#include <thread>
#include <vector>

using namespace crds;

namespace {

int g_failed = 0;
int g_checks = 0;

#define CHECK(cond, ...)                                                                      \
    do {                                                                                      \
        ++g_checks;                                                                           \
        if (!(cond)) {                                                                        \
            ++g_failed;                                                                       \
            std::printf("  FAIL %s:%d: %s | ", __FILE__, __LINE__, #cond);                    \
            std::printf(__VA_ARGS__);                                                         \
            std::printf("\n");                                                                \
        }                                                                                     \
    } while (0)

void run(const char *name, const std::function<void()> &f)
{
    const int before = g_failed;
    const auto t0 = std::chrono::steady_clock::now();
    f();
    const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
    std::printf("[%s] %s (%.0f ms)\n", g_failed == before ? " OK " : "FAIL", name, ms);
}

std::vector<float> makeDecay(int n, double dt, double A, double tau, double B, double sigma, std::mt19937 &rng)
{
    std::normal_distribution<double> nd(0.0, 1.0);
    std::vector<float> y(static_cast<size_t>(n));
    for (int i = 0; i < n; ++i)
        y[static_cast<size_t>(i)] = static_cast<float>(A * std::exp(-i * dt / tau) + B + sigma * nd(rng));
    return y;
}

AcqConfig baseCfg()
{
    AcqConfig c;
    c.sampleRate = 10e6;
    c.recordLength = 4000;   // 400 µs ≈ 12 τ0
    c.preTrigger = 200;
    c.averages = 10;
    c.eventRate = 2000;
    return c;
}

} // namespace

int main()
{
    std::printf("CRDS core tests\n");

    // 1. 无噪声，τ = 5/33/100 µs，相对误差 < 1e-4
    run("无噪声指数拟合 τ=5/33/100 µs", [] {
        std::mt19937 rng(1);
        for (double tauUs : {5.0, 33.0, 100.0}) {
            const double dt = 1e-7;
            const int n = static_cast<int>(10 * tauUs * 1e-6 / dt);
            auto y = makeDecay(n, dt, 0.5, tauUs * 1e-6, 0.002, 0.0, rng);
            const FitResult f = fitExponential(y.data(), n, dt);
            const double rel = std::fabs(f.tau * 1e6 - tauUs) / tauUs;
            CHECK(f.ok && rel < 1e-4, "tau=%.6f us (true %.1f), rel=%.2e, iter=%d", f.tau * 1e6, tauUs, rel, f.iterations);
            CHECK(f.r2 > 0.999999, "r2=%.9f", f.r2);
        }
    });

    // 2. SNR=100，重复 1000 次：均值偏差 < 0.2%，经验标准差与理论标准误相差 < 20%
    run("SNR=100 统计性能（1000 次）", [] {
        std::mt19937 rng(2);
        const double tau = 33e-6, dt = 1e-7, A = 0.5, sigma = A / 100.0;
        const int n = 4000;
        RunningStats st, se;
        for (int k = 0; k < 1000; ++k) {
            auto y = makeDecay(n, dt, A, tau, 0.002, sigma, rng);
            FitOptions o;
            o.keepCurves = false;
            const FitResult f = fitExponential(y.data(), n, dt, o);
            if (f.ok) {
                st.add(f.tau);
                se.add(f.tauStdErr);
            }
        }
        const double bias = std::fabs(st.mean() - tau) / tau;
        const double ratio = st.stddev() / se.mean();
        std::printf("    mean=%.4f us, bias=%.3f%%, std=%.4f us, 理论=%.4f us, 比值=%.3f\n", st.mean() * 1e6, bias * 100,
                    st.stddev() * 1e6, se.mean() * 1e6, ratio);
        CHECK(st.count() == 1000, "成功 %llu 次", static_cast<unsigned long long>(st.count()));
        CHECK(bias < 0.002, "bias=%.4f%%", bias * 100);
        CHECK(ratio > 0.8 && ratio < 1.2, "ratio=%.3f", ratio);
    });

    // 3. 叠加平均：噪声 σ/√N（±10%）
    run("叠加平均 N=16 噪声下降 √N", [] {
        std::mt19937 rng(3);
        std::normal_distribution<float> nd(0.0f, 1.0f);
        Averager av;
        av.setCount(16);
        Record r, out;
        r.dt = 1e-7;
        r.signal.resize(20000);
        bool got = false;
        for (int k = 0; k < 16; ++k) {
            for (auto &v : r.signal)
                v = 0.01f * nd(rng);
            got = av.add(r, out);
        }
        CHECK(got, "16 条后应输出平均结果");
        RunningStats s;
        for (float v : out.signal)
            s.add(v);
        const double expect = 0.01 / 4.0;
        CHECK(std::fabs(s.stddev() / expect - 1.0) < 0.1, "std=%.5f expect=%.5f", s.stddev(), expect);
        // 波数变化时丢弃未凑满的部分
        Averager av2;
        av2.setCount(4);
        Record a = r;
        a.scanIndex = 0;
        av2.add(a, out);
        av2.add(a, out);
        a.scanIndex = 1;
        av2.add(a, out);
        CHECK(av2.pending() == 1 && av2.discarded() == 2, "pending=%d discarded=%llu", av2.pending(),
              static_cast<unsigned long long>(av2.discarded()));
    });

    // 4. 拟合区间：起点落在 t_off + guard ± 2 个采样点
    run("拟合区间检测", [] {
        SimParams p;
        p.noise_V = 0.001;
        p.spikeProb = 0.0;
        p.amplitudeJitter = 0.0;
        for (double tOff : {0.5, 1.0, 3.0}) {
            p.tOff_us = tOff;
            SimModel m(p);
            AcqConfig c = baseCfg();
            Record r;
            m.generate(c, 0.0, p.fixedWavenumber, r);
            WindowParams wp;
            wp.guard_us = 0.5;
            const FitWindow w = detectFitWindow(r.signal, r.dt, r.preTrigger, wp);
            const int expect = c.preTrigger + static_cast<int>(std::lround((tOff + wp.guard_us) * 1e-6 * c.sampleRate));
            CHECK(w.ok && std::abs(w.start - expect) <= 2, "tOff=%.1f start=%d expect=%d why=%s", tOff, w.start, expect,
                  w.why.c_str());
        }
        // 断路：报无信号
        p.faultChannelOpen = true;
        SimModel m(p);
        Record r;
        m.generate(baseCfg(), 0.0, p.fixedWavenumber, r);
        const FitWindow w = detectFitWindow(r.signal, r.dt, r.preTrigger, WindowParams());
        CHECK(!w.ok && w.noSignal, "断路应判为无信号");
    });

    // 5. 去毛刺后 τ 误差 < 0.5%
    run("Hampel 去毛刺", [] {
        std::mt19937 rng(5);
        const double tau = 33e-6, dt = 1e-7;
        auto y = makeDecay(4000, dt, 0.5, tau, 0.002, 0.001, rng);
        for (int idx : {150, 400, 900, 2500})
            y[static_cast<size_t>(idx)] += (idx % 2 ? -0.2f : 0.2f);
        FitResult before = fitExponential(y.data(), 4000, dt);
        const int replaced = hampelFilter(y);
        FitResult after = fitExponential(y.data(), 4000, dt);
        const double errB = std::fabs(before.tau - tau) / tau, errA = std::fabs(after.tau - tau) / tau;
        std::printf("    替换 %d 点，去毛刺前误差 %.3f%%，后 %.4f%%\n", replaced, errB * 100, errA * 100);
        CHECK(replaced >= 4 && replaced <= 8, "replaced=%d", replaced);
        CHECK(errA < 0.005, "err=%.4f%%", errA * 100);
    });

    // 6. 反演
    run("反射率 / 吸收系数反演", [] {
        SimParams p;
        const double t0 = tau0Seconds(p);
        CHECK(std::fabs(t0 * 1e6 - 33.356) < 0.01, "tau0=%.4f us", t0 * 1e6);
        CHECK(std::fabs(optics::mirrorReflectivity(0.5, t0) - 0.99995) < 1e-12, "R");
        const double alpha = 2e-7;
        const double tau = 1.0 / (1.0 / t0 + optics::kC_cm * alpha);
        CHECK(std::fabs(optics::absorptionCoeff(tau, t0) / alpha - 1.0) < 1e-9, "alpha");
        PhysParams pp;
        CHECK(std::fabs(optics::singlePassLoss(tau, t0, pp) - alpha * 50.0) < 1e-12, "loss=α·L");
    });

    // 7. 卡尔曼
    run("卡尔曼滤波", [] {
        std::mt19937 rng(7);
        std::normal_distribution<double> nd(0.0, 2.0);
        Kalman1D k(0.05, 4.0);
        RunningStats raw, filt;
        for (int i = 0; i < 2000; ++i) {
            const double truth = i < 1000 ? 400.0 : 420.0;
            const double z = truth + nd(rng);
            const double x = k.update(z);
            if (i >= 1500) {
                raw.add(z - truth);
                filt.add(x - truth);
            }
        }
        CHECK(std::fabs(filt.mean()) < 0.5, "阶跃后稳态偏差 %.3f", filt.mean());
        CHECK(filt.variance() < raw.variance() / 4.0, "滤波方差 %.3f 原始 %.3f", filt.variance(), raw.variance());
    });

    // 8a. 处理链性能：80 MSa/s，24000 点（300 µs ≈ 9τ0），去毛刺+区间+拟合 ≥ 200 次/秒
    run("处理链性能 80 MSa/s × 24000 点", [] {
        SimParams p;
        SimModel m(p);
        AcqConfig c;
        c.sampleRate = 80e6;
        c.recordLength = 24000;
        c.preTrigger = 400;
        Record r;
        m.generate(c, 0.0, p.fixedWavenumber, r);
        const int N = 300;
        const auto t0 = std::chrono::steady_clock::now();
        double tauSum = 0;
        for (int i = 0; i < N; ++i) {
            std::vector<float> y = r.signal;
            hampelFilter(y, 3, 5.0, c.preTrigger);
            const FitWindow w = detectFitWindow(y, r.dt, r.preTrigger, WindowParams());
            FitOptions o;
            o.keepCurves = false;
            const FitResult f = fitExponential(y.data() + w.start, w.end - w.start, r.dt, o);
            tauSum += f.tau;
        }
        const double s = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
        std::printf("    %.0f 次/秒（τ=%.3f µs）\n", N / s, tauSum / N * 1e6);
        CHECK(N / s >= 200.0, "%.0f fits/s", N / s);
    });

    // 8b. 端到端：仿真卡 2000 次/秒、平均 10 → 200 次拟合/秒，跑 3 秒不丢数，浓度误差 < 1%
    run("端到端（固定波长）", [] {
        CrdsEngine eng;
        auto dig = std::make_unique<SimDigitizer>();
        SimParams sp;
        sp.concDriftAmp_ppm = 0.0;
        sp.concWalk_ppm = 0.0;
        dig->setSimParams(sp);
        eng.setDigitizer(std::move(dig));
        ProcParams pp;
        pp.phys.tau0_us = tau0Seconds(sp) * 1e6;  // 用真值代替空腔标定
        pp.phys.repeatGroups = 20;
        eng.setParams(pp);
        std::mutex mu;
        RunningStats conc;
        int groups = 0, frames = 0;
        CrdsEngine::Callbacks cb;
        cb.row = [&](const FitRow &r) {
            if (r.valid) {
                std::lock_guard<std::mutex> lk(mu);
                conc.add(r.conc_ppm);
            }
        };
        cb.group = [&](const GroupRow &) { ++groups; };
        cb.frame = [&](std::shared_ptr<const DisplayFrame>) { ++frames; };
        eng.setCallbacks(cb);
        std::string err;
        CHECK(eng.start(baseCfg(), &err), "start: %s", err.c_str());
        std::this_thread::sleep_for(std::chrono::seconds(3));
        eng.stop();
        const EngineStats s = eng.stats();
        std::printf("    收 %llu 条，丢 %llu，拟合 %llu，有效 %llu，统计组 %d，显示帧 %d，浓度 %.2f±%.2f ppm\n",
                    static_cast<unsigned long long>(s.received), static_cast<unsigned long long>(s.dropped),
                    static_cast<unsigned long long>(s.fitted), static_cast<unsigned long long>(s.valid), groups, frames,
                    conc.mean(), conc.stddev());
        CHECK(s.dropped == 0, "dropped=%llu", static_cast<unsigned long long>(s.dropped));
        CHECK(s.fitted >= 300, "fitted=%llu", static_cast<unsigned long long>(s.fitted));
        CHECK(s.valid >= s.fitted * 95 / 100, "valid=%llu", static_cast<unsigned long long>(s.valid));
        CHECK(std::fabs(conc.mean() / 420.0 - 1.0) < 0.01, "conc=%.2f", conc.mean());
        CHECK(groups >= 10, "groups=%d", groups);
        CHECK(frames > 30 && frames < 150, "frames=%d（约 30fps）", frames);
    });

    // 9. 波长扫描：吸收谱峰在线中心，浓度误差 < 2%
    run("端到端（波长扫描）", [] {
        CrdsEngine eng;
        auto dig = std::make_unique<SimDigitizer>();
        SimParams sp;
        sp.scan = true;
        sp.scanStart = 6251.36;
        sp.scanStop = 6252.16;
        sp.scanStep = 0.04;   // 21 点
        sp.fitsPerStep = 3;
        sp.concDriftAmp_ppm = 0.0;
        sp.concWalk_ppm = 0.0;
        dig->setSimParams(sp);
        eng.setDigitizer(std::move(dig));
        ProcParams pp;
        pp.phys.tau0_us = tau0Seconds(sp) * 1e6;
        eng.setParams(pp);
        AcqConfig c = baseCfg();
        c.eventRate = 5000;
        std::mutex mu;
        std::vector<GroupRow> last;
        double lastConc = 0;
        int spectra = 0;
        CrdsEngine::Callbacks cb;
        cb.spectrum = [&](const std::vector<GroupRow> &s, double conc, double) {
            std::lock_guard<std::mutex> lk(mu);
            last = s;
            lastConc = conc;
            ++spectra;
        };
        eng.setCallbacks(cb);
        std::string err;
        CHECK(eng.start(c, &err), "start: %s", err.c_str());
        std::this_thread::sleep_for(std::chrono::milliseconds(2600));  // 每周期 21×3×10/5000 ≈ 0.13 s
        eng.stop();
        std::lock_guard<std::mutex> lk(mu);
        double peakNu = 0, peakA = 0;
        for (const auto &g : last)
            if (g.alphaMean_cm > peakA) {
                peakA = g.alphaMean_cm;
                peakNu = g.wavenumber;
            }
        std::printf("    完成 %d 个扫描周期，%zu 个点，峰值 %.3f cm^-1，α=%.3e，浓度 %.1f ppm\n", spectra, last.size(), peakNu,
                    peakA, lastConc);
        CHECK(spectra >= 3, "spectra=%d", spectra);
        CHECK(last.size() == 21, "points=%zu", last.size());
        CHECK(std::fabs(peakNu - sp.lineCenter) < 0.021, "peak=%.3f", peakNu);
        CHECK(std::fabs(lastConc / 420.0 - 1.0) < 0.02, "conc=%.1f", lastConc);
    });

    // 10. 故障注入：断路、触发丢失、掉线、采样率超限
    run("故障注入与自检", [] {
        SimDigitizer d;
        SimParams sp;
        sp.faultChannelOpen = true;
        d.setSimParams(sp);
        auto items = d.selfTest(baseCfg());
        CHECK(items.size() == 3 && items[0].pass && !items[1].pass && items[2].pass, "断路自检");
        sp.faultChannelOpen = false;
        sp.faultTriggerLost = true;
        d.setSimParams(sp);
        items = d.selfTest(baseCfg());
        CHECK(items[1].pass && !items[2].pass, "触发丢失自检");
        AcqConfig bad = baseCfg();
        bad.sampleRate = 100e6;
        items = d.selfTest(bad);
        CHECK(!items[0].pass, "采样率超限自检");

        CrdsEngine eng;
        auto dig = std::make_unique<SimDigitizer>();
        SimDigitizer *raw = dig.get();
        eng.setDigitizer(std::move(dig));
        std::mutex mu;
        std::vector<FaultCode> faults;
        CrdsEngine::Callbacks cb;
        cb.fault = [&](FaultCode c, const std::string &) {
            std::lock_guard<std::mutex> lk(mu);
            faults.push_back(c);
        };
        eng.setCallbacks(cb);
        std::string err;
        CHECK(!eng.start(bad, &err), "超限应启动失败");
        CHECK(eng.start(baseCfg(), &err), "start");
        SimParams p2;
        p2.faultChannelOpen = true;
        raw->setSimParams(p2);
        std::this_thread::sleep_for(std::chrono::milliseconds(400));
        p2.faultChannelOpen = false;
        p2.faultTriggerLost = true;
        raw->setSimParams(p2);
        std::this_thread::sleep_for(std::chrono::milliseconds(1300));
        p2.faultTriggerLost = false;
        p2.faultDeviceLost = true;
        raw->setSimParams(p2);
        std::this_thread::sleep_for(std::chrono::milliseconds(200));
        eng.stop();
        auto has = [&](FaultCode c) { return std::find(faults.begin(), faults.end(), c) != faults.end(); };
        CHECK(has(FaultCode::SampleRateOutOfRange), "采样率超限告警");
        CHECK(has(FaultCode::ChannelOpen), "断路告警");
        CHECK(has(FaultCode::TriggerLost), "触发丢失告警");
        CHECK(has(FaultCode::DeviceLost), "掉线告警");
    });

    // 11. TXT 存储
    run("TXT 存储与只读", [] {
        namespace fs = std::filesystem;
        const fs::path root = fs::temp_directory_path() / "crds_test_out";
        std::error_code ec;
        fs::permissions(root, fs::perms::all, fs::perm_options::add, ec);
        for (auto &e : fs::recursive_directory_iterator(root, ec))
            fs::permissions(e.path(), fs::perms::owner_write, fs::perm_options::add, ec);
        fs::remove_all(root, ec);
        ResultWriter w;
        std::string err;
        CHECK(w.open(root.string(), "样品A/01", {{"cavity_length_m", "0.5"}}, &err), "open: %s", err.c_str());
        FitRow r;
        r.tau_us = 30.1;
        r.valid = true;
        w.writeFit(r);
        r.valid = false;
        w.writeFit(r);
        GroupRow g;
        g.n = 3;
        w.writeGroup(g);
        const std::string dir = w.directory();
        w.close();
        int files = 0, readonly = 0;
        for (auto &e : fs::directory_iterator(fs::u8path(dir))) {
            ++files;
            const auto perms = fs::status(e.path()).permissions();
            if ((perms & fs::perms::owner_write) == fs::perms::none)
                ++readonly;
        }
        CHECK(files == 3 && readonly == 3, "files=%d readonly=%d", files, readonly);
        CHECK(dir.find("样品A_01") != std::string::npos, "目录名=%s", dir.c_str());
    });

    // 12. 回归（PR #3 审查 P2）：拟合区间远短于 τ 时 LM 达到迭代上限，必须判为未收敛，不能当作成功拟合
    run("未收敛拟合判失败", [] {
        std::mt19937 rng(12);
        const double dt = 1e-7, tau = 4e-3;
        auto y = makeDecay(4000, dt, 0.5, tau, 0.002, 0.0, rng);
        const FitResult f = fitExponential(y.data(), 4000, dt);
        const double rel = std::fabs(f.tau - tau) / tau;
        std::printf("    ok=%d converged=%d iter=%d tau=%.1f us（真值 4000）\n", f.ok, f.converged, f.iterations, f.tau * 1e6);
        CHECK(!f.ok || rel < 0.01, "ok=%d 但 τ 误差 %.1f%%", f.ok, rel * 100);
        CHECK(f.ok == f.converged || !f.ok, "ok 与 converged 不一致");
    });

    // 13. 回归（PR #3 审查 P2×2）：空腔标定只统计新参数版本的数据；重新请求会清空旧累计；可以取消
    run("空腔标定的版本边界、重启与取消", [] {
        SimParams sample;
        sample.spikeProb = 0.0;
        sample.concDriftAmp_ppm = 0.0;
        sample.concWalk_ppm = 0.0;
        SimParams empty = sample;
        empty.concentration_ppm = 0.0;
        SimModel mSample(sample), mEmpty(empty);
        const double tau0True = tau0Seconds(sample) * 1e6;
        AcqConfig c = baseCfg();
        uint64_t seq = 0;
        auto feed = [&](CrdsEngine &eng, SimModel &m, uint64_t version, int n) {
            for (int i = 0; i < n; ++i) {
                Record r;
                m.generate(c, 0.0, sample.fixedWavenumber, r);
                r.seq = seq++;
                r.configVersion = version;
                eng.processForTest(r, 1);
            }
        };
        auto makeEngine = [&](CrdsEngine &eng) {
            ProcParams pp;
            pp.phys.tau0_us = 20.0;  // 故意给一个错的初值，标定后应被覆盖
            eng.setParams(pp);
        };

        // a) 版本边界：旧版本（含样品）数据不计入
        {
            CrdsEngine eng;
            makeEngine(eng);
            eng.calibrateEmptyCavity(5, 2);
            feed(eng, mSample, 1, 10);
            CHECK(eng.calibrating(), "旧版本数据不应完成标定");
            feed(eng, mEmpty, 2, 5);
            const double t0 = eng.stats().tau0_us;
            CHECK(!eng.calibrating() && std::fabs(t0 / tau0True - 1.0) < 0.01, "τ0=%.3f 真值 %.3f", t0, tau0True);
        }
        // b) 重新请求：上一轮已累计的样品数据被丢弃
        {
            CrdsEngine eng;
            makeEngine(eng);
            eng.calibrateEmptyCavity(50, 0);
            feed(eng, mSample, 1, 10);
            eng.calibrateEmptyCavity(5, 2);
            feed(eng, mEmpty, 2, 5);
            const double t0 = eng.stats().tau0_us;
            std::printf("    重启后 τ0=%.3f µs（真值 %.3f）\n", t0, tau0True);
            CHECK(std::fabs(t0 / tau0True - 1.0) < 0.01, "τ0=%.3f 真值 %.3f", t0, tau0True);
        }
        // c) 取消：之后的数据不再改动 τ0
        {
            CrdsEngine eng;
            makeEngine(eng);
            eng.calibrateEmptyCavity(5, 0);
            eng.cancelCalibration();
            feed(eng, mEmpty, 0, 10);
            CHECK(!eng.calibrating() && std::fabs(eng.stats().tau0_us - 20.0) < 1e-9, "取消后 τ0 被改为 %.3f",
                  eng.stats().tau0_us);
        }
    });

    // 14. 回归（PR #3 审查 P1）：先停采集再关录制，末组统计必须写进文件
    run("停止时末组统计落盘", [] {
        namespace fs = std::filesystem;
        const fs::path root = fs::temp_directory_path() / "crds_test_stop";
        std::error_code ec;
        for (auto &e : fs::recursive_directory_iterator(root, ec))
            fs::permissions(e.path(), fs::perms::owner_write, fs::perm_options::add, ec);
        fs::remove_all(root, ec);

        CrdsEngine eng;
        auto dig = std::make_unique<SimDigitizer>();
        SimParams sp;
        sp.concDriftAmp_ppm = 0.0;
        dig->setSimParams(sp);
        eng.setDigitizer(std::move(dig));
        ProcParams pp;
        pp.phys.tau0_us = tau0Seconds(sp) * 1e6;
        pp.phys.repeatGroups = 100000;  // 运行中不会凑满一组，只能在停止时由 finishGroup 写出
        eng.setParams(pp);
        std::string err;
        CHECK(eng.startRecording(root.string(), "stop", &err), "录制：%s", err.c_str());
        CHECK(eng.start(baseCfg(), &err), "start：%s", err.c_str());
        std::this_thread::sleep_for(std::chrono::milliseconds(800));
        eng.stop();           // 工作台的顺序：先停采集
        eng.stopRecording();  // 再关文件
        int statRows = 0;
        for (auto &e : fs::recursive_directory_iterator(root, ec)) {
            if (e.path().filename().string().rfind("stats_", 0) != 0)
                continue;
            std::ifstream f(e.path());
            std::string line;
            while (std::getline(f, line))
                if (!line.empty() && line[0] != '%' && line.rfind("host_time_ms", 0) != 0)
                    ++statRows;
        }
        CHECK(statRows == 1, "统计文件数据行=%d（应为停止时写出的 1 组）", statRows);
    });

    // 15. 回归（PR #3 审查 P2）：同一秒内重复录制、两个写入器同时录同一样品，不能截断或冲突
    run("录制文件名不冲突", [] {
        namespace fs = std::filesystem;
        const fs::path root = fs::temp_directory_path() / "crds_test_names";
        std::error_code ec;
        for (auto &e : fs::recursive_directory_iterator(root, ec))
            fs::permissions(e.path(), fs::perms::owner_write, fs::perm_options::add, ec);
        fs::remove_all(root, ec);
        std::string err;
        auto writeOne = [&](ResultWriter &w, double tau) {
            FitRow r;
            r.valid = true;
            r.tau_us = tau;
            w.writeFit(r);
        };
        ResultWriter a, b, c;
        CHECK(a.open(root.string(), "S", {}, &err), "a：%s", err.c_str());
        writeOne(a, 11.0);
        a.close();
        CHECK(b.open(root.string(), "S", {}, &err), "b（同一秒重开）：%s", err.c_str());
        CHECK(c.open(root.string(), "S", {}, &err), "c（与 b 同时）：%s", err.c_str());
        writeOne(b, 22.0);
        writeOne(c, 33.0);
        const std::string dir = b.directory();
        b.close();
        c.close();
        int fitFiles = 0, rows = 0;
        for (auto &e : fs::directory_iterator(fs::u8path(dir))) {
            if (e.path().filename().string().rfind("fit_", 0) != 0)
                continue;
            ++fitFiles;
            std::ifstream f(e.path());
            std::string line;
            while (std::getline(f, line))
                if (!line.empty() && line[0] != '%' && line.rfind("host_time_ms", 0) != 0)
                    ++rows;
        }
        CHECK(fitFiles == 3 && rows == 3, "fit 文件 %d 个、数据行 %d（应各 3）", fitFiles, rows);
    });

    // 16. 回归（PR #3 审查 P2）：关闭随机游走时清除已累积的游走量（空腔标定时浓度必须严格为设定值）
    run("关闭随机游走即清零", [] {
        SimParams sp;
        sp.seed = 1;
        sp.concDriftAmp_ppm = 0.0;
        sp.concWalk_ppm = 2.0;
        SimModel m(sp);
        for (int i = 1; i <= 200; ++i)
            m.advanceTo(i * 1.0);
        const double before = m.trueConcentration(200.0) - sp.concentration_ppm;
        // 设定值取 10 ppm 而不是 0：避免 max(0, …) 把负的残留游走掩盖掉
        SimParams off = sp;
        off.concentration_ppm = 10.0;
        off.concWalk_ppm = 0.0;
        m.setParams(off);
        m.advanceTo(201.0);
        std::printf("    游走累积 %.3f ppm，关闭游走后浓度 %.6f ppm（设定 10）\n", before, m.trueConcentration(201.0));
        CHECK(std::fabs(before) > 1e-3, "前置条件：游走应已累积，实际 %.6f", before);
        CHECK(m.trueConcentration(201.0) == 10.0, "浓度=%.6f", m.trueConcentration(201.0));
    });

    std::printf("\n%d 项检查，%d 项失败\n", g_checks, g_failed);
    return g_failed == 0 ? 0 : 1;
}
