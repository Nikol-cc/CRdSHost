// 导出一帧仿真数据和一次扫描光谱（frame.csv / spectrum.csv，写到当前目录），用于离线核对算法
#include "acq/SimModel.h"
#include "engine/CrdsEngine.h"
#include <cstdio>
#include <mutex>
using namespace crds;
int main() {
    SimParams sp; sp.spikeProb = 1.0;  // 故意带毛刺
    SimModel m(sp);
    AcqConfig c; c.sampleRate = 10e6; c.recordLength = 4000; c.preTrigger = 200; c.averages = 10;
    CrdsEngine eng;
    ProcParams pp; pp.phys.tau0_us = tau0Seconds(sp) * 1e6; pp.frameIntervalMs = 0;
    eng.setParams(pp);
    std::shared_ptr<const DisplayFrame> last;
    CrdsEngine::Callbacks cb; cb.frame = [&](std::shared_ptr<const DisplayFrame> f) { last = f; };
    eng.setCallbacks(cb);
    Record r;
    for (int k = 0; k < 10; ++k) { m.generate(c, 0.0, sp.lineCenter, r); r.seq = k; eng.processForTest(r, 10); }
    FILE *f = std::fopen("frame.csv", "w");
    std::fprintf(f, "t_us,raw_mV,ttl_V,avg_mV,model_mV,resid_mV\n");
    for (size_t i = 0; i < last->raw.size(); ++i) {
        const int j = static_cast<int>(i) - last->window.start;
        const bool in = j >= 0 && j < static_cast<int>(last->fit.model.size());
        std::fprintf(f, "%.4f,%.4f,%.4f,%.4f,%s,%s\n", (static_cast<int>(i) - c.preTrigger) * 0.1, last->raw[i] * 1e3,
                     last->rawTtl[i], last->averaged[i] * 1e3, in ? std::to_string(last->fit.model[j] * 1e3).c_str() : "",
                     in ? std::to_string(last->fit.residual[j] * 1e3).c_str() : "");
    }
    std::fclose(f);
    std::printf("tau=%.4f us (true %.4f) R2=%.6f SNR=%.0f conc=%.2f ppm start=%d spikes=%d\n", last->fit.tau * 1e6,
                m.trueTau(sp.lineCenter, 0) * 1e6, last->fit.r2, last->fit.snr, last->row.conc_ppm, last->window.start,
                last->row.spikesRemoved);
    // 光谱
    f = std::fopen("spectrum.csv", "w");
    std::fprintf(f, "nu,alpha_true,alpha_meas\n");
    SimParams s2 = sp; s2.spikeProb = 0.05; SimModel m2(s2);
    for (int i = 0; i < scanPointCount(s2); ++i) {
        const double nu = scanWavenumber(s2, i);
        Averager av; av.setCount(10); Record out;
        for (int k = 0; k < 10; ++k) { m2.generate(c, 0, nu, r); r.scanIndex = i; av.add(r, out); }
        hampelFilter(out.signal, 3, 5.0, out.preTrigger);
        auto w = detectFitWindow(out.signal, out.dt, out.preTrigger, WindowParams());
        auto fr = fitExponential(out.signal.data() + w.start, w.end - w.start, out.dt);
        std::fprintf(f, "%.4f,%.6e,%.6e\n", nu, m2.trueAlpha(nu, 0), optics::absorptionCoeff(fr.tau, tau0Seconds(s2)));
    }
    std::fclose(f);
}
