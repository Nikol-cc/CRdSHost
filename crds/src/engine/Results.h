// 处理结果类型与 TXT 存储（规格书 3.8，本期只做 TXT）
#pragma once

#include "../acq/AcqTypes.h"
#include "../algo/ExpFit.h"
#include "../dsp/Dsp.h"

#include <cstdint>
#include <fstream>
#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace crds {

// 每次拟合一行
struct FitRow {
    uint64_t seq = 0;          // 本组第一条原始波形序号
    int64_t hostTimeMs = 0;
    double wavenumber = 0.0;
    int scanIndex = -1;
    uint64_t scanCycle = 0;
    double tau_us = 0.0;
    double tauStdErr_us = 0.0;
    double A_mV = 0.0;
    double B_mV = 0.0;
    double r2 = 0.0;
    double snr = 0.0;
    bool valid = false;        // 通过 R² 筛选
    double alpha_cm = 0.0;     // 吸收系数 cm^-1（τ0 未标定时为 0）
    double conc_ppm = 0.0;
    double concKalman_ppm = 0.0;
    double reflectivity = 0.0; // 由 τ0 反演
    double loss = 0.0;         // 单程附加损耗
    int spikesRemoved = 0;
    int iterations = 0;
};

// 同一波长多组测量统计
struct GroupRow {
    uint64_t scanCycle = 0;
    int scanIndex = -1;
    double wavenumber = 0.0;
    int64_t hostTimeMs = 0;
    uint64_t n = 0;
    double tauMean_us = 0.0;
    double tauStd_us = 0.0;
    double tauVar_us2 = 0.0;
    double alphaMean_cm = 0.0;
    double alphaStd_cm = 0.0;
};

// 一帧显示数据（降频后送界面）
struct DisplayFrame {
    double dt = 0.0;
    int preTrigger = 0;
    std::vector<float> raw;       // 最近一条原始波形
    std::vector<float> rawTtl;
    std::vector<float> averaged;  // 平均 + 去毛刺后
    FitWindow window;
    FitResult fit;                // model/residual 对应 window.start 起
    FitRow row;
    bool hasFit = false;
};

class ResultWriter {
public:
    ~ResultWriter();
    // 在 root/YYYY-MM-DD/<sampleId>/ 下建 fit_/rejected_/stats_HHMMSS.txt，meta 写进表头。
    // 时间戳 HHMMSS（冲突时加 _2、_3…）也避开同目录已有的 raw_<时间戳>.tdms，供原始波形 TDMS 共用
    bool open(const std::string &root, const std::string &sampleId,
              const std::vector<std::pair<std::string, std::string>> &meta, std::string *err);
    void writeFit(const FitRow &r);   // valid 写 fit_，否则写 rejected_（低质量单独归档）
    void writeGroup(const GroupRow &g);
    void flush();
    void close();                     // 关闭后把文件设为只读
    void abandon();                   // 关闭并删除本次刚建的结果文件（开始录制的后续步骤失败时用）
    bool isOpen() const { return m_open; }
    std::string directory() const { return m_dir; }
    std::string stamp() const { return m_stamp; }  // 本次文件名里的时间戳，例如 "153012" 或 "153012_2"

private:
    bool m_open = false;
    std::string m_dir;
    std::string m_stamp;
    std::vector<std::string> m_paths;
    std::ofstream m_fit, m_rejected, m_stats;
};

std::string sanitizeFileName(const std::string &s);

} // namespace crds
