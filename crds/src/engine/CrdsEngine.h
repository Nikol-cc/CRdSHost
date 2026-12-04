// CRDS 处理引擎：采集 → 有界队列 → 平均/去毛刺/区间 → 拟合 → 反演/统计/卡尔曼 → 回调
// 纯 C++17，不依赖 Qt；回调在处理线程里调用（界面层负责转到 UI 线程）
#pragma once

#include "../acq/IDigitizer.h"
#include "../algo/Analysis.h"
#include "../algo/ExpFit.h"
#include "../dsp/Dsp.h"
#include "RawTdms.h"
#include "Results.h"

#include <atomic>
#include <functional>
#include <memory>
#include <mutex>
#include <thread>

namespace crds {

struct ProcParams {
    WindowParams window;
    bool despike = true;
    int hampelHalfWindow = 3;
    double hampelK = 5.0;          // 阈值 = k × 全局稳健 σ
    double r2Threshold = 0.995;   // 低于此值的拟合不参与统计，单独归档
    double snrThreshold = 50.0;   // 连续低于此值提示调光路
    int snrAlarmCount = 10;       // 连续多少次低 SNR 才报警
    PhysParams phys;
    double kalmanQ = 0.05;
    double kalmanR = 4.0;
    int frameIntervalMs = 33;     // 显示帧最小间隔（约 30fps）
    size_t queueCapacity = 4096;
};

struct EngineStats {
    uint64_t received = 0;
    uint64_t dropped = 0;
    uint64_t averaged = 0;
    uint64_t fitted = 0;
    uint64_t valid = 0;
    uint64_t rejected = 0;
    uint64_t fitFailed = 0;
    size_t queueDepth = 0;
    double fitsPerSecond = 0.0;
    double tau0_us = 0.0;
    bool recording = false;
    uint64_t rawTdmsRecords = 0;  // 本次录制已写进原始波形 TDMS 的条数
    uint64_t rawTdmsBytes = 0;    // 本次录制原始波形 TDMS 的字节数（含已分卷关闭的文件）
    bool rawTdmsActive = false;   // 正在写原始波形 TDMS（未开启或写入失败后为 false）
};

// 录制选项（开始录制时生效）
struct RecordingOptions {
    RawTdmsOptions rawTdms;  // 原始波形 TDMS：模式、单文件上限（S2.4b，docs/tdms.md 第 5 节）
};

class CrdsEngine {
public:
    struct Callbacks {
        std::function<void(std::shared_ptr<const DisplayFrame>)> frame;  // 已降频
        std::function<void(const FitRow &)> row;                         // 每次拟合
        std::function<void(const GroupRow &)> group;                     // 每组统计
        // 一个扫描周期完成：各波长点统计、本周期浓度、卡尔曼平滑后浓度（ppm）
        std::function<void(const std::vector<GroupRow> &, double, double)> spectrum;
        std::function<void(FaultCode, const std::string &)> fault;
        std::function<void(int level, const std::string &)> log;         // 0 DEBUG 1 INFO 2 WARN 3 ERROR
    };

    CrdsEngine();
    ~CrdsEngine();

    // 更换采集卡（会先停止采集）。录制中拒绝更换并返回 false：录制文件的 digitizer 元数据在开始录制时写定，
    // 换卡后继续写会把新卡数据记在旧卡名下。成功更换后清除 τ0（含缓存）：τ0 属于原来那套采集链，
    // 由调用方重新下发可信的标定值（setParams / setTau0us / 空腔标定）
    bool setDigitizer(std::unique_ptr<IDigitizer> d, std::string *err = nullptr);
    IDigitizer *digitizer() const { return m_digitizer.get(); }

    void setCallbacks(Callbacks cb);  // 只能在停止状态调用
    void setParams(const ProcParams &p);  // 线程安全，下一条数据生效
    ProcParams params() const;

    std::vector<SelfTestItem> selfTest(const AcqConfig &cfg);
    bool start(const AcqConfig &cfg, std::string *err);
    void stop();
    bool running() const { return m_running.load(); }

    // 空腔标定：取接下来 n 次有效拟合的 τ 平均值作为 τ0。
    // 只统计参数版本 >= minConfigVersion 的数据（切换到空腔参数后的波形），旧数据和跨版本的平均不计入。
    // 重复调用会丢弃上一轮的累计重新开始；请求在处理线程里生效，线程安全。
    void calibrateEmptyCavity(int n = 50, uint64_t minConfigVersion = 0);
    void cancelCalibration();
    bool calibrating() const { return m_calibActive.load(); }
    void setTau0us(double tau0_us);

    // 开始录制：TXT 结果写到 root/日期/样品编号/；opt.rawTdms.mode 不为 Off 时同目录另写 raw_<时间>.tdms。
    // TDMS 打不开时整次录制失败（已建的 TXT 文件删除）；录制中 TDMS 写入失败只停 TDMS、记错误日志，TXT 照常
    bool startRecording(const std::string &root, const std::string &sampleId, std::string *err,
                        const RecordingOptions &opt = RecordingOptions());
    void stopRecording();
    bool recording() const { return m_recording.load(); }

    EngineStats stats() const;

    // 测试用：不经过采集卡，直接在调用线程里处理一条原始数据
    void processForTest(const Record &r, int averages = 1);

private:
    void processLoop();
    void handleRecord(const Record &r);
    void finishGroup(int64_t timeMs);
    void completeSpectrum();
    void emitLog(int level, const std::string &msg);
    // 处理线程调用。groupStart：这条是否开始了在线平均的新一组（见 RawTdmsWriter::write）
    void writeRawTdms(const Record &r, int averagesApplied, bool groupStart = true);

    std::unique_ptr<IDigitizer> m_digitizer;
    Callbacks m_cb;
    BoundedQueue<std::shared_ptr<Record>> m_queue;
    std::thread m_worker;
    std::atomic<bool> m_running{false};
    std::atomic<bool> m_stop{false};

    mutable std::mutex m_paramMutex;
    ProcParams m_params;
    bool m_paramsDirty = true;

    // 以下只在处理线程中访问（或停止时）
    ProcParams m_p;
    Averager m_averager;
    Kalman1D m_kalman;
    std::shared_ptr<const Record> m_lastRaw;
    int64_t m_lastFrameMs = 0;
    int m_lowSnrRun = 0;
    int64_t m_lastSnrAlarmMs = 0;
    int64_t m_lastNoSignalMs = 0;
    // 当前统计组
    bool m_groupActive = false;
    int m_groupScanIndex = -1;
    uint64_t m_groupCycle = 0;
    double m_groupNu = 0.0;
    RunningStats m_groupTau, m_groupAlpha;
    std::vector<GroupRow> m_spectrum;
    uint64_t m_spectrumCycle = 0;
    bool m_haveScanPos = false;
    uint64_t m_scanPosCycle = 0;
    int m_scanPosIndex = -1;
    // 标定：请求由控制线程写入 pending，处理线程取走后才改动累计状态
    std::mutex m_calibMutex;
    int m_calibPendingN = -1;            // -1 无请求；0 取消；>0 开始新一轮
    uint64_t m_calibPendingMinVersion = 0;
    std::atomic<bool> m_calibActive{false};
    int m_calibRemaining = 0;            // 以下只在处理线程访问
    uint64_t m_calibMinVersion = 0;
    RunningStats m_calibStats;

    mutable std::mutex m_statsMutex;
    EngineStats m_stats;
    std::atomic<double> m_tau0_s{0.0};
    int64_t m_rateWindowStart = 0;
    uint64_t m_rateWindowFits = 0;

    std::mutex m_writerMutex;
    ResultWriter m_writer;
    std::atomic<bool> m_recording{false};
    int64_t m_lastFlushMs = 0;
    // 原始波形 TDMS：写入器受 m_writerMutex 保护；模式和计数用原子量，处理线程和界面读统计时不用加锁
    RawTdmsWriter m_raw;
    bool m_rawRequested = false;  // 本次录制开了 TDMS（受 m_writerMutex 保护）
    std::atomic<int> m_rawMode{static_cast<int>(RawTdmsMode::Off)};
    std::atomic<uint64_t> m_rawRecords{0};
    std::atomic<uint64_t> m_rawBytes{0};
};

int64_t nowMs();

} // namespace crds
