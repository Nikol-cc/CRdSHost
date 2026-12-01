#include "CrdsEngine.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <sstream>

namespace crds {

int64_t nowMs()
{
    using namespace std::chrono;
    return duration_cast<milliseconds>(system_clock::now().time_since_epoch()).count();
}

CrdsEngine::CrdsEngine() = default;

CrdsEngine::~CrdsEngine()
{
    stop();
    stopRecording();
}

bool CrdsEngine::setDigitizer(std::unique_ptr<IDigitizer> d, std::string *err)
{
    {
        // 录制文件的 digitizer 元数据在开始录制时写定，换卡后不能继续写同一个文件
        std::lock_guard<std::mutex> lk(m_writerMutex);
        if (m_recording.load()) {
            if (err)
                *err = "录制中不能更换采集卡，请先停止录制";
            return false;
        }
    }
    stop();
    m_digitizer = std::move(d);
    // τ0 属于原来那套采集链（例如仿真腔理论值），换卡后不能当作新卡的标定值
    m_tau0_s = 0.0;
    {
        std::lock_guard<std::mutex> lk(m_paramMutex);
        m_params.phys.tau0_us = 0.0;
        m_paramsDirty = true;
    }
    return true;
}

void CrdsEngine::setCallbacks(Callbacks cb)
{
    m_cb = std::move(cb);
}

void CrdsEngine::setParams(const ProcParams &p)
{
    std::lock_guard<std::mutex> lk(m_paramMutex);
    m_params = p;
    m_paramsDirty = true;
    if (p.phys.tau0_us > 0.0)
        m_tau0_s = p.phys.tau0_us * 1e-6;
}

ProcParams CrdsEngine::params() const
{
    std::lock_guard<std::mutex> lk(m_paramMutex);
    return m_params;
}

void CrdsEngine::setTau0us(double tau0_us)
{
    m_tau0_s = tau0_us * 1e-6;
    std::lock_guard<std::mutex> lk(m_paramMutex);
    m_params.phys.tau0_us = tau0_us;
    m_paramsDirty = true;
}

void CrdsEngine::calibrateEmptyCavity(int n, uint64_t minConfigVersion)
{
    std::lock_guard<std::mutex> lk(m_calibMutex);
    m_calibPendingN = std::max(1, n);
    m_calibPendingMinVersion = minConfigVersion;
    m_calibActive = true;
}

void CrdsEngine::cancelCalibration()
{
    std::lock_guard<std::mutex> lk(m_calibMutex);
    m_calibPendingN = 0;
    m_calibActive = false;
}

std::vector<SelfTestItem> CrdsEngine::selfTest(const AcqConfig &cfg)
{
    if (!m_digitizer)
        return {{"采集卡", false, "未设置采集卡"}};
    return m_digitizer->selfTest(cfg);
}

bool CrdsEngine::start(const AcqConfig &cfg, std::string *err)
{
    if (m_running.load())
        return true;
    if (!m_digitizer) {
        if (err)
            *err = "未设置采集卡";
        return false;
    }
    std::string e;
    if (!m_digitizer->open("", &e) || !m_digitizer->configure(cfg, &e)) {
        if (err)
            *err = e;
        if (m_cb.fault && e.find("采样率") != std::string::npos)
            m_cb.fault(FaultCode::SampleRateOutOfRange, e);
        return false;
    }

    {
        std::lock_guard<std::mutex> lk(m_paramMutex);
        m_p = m_params;
        m_paramsDirty = false;
        m_queue.setCapacity(m_p.queueCapacity);
    }
    m_queue.reopen();
    m_averager.setCount(cfg.averages);
    m_averager.reset();
    m_kalman.setNoise(m_p.kalmanQ, m_p.kalmanR);
    m_kalman.reset();
    m_groupActive = false;
    m_spectrum.clear();
    m_haveScanPos = false;
    m_lowSnrRun = 0;
    {
        // 新一次采集不继承上次未完成的标定
        std::lock_guard<std::mutex> lk(m_calibMutex);
        m_calibPendingN = -1;
        m_calibRemaining = 0;
        m_calibStats.reset();
        m_calibActive = false;
    }
    {
        std::lock_guard<std::mutex> lk(m_statsMutex);
        m_stats = EngineStats();
    }
    m_rateWindowStart = nowMs();
    m_rateWindowFits = 0;

    m_digitizer->setCallbacks(
        [this](Record &&r) {
            {
                std::lock_guard<std::mutex> lk(m_statsMutex);
                ++m_stats.received;
            }
            if (m_queue.push(std::make_shared<Record>(std::move(r)))) {
                uint64_t dropped;
                {
                    std::lock_guard<std::mutex> lk(m_statsMutex);
                    dropped = ++m_stats.dropped;
                }
                if (dropped == 1 || dropped % 1000 == 0) {
                    if (m_cb.fault)
                        m_cb.fault(FaultCode::QueueOverflow, "处理速度跟不上采集，已丢弃 " + std::to_string(dropped) + " 条波形");
                }
            }
        },
        [this](FaultCode c, const std::string &msg) {
            if (c == FaultCode::DeviceLost) {
                // 硬件掉线：自动暂停，已采集数据照常处理完并落盘（规格书 3.10-4）
                std::lock_guard<std::mutex> lk(m_writerMutex);
                m_writer.flush();
            }
            if (m_cb.fault)
                m_cb.fault(c, msg);
        });

    m_stop = false;
    m_running = true;
    m_worker = std::thread(&CrdsEngine::processLoop, this);
    if (!m_digitizer->start()) {
        stop();
        if (err)
            *err = "采集卡启动失败";
        return false;
    }
    emitLog(1, "开始采集：" + m_digitizer->model());
    return true;
}

void CrdsEngine::stop()
{
    if (m_digitizer)
        m_digitizer->stop();
    if (!m_running.load() && !m_worker.joinable())
        return;
    m_stop = true;
    m_queue.close();
    if (m_worker.joinable())
        m_worker.join();
    m_running = false;
    {
        std::lock_guard<std::mutex> lk(m_writerMutex);
        m_writer.flush();
    }
    emitLog(1, "采集已停止");
}

bool CrdsEngine::startRecording(const std::string &root, const std::string &sampleId, std::string *err)
{
    const ProcParams p = params();
    std::vector<std::pair<std::string, std::string>> meta;
    auto add = [&](const std::string &k, double v) {
        std::ostringstream os;
        os.precision(10);
        os << v;
        meta.emplace_back(k, os.str());
    };
    add("cavity_length_m", p.phys.cavityLength_m);
    add("sample_index", p.phys.sampleIndex);
    add("sample_thickness_m", p.phys.sampleThickness_m);
    add("front_mirror_T", p.phys.frontMirrorT);
    add("detector_response_V_per_W", p.phys.detectorResponse_V_per_W);
    add("tau0_us", m_tau0_s.load() * 1e6);
    add("kpeak_cm-1_per_ppm", p.phys.kPeak);
    add("r2_threshold", p.r2Threshold);
    add("guard_us", p.window.guard_us);
    if (m_digitizer)
        meta.emplace_back("digitizer", m_digitizer->model());
    std::lock_guard<std::mutex> lk(m_writerMutex);
    const bool ok = m_writer.open(root, sampleId, meta, err);
    if (ok) {
        m_recording = true;
        emitLog(1, "开始录制：" + m_writer.directory());
    }
    return ok;
}

void CrdsEngine::stopRecording()
{
    std::lock_guard<std::mutex> lk(m_writerMutex);
    m_recording = false;
    if (m_writer.isOpen()) {
        m_writer.close();
        emitLog(1, "录制已停止，文件已设为只读");
    }
}

EngineStats CrdsEngine::stats() const
{
    std::lock_guard<std::mutex> lk(m_statsMutex);
    EngineStats s = m_stats;
    s.queueDepth = m_queue.size();
    s.tau0_us = m_tau0_s.load() * 1e6;
    s.recording = m_recording.load();
    return s;
}

void CrdsEngine::emitLog(int level, const std::string &msg)
{
    if (m_cb.log)
        m_cb.log(level, msg);
}

void CrdsEngine::processLoop()
{
    std::shared_ptr<Record> r;
    while (true) {
        if (!m_queue.pop(r, std::chrono::milliseconds(50))) {
            if (m_stop.load())
                break;
            continue;
        }
        handleRecord(*r);
    }
    // 队列关闭后剩余数据已在上面处理完
    finishGroup(nowMs());
}

void CrdsEngine::processForTest(const Record &r, int averages)
{
    m_averager.setCount(averages);
    if (!m_running.load()) {
        std::lock_guard<std::mutex> lk(m_paramMutex);
        if (m_paramsDirty) {
            m_p = m_params;
            m_paramsDirty = false;
            m_kalman.setNoise(m_p.kalmanQ, m_p.kalmanR);
        }
    }
    handleRecord(r);
}

void CrdsEngine::finishGroup(int64_t timeMs)
{
    if (!m_groupActive || m_groupTau.count() == 0) {
        m_groupActive = false;
        return;
    }
    GroupRow g;
    g.scanCycle = m_groupCycle;
    g.scanIndex = m_groupScanIndex;
    g.wavenumber = m_groupNu;
    g.hostTimeMs = timeMs;
    g.n = m_groupTau.count();
    g.tauMean_us = m_groupTau.mean();
    g.tauStd_us = m_groupTau.stddev();
    g.tauVar_us2 = m_groupTau.variance();
    g.alphaMean_cm = m_groupAlpha.mean();
    g.alphaStd_cm = m_groupAlpha.stddev();
    m_groupTau.reset();
    m_groupAlpha.reset();
    m_groupActive = false;

    {
        std::lock_guard<std::mutex> lk(m_writerMutex);
        m_writer.writeGroup(g);
    }
    if (m_cb.group)
        m_cb.group(g);

    if (g.scanIndex >= 0) {
        if (!m_spectrum.empty() && g.scanCycle != m_spectrumCycle)
            m_spectrum.clear();
        m_spectrumCycle = g.scanCycle;
        m_spectrum.push_back(g);
    }
}

void CrdsEngine::completeSpectrum()
{
    if (m_spectrum.empty())
        return;
    // 浓度：本周期最大吸收（线中心附近）/ kPeak，再做卡尔曼。S2 改为 Voigt 拟合积分面积
    double alphaMax = 0.0;
    for (const auto &g : m_spectrum)
        alphaMax = std::max(alphaMax, g.alphaMean_cm);
    double conc = 0.0, concK = 0.0;
    if (m_tau0_s.load() > 0.0) {
        conc = optics::concentrationPpm(alphaMax, m_p.phys.kPeak);
        concK = m_kalman.update(conc);
    }
    if (m_cb.spectrum)
        m_cb.spectrum(m_spectrum, conc, concK);
    m_spectrum.clear();
}

void CrdsEngine::handleRecord(const Record &raw)
{
    {
        std::lock_guard<std::mutex> lk(m_paramMutex);
        if (m_paramsDirty) {
            m_p = m_params;
            m_paramsDirty = false;
            m_kalman.setNoise(m_p.kalmanQ, m_p.kalmanR);
        }
    }
    {
        // 取走标定请求：开始新一轮或取消，都先清空上一轮的累计
        std::lock_guard<std::mutex> lk(m_calibMutex);
        if (m_calibPendingN >= 0) {
            m_calibStats.reset();
            m_calibRemaining = m_calibPendingN;
            m_calibMinVersion = m_calibPendingMinVersion;
            m_calibPendingN = -1;
        }
    }

    // 保留最近一条原始波形供显示（只在要出帧时才拷贝）
    const int64_t now = nowMs();
    const bool wantFrame = (now - m_lastFrameMs) >= m_p.frameIntervalMs;
    if (wantFrame || !m_lastRaw)
        m_lastRaw = std::make_shared<Record>(raw);

    // 扫描进入新周期：先把上一周期的光谱发出去
    if (raw.scanIndex >= 0) {
        if (m_haveScanPos && (raw.scanCycle != m_scanPosCycle || raw.scanIndex != m_scanPosIndex)) {
            finishGroup(now);
            if (raw.scanCycle != m_scanPosCycle)
                completeSpectrum();
        }
        m_haveScanPos = true;
        m_scanPosCycle = raw.scanCycle;
        m_scanPosIndex = raw.scanIndex;
    }

    Record avg;
    if (!m_averager.add(raw, avg))
        return;
    {
        std::lock_guard<std::mutex> lk(m_statsMutex);
        ++m_stats.averaged;
    }

    int spikes = 0;
    if (m_p.despike)
        spikes = hampelFilter(avg.signal, m_p.hampelHalfWindow, m_p.hampelK, avg.preTrigger);

    const FitWindow win = detectFitWindow(avg.signal, avg.dt, avg.preTrigger, m_p.window);
    FitResult fit;
    FitRow row;
    row.seq = avg.seq;
    row.hostTimeMs = avg.hostTimeMs;
    row.wavenumber = avg.wavenumber;
    row.scanIndex = avg.scanIndex;
    row.scanCycle = avg.scanCycle;
    row.spikesRemoved = spikes;

    if (!win.ok) {
        {
            std::lock_guard<std::mutex> lk(m_statsMutex);
            ++m_stats.fitFailed;
        }
        if (win.noSignal && now - m_lastNoSignalMs > 5000) {
            m_lastNoSignalMs = now;
            if (m_cb.fault)
                m_cb.fault(FaultCode::ChannelOpen, win.why);
        }
    } else {
        FitOptions opt;
        opt.keepCurves = wantFrame;
        fit = fitExponential(avg.signal.data() + win.start, win.end - win.start, avg.dt, opt);
        {
            std::lock_guard<std::mutex> lk(m_statsMutex);
            ++m_stats.fitted;
            if (!fit.ok)
                ++m_stats.fitFailed;
        }
    }

    const bool fitOk = win.ok && fit.ok;
    if (fitOk) {
        row.tau_us = fit.tau * 1e6;
        row.tauStdErr_us = fit.tauStdErr * 1e6;
        row.A_mV = fit.A * 1e3;
        row.B_mV = fit.B * 1e3;
        row.r2 = fit.r2;
        row.snr = fit.snr;
        row.iterations = fit.iterations;
        row.valid = fit.r2 >= m_p.r2Threshold;

        // 空腔标定
        if (row.valid && m_calibRemaining > 0 && avg.configVersion >= m_calibMinVersion) {
            m_calibStats.add(fit.tau);
            if (--m_calibRemaining == 0) {
                const double t0 = m_calibStats.mean();
                m_calibStats.reset();
                setTau0us(t0 * 1e6);
                m_calibActive = false;  // 在 τ0 写入之后才清标志，界面看到"完成"时一定能读到新 τ0
                std::ostringstream os;
                os.precision(6);
                os << "空腔标定完成：τ0 = " << t0 * 1e6 << " µs，反射率 R = "
                   << optics::mirrorReflectivity(m_p.phys.cavityLength_m, t0);
                emitLog(1, os.str());
            }
        }

        const double tau0 = m_tau0_s.load();
        if (tau0 > 0.0) {
            row.reflectivity = optics::mirrorReflectivity(m_p.phys.cavityLength_m, tau0);
            row.alpha_cm = optics::absorptionCoeff(fit.tau, tau0);
            row.loss = optics::singlePassLoss(fit.tau, tau0, m_p.phys);
            row.conc_ppm = optics::concentrationPpm(row.alpha_cm, m_p.phys.kPeak);
            if (row.valid && row.scanIndex < 0)
                row.concKalman_ppm = m_kalman.update(row.conc_ppm);
            else
                row.concKalman_ppm = m_kalman.value();
        }

        // SNR 报警（规格书 3.3-2）
        if (fit.snr < m_p.snrThreshold) {
            if (++m_lowSnrRun >= m_p.snrAlarmCount && now - m_lastSnrAlarmMs > 10000) {
                m_lastSnrAlarmMs = now;
                std::ostringstream os;
                os.precision(3);
                os << "信噪比 " << fit.snr << " 低于阈值 " << m_p.snrThreshold << "，请重新调节光路";
                if (m_cb.fault)
                    m_cb.fault(FaultCode::LowSnr, os.str());
            }
        } else {
            m_lowSnrRun = 0;
        }

        // 分组统计（只统计有效拟合）
        if (row.valid) {
            const bool sameKey = m_groupActive && m_groupScanIndex == row.scanIndex && m_groupCycle == row.scanCycle;
            if (!sameKey) {
                finishGroup(now);
                m_groupActive = true;
                m_groupScanIndex = row.scanIndex;
                m_groupCycle = row.scanCycle;
                m_groupNu = row.wavenumber;
            }
            m_groupTau.add(row.tau_us);
            m_groupAlpha.add(row.alpha_cm);
            if (row.scanIndex < 0 && m_groupTau.count() >= static_cast<uint64_t>(std::max(1, m_p.phys.repeatGroups)))
                finishGroup(now);
        }

        {
            std::lock_guard<std::mutex> lk(m_statsMutex);
            if (row.valid)
                ++m_stats.valid;
            else
                ++m_stats.rejected;
        }
        {
            std::lock_guard<std::mutex> lk(m_writerMutex);
            m_writer.writeFit(row);
            if (now - m_lastFlushMs >= 1000) {
                m_lastFlushMs = now;
                m_writer.flush();
            }
        }
        if (m_cb.row)
            m_cb.row(row);

        // 拟合速率
        ++m_rateWindowFits;
        if (now - m_rateWindowStart >= 1000) {
            std::lock_guard<std::mutex> lk(m_statsMutex);
            m_stats.fitsPerSecond = m_rateWindowFits * 1000.0 / static_cast<double>(now - m_rateWindowStart);
            m_rateWindowStart = now;
            m_rateWindowFits = 0;
        }
    }

    if (wantFrame && m_cb.frame) {
        auto f = std::make_shared<DisplayFrame>();
        f->dt = avg.dt;
        f->preTrigger = avg.preTrigger;
        if (m_lastRaw) {
            f->raw = m_lastRaw->signal;
            f->rawTtl = m_lastRaw->ttl;
        }
        f->averaged = std::move(avg.signal);
        f->window = win;
        f->hasFit = fitOk;
        f->fit = std::move(fit);
        f->row = row;
        m_lastFrameMs = now;
        m_cb.frame(f);
    }
}

} // namespace crds
