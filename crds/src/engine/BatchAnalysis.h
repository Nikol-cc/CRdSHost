// 离线批量分析（规格书 3.6-4，方案 004 第 5、6 节 S2.7a）
// 导入 TDMS 原始波形或 TXT 拟合结果，按与在线处理相同的算法批量拟合、筛选、分组统计，并可导出 Excel。
// 纯 C++17，不依赖 Qt；不开线程，在调用线程里同步执行（界面接入时由调用方放到工作线程）。
// 文件约定、处理流程和限制见 docs/batch-analysis.md。
#pragma once

#include "../acq/AcqTypes.h"
#include "CrdsEngine.h"
#include "Results.h"

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <string>
#include <vector>

namespace crds {
namespace batch {

// ---- TDMS 原始波形约定（S2.4b 录制原始波形时按此写入）----
// 组 raw 下：
//   signal         各条波形首尾相接（float 或 double，V），每条 wf_samples 点；
//                  通道属性 wf_increment = 采样间隔 s，wf_start_offset = -preTrigger × dt，
//                  wf_samples = 每条点数，wf_start_time = 第一条的时间（可选）
//   以下为可选的“每条一个值”元数据通道，缺省时按括号里的值：
//   seq（文件内序号）、host_time_ms（wf_start_time 或 0）、wavenumber（0）、
//   scan_index（-1，固定波长）、scan_cycle（0）、config_version（0）
constexpr const char *kRawGroup = "raw";
constexpr const char *kSignalChannel = "signal";
constexpr const char *kSeqChannel = "seq";
constexpr const char *kTimeChannel = "host_time_ms";
constexpr const char *kWavenumberChannel = "wavenumber";
constexpr const char *kScanIndexChannel = "scan_index";
constexpr const char *kScanCycleChannel = "scan_cycle";
constexpr const char *kConfigVersionChannel = "config_version";

enum class FileKind {
    Unknown,
    Tdms,    // .tdms：原始波形，重新拟合
    FitTxt,  // .txt：ResultWriter 写的 fit_ / rejected_ 拟合结果，按新参数重新筛选和统计
};

// 按扩展名判断（不区分大小写）
FileKind detectFileKind(const std::string &path);
const char *fileKindName(FileKind k);  // 中文

struct BatchParams {
    ProcParams proc;                // 去毛刺、拟合区间、R² 门限、物理参数（τ0、腔长、kPeak、repeatGroups）、卡尔曼
    int averages = 1;               // 原始波形叠加平均条数 1～500；TDMS 里存的已是平均后波形时填 1
    std::string group = kRawGroup;  // 波形所在的组和通道
    std::string channel = kSignalChannel;
    double dtOverride_s = 0.0;      // > 0 时不用文件里的 wf_increment
    int preTriggerOverride = -1;    // >= 0 时不用文件里的 wf_start_offset
    int recordLengthOverride = 0;   // > 0 时不用文件里的 wf_samples
};

// 返回空字符串表示合法，否则返回中文错误说明
std::string validate(const BatchParams &p);

// ---- 文件读取（公开以便测试和界面预览）----

struct LoadedWaveforms {
    std::vector<Record> records;
    bool truncated = false;  // 文件最后一段不完整（写入时断电等），只读出了完整的部分
    std::string note;        // 非致命提示，例如“最后一条波形不完整，已忽略”
};

// 读 TDMS 原始波形。失败返回 false，err 为中文原因（不含文件名，由调用方加）
bool loadTdmsWaveforms(const std::string &path, const BatchParams &p, LoadedWaveforms *out, std::string *err);

// 读 ResultWriter 写的拟合结果 TXT（fit_ / rejected_）。按表头列名取值，与列顺序无关；
// 必需列 tau_us、R2。错误信息带行号
bool loadFitTxt(const std::string &path, std::vector<FitRow> *rows, std::string *err);

// ---- 单条处理：去毛刺 → 拟合区间 → 指数拟合 → R² 筛选 → τ0 反演，与引擎在线处理一致 ----
struct SingleResult {
    bool fitOk = false;
    std::string why;  // fitOk 为 false 时的原因
    FitRow row;       // 卡尔曼浓度由调用方按顺序填
};
// avg 为平均后的波形；去毛刺会就地修改 avg.signal
SingleResult analyzeWaveform(Record &avg, const ProcParams &p);
// 用 τ0（p.phys.tau0_us）重新计算反射率、吸收系数、单程损耗、浓度；τ0 未标定时清零
void applyTau0(FitRow &row, const ProcParams &p);

// ---- 批量结果 ----

struct BatchRow {
    size_t fileIndex = 0;
    uint64_t index = 0;    // 文件内序号，0 起（TDMS 为平均后的第几条，TXT 为第几行数据）
    bool fitOk = false;    // 拟合成功（TXT 导入的行恒为 true）
    std::string why;       // 拟合失败原因，形如“第 3 条：未找到衰减段……”
    FitRow row;
};

struct BatchGroup {
    size_t fileIndex = 0;
    GroupRow group;
};

struct BatchFileResult {
    std::string path;
    FileKind kind = FileKind::Unknown;
    bool ok = false;        // 文件读取并处理完成
    bool skipped = false;   // 取消后未处理
    bool truncated = false;
    std::string error;      // 失败原因，形如“文件 “a.tdms”：缺少通道 raw/signal”
    std::string note;       // 非致命提示
    uint64_t waveforms = 0; // 读到的原始波形条数（TXT 为数据行数）
    uint64_t analyzed = 0;  // 平均后参与拟合的条数（TXT 为数据行数）
    uint64_t valid = 0;
    uint64_t rejected = 0;  // 拟合成功但 R² 低于门限
    uint64_t failed = 0;    // 拟合区间或拟合失败
};

struct BatchSummary {
    size_t files = 0;
    size_t filesOk = 0;
    size_t filesFailed = 0;
    size_t filesSkipped = 0;
    uint64_t analyzed = 0;
    uint64_t valid = 0;
    uint64_t rejected = 0;
    uint64_t failed = 0;
    // 以下只统计有效（通过 R² 筛选）的拟合
    double tauMean_us = 0.0;
    double tauStd_us = 0.0;
    double alphaMean_cm = 0.0;
    double alphaStd_cm = 0.0;
    double concMean_ppm = 0.0;
    double concStd_ppm = 0.0;
    double r2Mean = 0.0;
    double snrMean = 0.0;
    bool cancelled = false;
};

struct BatchResult {
    std::vector<BatchFileResult> files;
    std::vector<BatchRow> rows;
    std::vector<BatchGroup> groups;
    BatchSummary summary;
    std::string paramError;  // 参数不合法时非空，此时不处理任何文件
};

struct BatchProgress {
    size_t fileIndex = 0;
    size_t fileCount = 0;
    uint64_t done = 0;   // 当前文件已处理的条数
    uint64_t total = 0;  // 当前文件总条数（读完文件后才知道；读之前为 0）
    std::string path;
};
using ProgressCallback = std::function<void(const BatchProgress &)>;

// 依次处理各文件，在调用线程里同步执行。
// 单个文件出错只记在该文件的结果里，不影响其他文件。cancel 置 true 后在下一条处停止，
// 已得到的结果保留，未开始的文件标为 skipped。progress 每处理一条调用一次
BatchResult runBatch(const std::vector<std::string> &files, const BatchParams &p,
                     const std::atomic<bool> *cancel = nullptr, const ProgressCallback &progress = {});

// 导出 Excel：拟合结果、分组统计、文件、汇总四张表。先在内存里生成，失败时不碰目标文件
bool exportXlsx(const BatchResult &r, const BatchParams &p, const std::string &utf8Path, std::string *err);

} // namespace batch
} // namespace crds
