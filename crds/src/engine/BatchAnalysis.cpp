// 离线批量分析（规格书 3.6-4，方案 004 S2.7a）
#include "BatchAnalysis.h"

#include "../algo/Analysis.h"
#include "../algo/ExpFit.h"
#include "../dsp/Dsp.h"
#include "Tdms.h"
#include "Xlsx.h"

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <limits>
#include <locale>
#include <map>
#include <sstream>

namespace fs = std::filesystem;

namespace crds {
namespace batch {

namespace {

std::string fileLabel(const std::string &path)
{
    std::string name;
    try {
        name = fs::u8path(path).filename().u8string();
    } catch (...) {
        name.clear();
    }
    return name.empty() ? path : name;
}

std::string fileError(const std::string &path, const std::string &msg)
{
    return "文件 “" + fileLabel(path) + "”：" + msg;
}

void setErr(std::string *err, const std::string &msg)
{
    if (err)
        *err = msg;
}

// 数值属性 → double；不是数值类型返回 false
bool numericValue(const tdms::Value *v, double *out)
{
    if (!v)
        return false;
    if (const auto *x = std::get_if<int32_t>(v))
        *out = static_cast<double>(*x);
    else if (const auto *x2 = std::get_if<int64_t>(v))
        *out = static_cast<double>(*x2);
    else if (const auto *x3 = std::get_if<uint32_t>(v))
        *out = static_cast<double>(*x3);
    else if (const auto *x4 = std::get_if<uint64_t>(v))
        *out = static_cast<double>(*x4);
    else if (const auto *x5 = std::get_if<double>(v))
        *out = *x5;
    else
        return false;
    return true;
}

std::string fmt(double v, int precision = 6)
{
    std::ostringstream os;
    os.imbue(std::locale::classic());
    os.precision(precision);
    os << v;
    return os.str();
}

// 与区域设置无关地解析一个数，整串都要用掉；接受 nan / inf（ostream 输出的写法）
bool parseNumber(const std::string &s, double *out)
{
    if (s.empty())
        return false;
    std::string t = s;
    std::transform(t.begin(), t.end(), t.begin(), [](char c) {
        return (c >= 'A' && c <= 'Z') ? static_cast<char>(c - 'A' + 'a') : c;
    });
    if (t == "nan" || t == "-nan" || t == "+nan") {
        *out = std::numeric_limits<double>::quiet_NaN();
        return true;
    }
    if (t == "inf" || t == "+inf" || t == "infinity") {
        *out = std::numeric_limits<double>::infinity();
        return true;
    }
    if (t == "-inf" || t == "-infinity") {
        *out = -std::numeric_limits<double>::infinity();
        return true;
    }
    std::istringstream is(s);
    is.imbue(std::locale::classic());
    double v = 0.0;
    is >> v;
    if (is.fail())
        return false;
    is >> std::ws;
    if (!is.eof())
        return false;
    *out = v;
    return true;
}

std::vector<std::string> splitTabs(const std::string &line)
{
    std::vector<std::string> out;
    size_t start = 0;
    while (true) {
        const size_t p = line.find('\t', start);
        if (p == std::string::npos) {
            out.push_back(line.substr(start));
            break;
        }
        out.push_back(line.substr(start, p - start));
        start = p + 1;
    }
    return out;
}

// 导入值转整数前的范围检查。非有限值或超出目标类型范围的浮点数直接转换是未定义行为，
// 必须先挡掉。上限取略小于 2^63 / 2^64 的值，保证边界本身能精确转换。
constexpr double kI64Limit = 9.2e18;            // < 2^63 ≈ 9.223e18
constexpr double kU64Limit = 1.8e19;            // < 2^64 ≈ 1.845e19
constexpr double kIntLimit = 2147483647.0;      // INT_MAX
constexpr double kScanIndexLimit = 1e9;         // 扫描点上限，与原来的截断值一致

bool inRange(double v, double lo, double hi)
{
    return std::isfinite(v) && v >= lo && v <= hi;
}

std::string numText(double v)
{
    std::ostringstream os;
    os.imbue(std::locale::classic());
    os << std::setprecision(10) << v;
    return os.str();
}

// 每条波形一个值的元数据通道
struct PerRecord {
    const tdms::Channel *ch = nullptr;
    std::string name;
};

// 按顺序做分组统计和卡尔曼，与引擎在线处理的规则一致：
// 只统计有效拟合；扫描点（scanIndex、scanCycle）变化时结束一组；固定波长每 repeatGroups 个有效拟合结束一组
class Grouper {
public:
    Grouper(const ProcParams &p, size_t fileIndex, std::vector<BatchGroup> *out)
        : m_p(p), m_file(fileIndex), m_out(out)
    {
        m_kalman.setNoise(p.kalmanQ, p.kalmanR);
    }

    void add(FitRow &row, bool fitOk)
    {
        if (!fitOk)
            return;
        if (m_p.phys.tau0_us > 0.0) {
            if (row.valid && row.scanIndex < 0)
                row.concKalman_ppm = m_kalman.update(row.conc_ppm);
            else
                row.concKalman_ppm = m_kalman.value();
        }
        if (!row.valid)
            return;
        const bool sameKey = m_active && m_scanIndex == row.scanIndex && m_cycle == row.scanCycle;
        if (!sameKey) {
            finish();
            m_active = true;
            m_scanIndex = row.scanIndex;
            m_cycle = row.scanCycle;
            m_nu = row.wavenumber;
        }
        m_tau.add(row.tau_us);
        m_alpha.add(row.alpha_cm);
        m_lastTime = row.hostTimeMs;
        if (row.scanIndex < 0 && m_tau.count() >= static_cast<uint64_t>(std::max(1, m_p.phys.repeatGroups)))
            finish();
    }

    void finish()
    {
        if (!m_active || m_tau.count() == 0) {
            m_active = false;
            return;
        }
        BatchGroup g;
        g.fileIndex = m_file;
        g.group.scanCycle = m_cycle;
        g.group.scanIndex = m_scanIndex;
        g.group.wavenumber = m_nu;
        g.group.hostTimeMs = m_lastTime;
        g.group.n = m_tau.count();
        g.group.tauMean_us = m_tau.mean();
        g.group.tauStd_us = m_tau.stddev();
        g.group.tauVar_us2 = m_tau.variance();
        g.group.alphaMean_cm = m_alpha.mean();
        g.group.alphaStd_cm = m_alpha.stddev();
        m_out->push_back(g);
        m_tau.reset();
        m_alpha.reset();
        m_active = false;
    }

private:
    const ProcParams &m_p;
    size_t m_file;
    std::vector<BatchGroup> *m_out;
    Kalman1D m_kalman;
    bool m_active = false;
    int m_scanIndex = -1;
    uint64_t m_cycle = 0;
    double m_nu = 0.0;
    int64_t m_lastTime = 0;
    RunningStats m_tau, m_alpha;
};

void countRow(BatchFileResult &f, const BatchRow &r)
{
    if (!r.fitOk)
        ++f.failed;
    else if (r.row.valid)
        ++f.valid;
    else
        ++f.rejected;
}

void appendNote(std::string &note, const std::string &add)
{
    if (!note.empty())
        note += "；";
    note += add;
}

} // namespace

FileKind detectFileKind(const std::string &path)
{
    std::string ext;
    try {
        ext = fs::u8path(path).extension().u8string();
    } catch (...) {
        return FileKind::Unknown;
    }
    std::transform(ext.begin(), ext.end(), ext.begin(), [](char c) {
        return (c >= 'A' && c <= 'Z') ? static_cast<char>(c - 'A' + 'a') : c;
    });
    if (ext == ".tdms")
        return FileKind::Tdms;
    if (ext == ".txt")
        return FileKind::FitTxt;
    return FileKind::Unknown;
}

const char *fileKindName(FileKind k)
{
    switch (k) {
    case FileKind::Tdms: return "TDMS 原始波形";
    case FileKind::FitTxt: return "TXT 拟合结果";
    case FileKind::Unknown: return "未知";
    }
    return "未知";
}

std::string validate(const BatchParams &p)
{
    if (p.averages < 1 || p.averages > kMaxAverages)
        return "叠加平均次数超出范围（1 ~ " + std::to_string(kMaxAverages) + "）：" + std::to_string(p.averages);
    if (p.group.empty() || p.channel.empty())
        return "波形所在的组名和通道名不能为空";
    if (!std::isfinite(p.dtOverride_s) || p.dtOverride_s < 0.0)
        return "指定的采样间隔无效";
    if (p.dtOverride_s > 0.0 && (1.0 / p.dtOverride_s < kMinSampleRate || 1.0 / p.dtOverride_s > kMaxSampleRate))
        return "指定的采样间隔对应的采样率超出范围（1 kSa/s ~ 80 MSa/s）";
    if (p.recordLengthOverride < 0 || p.recordLengthOverride > kMaxRecordLength)
        return "指定的每条波形点数超出范围（1 ~ " + std::to_string(kMaxRecordLength) + "）";
    if (!(p.proc.r2Threshold >= 0.0 && p.proc.r2Threshold <= 1.0))
        return "R² 门限必须在 0 ~ 1 之间";
    if (!std::isfinite(p.proc.phys.tau0_us) || p.proc.phys.tau0_us < 0.0)
        return "空腔衰荡时间 τ0 无效";
    if (!(p.proc.phys.cavityLength_m > 0.0) || !std::isfinite(p.proc.phys.cavityLength_m))
        return "腔长必须大于 0";
    return std::string();
}

bool loadTdmsWaveforms(const std::string &path, const BatchParams &p, LoadedWaveforms *out, std::string *err)
{
    *out = LoadedWaveforms();
    tdms::File f;
    std::string e;
    if (!tdms::readFile(path, &f, &e)) {
        const bool nonAscii = std::any_of(path.begin(), path.end(), [](char c) { return static_cast<unsigned char>(c) >= 0x80; });
        if (nonAscii && e.find("无法打开") != std::string::npos)
            e += "（TDMS 读取器暂不支持含中文等非 ASCII 字符的路径，请把文件放到英文路径下）";
        setErr(err, "读取 TDMS 失败：" + e);
        return false;
    }
    const tdms::Channel *sig = f.channel(p.group, p.channel);
    if (!sig) {
        setErr(err, "缺少波形通道 " + p.group + "/" + p.channel);
        return false;
    }

    // 每条点数、采样间隔、触发位置
    long long samples = p.recordLengthOverride;
    if (samples <= 0) {
        double v = 0.0;
        if (!numericValue(tdms::findProperty(sig->props, "wf_samples"), &v)) {
            setErr(err, "波形通道 " + p.group + "/" + p.channel + " 缺少 wf_samples 属性（每条波形点数），可在参数里手动指定");
            return false;
        }
        if (!std::isfinite(v) || v < 1.0 || v > static_cast<double>(kMaxRecordLength)) {
            setErr(err, "wf_samples = " + fmt(v) + " 超出范围（1 ~ " + std::to_string(kMaxRecordLength) + "）");
            return false;
        }
        samples = static_cast<long long>(std::llround(v));
    }
    if (samples < 32) {
        setErr(err, "每条波形只有 " + std::to_string(samples) + " 点，少于拟合需要的 32 点");
        return false;
    }

    double dt = p.dtOverride_s;
    if (!(dt > 0.0)) {
        if (!numericValue(tdms::findProperty(sig->props, "wf_increment"), &dt)) {
            setErr(err, "波形通道缺少 wf_increment 属性（采样间隔），可在参数里手动指定");
            return false;
        }
        if (!std::isfinite(dt) || !(dt > 0.0) || 1.0 / dt < kMinSampleRate || 1.0 / dt > kMaxSampleRate) {
            setErr(err, "wf_increment = " + fmt(dt) + " s 对应的采样率超出范围（1 kSa/s ~ 80 MSa/s）");
            return false;
        }
    }

    long long pre = p.preTriggerOverride;
    if (pre < 0) {
        double off = 0.0;
        if (numericValue(tdms::findProperty(sig->props, "wf_start_offset"), &off)) {
            if (!std::isfinite(off)) {
                setErr(err, "wf_start_offset 不是有限数");
                return false;
            }
            pre = std::llround(-off / dt);
        } else {
            pre = 0;
        }
    }
    if (pre < 0 || pre >= samples - 16) {
        setErr(err, "触发位置 " + std::to_string(pre) + " 超出波形范围（0 ~ " + std::to_string(samples - 17) + "）");
        return false;
    }

    int64_t startMs = 0;
    if (const tdms::Value *v = tdms::findProperty(sig->props, "wf_start_time")) {
        if (const auto *ts = std::get_if<tdms::Timestamp>(v))
            startMs = ts->toUnixMs();
    }

    if (sig->data.empty()) {
        setErr(err, "没有波形数据");
        return false;
    }
    const uint64_t usamples = static_cast<uint64_t>(samples);
    uint64_t n = sig->data.size() / usamples;
    const uint64_t rem = sig->data.size() % usamples;
    out->truncated = f.truncated;
    if (f.truncated)
        appendNote(out->note, "文件最后一段不完整（写入时可能中断），只读出了完整的部分");
    if (rem != 0)
        appendNote(out->note, "最后一条波形不完整（只有 " + std::to_string(rem) + " 点），已忽略");
    if (n == 0) {
        setErr(err, "数据只有 " + std::to_string(sig->data.size()) + " 点，不足一条波形（" + std::to_string(samples) + " 点）");
        return false;
    }
    const bool lenient = f.truncated || rem != 0;

    // 元数据通道：个数与波形条数不一致时，文件不完整则按较少的算，否则报错
    std::vector<PerRecord> meta = {{nullptr, kSeqChannel},        {nullptr, kTimeChannel},
                                   {nullptr, kWavenumberChannel}, {nullptr, kScanIndexChannel},
                                   {nullptr, kScanCycleChannel},  {nullptr, kConfigVersionChannel}};
    for (PerRecord &m : meta) {
        m.ch = f.channel(p.group, m.name);
        if (!m.ch)
            continue;
        const uint64_t c = m.ch->data.size();
        if (c == n)
            continue;
        if (!lenient) {
            setErr(err, "元数据通道 " + p.group + "/" + m.name + " 有 " + std::to_string(c) + " 个值，与波形条数 "
                            + std::to_string(n) + " 不一致");
            return false;
        }
        if (c < n) {
            appendNote(out->note, "元数据通道 " + m.name + " 只有 " + std::to_string(c) + " 个值，只分析前 "
                                      + std::to_string(c) + " 条波形");
            n = c;
        }
    }
    if (n == 0) {
        setErr(err, "元数据通道为空，没有可分析的波形");
        return false;
    }

    // 元数据值：通道不存在或值为 NaN / Inf 时取默认值（与原来一致）；
    // 有限但超出目标类型范围时报错——转换前检查，避免浮点转整数越界的未定义行为
    std::string metaErr;
    auto metaAt = [&](size_t k, uint64_t i, double def, double lo, double hi) {
        const tdms::Channel *ch = meta[k].ch;
        if (!ch)
            return def;
        const double v = ch->data[static_cast<size_t>(i)];
        if (!std::isfinite(v))
            return def;
        if (!inRange(v, lo, hi)) {
            if (metaErr.empty())
                metaErr = "元数据通道 " + p.group + "/" + meta[k].name + " 第 " + std::to_string(i + 1) + " 个值 "
                          + numText(v) + " 超出范围（" + numText(lo) + " ~ " + numText(hi) + "）";
            return def;
        }
        return v;
    };
    const double kHuge = std::numeric_limits<double>::max();

    out->records.resize(static_cast<size_t>(n));
    for (uint64_t i = 0; i < n; ++i) {
        Record &r = out->records[static_cast<size_t>(i)];
        r.seq = static_cast<uint64_t>(metaAt(0, i, static_cast<double>(i), 0.0, kU64Limit));
        r.hostTimeMs = static_cast<int64_t>(std::llround(metaAt(1, i, static_cast<double>(startMs), -kI64Limit, kI64Limit)));
        r.wavenumber = metaAt(2, i, 0.0, -kHuge, kHuge);
        r.scanIndex = static_cast<int>(std::llround(metaAt(3, i, -1.0, -1.0, kScanIndexLimit)));
        r.scanCycle = static_cast<uint64_t>(metaAt(4, i, 0.0, 0.0, kU64Limit));
        r.configVersion = static_cast<uint64_t>(metaAt(5, i, 0.0, 0.0, kU64Limit));
        if (!metaErr.empty()) {
            out->records.clear();
            setErr(err, metaErr);
            return false;
        }
        r.dt = dt;
        r.preTrigger = static_cast<int>(pre);
        r.signal.resize(usamples);
        const double *src = sig->data.data() + i * usamples;
        for (uint64_t k = 0; k < usamples; ++k)
            r.signal[static_cast<size_t>(k)] = static_cast<float>(src[k]);
    }
    return true;
}

bool loadFitTxt(const std::string &path, std::vector<FitRow> *rows, std::string *err)
{
    rows->clear();
    std::ifstream in;
    try {
        in.open(fs::u8path(path), std::ios::in | std::ios::binary);
    } catch (...) {
        setErr(err, "路径无效");
        return false;
    }
    if (!in) {
        setErr(err, "无法打开文件");
        return false;
    }

    std::string line;
    size_t lineNo = 0;
    std::vector<std::string> header;
    std::map<std::string, size_t> col;
    bool sawAny = false;
    bool isStats = false;
    while (std::getline(in, line)) {
        ++lineNo;
        if (lineNo == 1 && line.size() >= 3 && static_cast<unsigned char>(line[0]) == 0xEF
            && static_cast<unsigned char>(line[1]) == 0xBB && static_cast<unsigned char>(line[2]) == 0xBF)
            line.erase(0, 3);  // UTF-8 BOM
        if (!line.empty() && line.back() == '\r')
            line.pop_back();
        if (line.empty())
            continue;
        sawAny = true;
        if (line[0] == '%') {
            if (line.find("group statistics") != std::string::npos)
                isStats = true;
            continue;
        }
        if (header.empty()) {
            header = splitTabs(line);
            for (size_t i = 0; i < header.size(); ++i)
                col[header[i]] = i;
            if (isStats || (col.count("tau_mean_us") && !col.count("tau_us"))) {
                setErr(err, "这是分组统计文件（stats_），只能导入拟合结果文件（fit_ / rejected_）");
                return false;
            }
            if (!col.count("tau_us") || !col.count("R2")) {
                setErr(err, "第 " + std::to_string(lineNo) + " 行：表头缺少 tau_us 或 R2 列，不是拟合结果文件");
                return false;
            }
            continue;
        }
        const std::vector<std::string> f = splitTabs(line);
        if (f.size() != header.size()) {
            setErr(err, "第 " + std::to_string(lineNo) + " 行：有 " + std::to_string(f.size()) + " 列，表头有 "
                            + std::to_string(header.size()) + " 列");
            return false;
        }
        FitRow r;
        std::string bad;       // 第一个不是数值的列
        std::string badRange;  // 第一个无效或超出范围的值（说明文字）
        auto get = [&](const char *name, double def) {
            const auto it = col.find(name);
            if (it == col.end())
                return def;
            double v = 0.0;
            if (!parseNumber(f[it->second], &v)) {
                if (bad.empty())
                    bad = name;
                return def;
            }
            return v;
        };
        // 取值并检查范围：整数列在转换前必须是有限值且在目标类型范围内（否则转换是未定义行为）；
        // 参与筛选、统计、分组的浮点列必须是有限值，否则 NaN / Inf 会污染均值和标准差
        auto getIn = [&](const char *name, double def, double lo, double hi) {
            const double v = get(name, def);
            if (!inRange(v, lo, hi)) {
                if (badRange.empty())
                    badRange = std::string("列 ") + name + " 的值 " + numText(v) + " 无效或超出范围（" + numText(lo)
                               + " ~ " + numText(hi) + "）";
                return def;
            }
            return v;
        };
        const double kHuge = std::numeric_limits<double>::max();
        r.hostTimeMs = static_cast<int64_t>(std::llround(getIn("host_time_ms", 0.0, -kI64Limit, kI64Limit)));
        r.seq = static_cast<uint64_t>(getIn("seq", static_cast<double>(rows->size()), 0.0, kU64Limit));
        r.wavenumber = getIn("wavenumber_cm-1", 0.0, -kHuge, kHuge);
        r.scanCycle = static_cast<uint64_t>(getIn("scan_cycle", 0.0, 0.0, kU64Limit));
        r.scanIndex = static_cast<int>(std::llround(getIn("scan_index", -1.0, -1.0, kScanIndexLimit)));
        r.tau_us = get("tau_us", 0.0);
        // 以下几列只用于显示，允许 NaN / Inf（导出 Excel 时为空单元格）
        r.tauStdErr_us = get("tau_stderr_us", 0.0);
        r.A_mV = get("A_mV", 0.0);
        r.B_mV = get("B_mV", 0.0);
        r.concKalman_ppm = get("conc_kalman_ppm", 0.0);
        r.reflectivity = get("reflectivity", 0.0);
        r.loss = get("loss", 0.0);
        // 参与筛选和统计的列：R² 不会大于 1
        r.r2 = getIn("R2", 0.0, -kHuge, 1.0 + 1e-9);
        r.snr = getIn("SNR", 0.0, -kHuge, kHuge);
        r.alpha_cm = getIn("alpha_cm-1", 0.0, -kHuge, kHuge);
        r.conc_ppm = getIn("conc_ppm", 0.0, -kHuge, kHuge);
        r.spikesRemoved = static_cast<int>(getIn("spikes", 0.0, 0.0, kIntLimit));
        r.iterations = static_cast<int>(getIn("iterations", 0.0, 0.0, kIntLimit));
        if (!bad.empty()) {
            setErr(err, "第 " + std::to_string(lineNo) + " 行：列 " + bad + " 不是数值");
            return false;
        }
        if (!std::isfinite(r.tau_us) || !(r.tau_us > 0.0)) {
            setErr(err, "第 " + std::to_string(lineNo) + " 行：tau_us 必须是正数");
            return false;
        }
        if (!badRange.empty()) {
            setErr(err, "第 " + std::to_string(lineNo) + " 行：" + badRange);
            return false;
        }
        rows->push_back(r);
    }
    if (in.bad()) {
        setErr(err, "读取中断");
        return false;
    }
    if (!sawAny) {
        setErr(err, "文件为空");
        return false;
    }
    if (header.empty()) {
        setErr(err, "没有表头行，不是拟合结果文件");
        return false;
    }
    return true;
}

void applyTau0(FitRow &row, const ProcParams &p)
{
    const double tau0 = p.phys.tau0_us * 1e-6;
    const double tau = row.tau_us * 1e-6;
    if (tau0 > 0.0) {
        row.reflectivity = optics::mirrorReflectivity(p.phys.cavityLength_m, tau0);
        row.alpha_cm = optics::absorptionCoeff(tau, tau0);
        row.loss = optics::singlePassLoss(tau, tau0, p.phys);
        row.conc_ppm = optics::concentrationPpm(row.alpha_cm, p.phys.kPeak);
    } else {
        row.reflectivity = 0.0;
        row.alpha_cm = 0.0;
        row.loss = 0.0;
        row.conc_ppm = 0.0;
        row.concKalman_ppm = 0.0;
    }
}

SingleResult analyzeWaveform(Record &avg, const ProcParams &p)
{
    SingleResult s;
    FitRow &row = s.row;
    row.seq = avg.seq;
    row.hostTimeMs = avg.hostTimeMs;
    row.wavenumber = avg.wavenumber;
    row.scanIndex = avg.scanIndex;
    row.scanCycle = avg.scanCycle;
    if (p.despike)
        row.spikesRemoved = hampelFilter(avg.signal, p.hampelHalfWindow, p.hampelK, avg.preTrigger);

    const FitWindow win = detectFitWindow(avg.signal, avg.dt, avg.preTrigger, p.window);
    if (!win.ok) {
        s.why = win.why.empty() ? "未找到拟合区间" : win.why;
        return s;
    }
    FitOptions opt;
    opt.keepCurves = false;
    const FitResult fit = fitExponential(avg.signal.data() + win.start, win.end - win.start, avg.dt, opt);
    if (!fit.ok) {
        s.why = fit.why.empty() ? "拟合失败" : fit.why;
        return s;
    }
    s.fitOk = true;
    row.tau_us = fit.tau * 1e6;
    row.tauStdErr_us = fit.tauStdErr * 1e6;
    row.A_mV = fit.A * 1e3;
    row.B_mV = fit.B * 1e3;
    row.r2 = fit.r2;
    row.snr = fit.snr;
    row.iterations = fit.iterations;
    row.valid = fit.r2 >= p.r2Threshold;
    applyTau0(row, p);
    return s;
}

BatchResult runBatch(const std::vector<std::string> &files, const BatchParams &p, const std::atomic<bool> *cancel,
                     const ProgressCallback &progress)
{
    BatchResult res;
    res.summary.files = files.size();
    res.paramError = validate(p);
    if (!res.paramError.empty())
        return res;

    auto cancelled = [&] { return cancel && cancel->load(); };
    RunningStats sTau, sAlpha, sConc, sR2, sSnr;

    for (size_t fi = 0; fi < files.size(); ++fi) {
        BatchFileResult fr;
        fr.path = files[fi];
        fr.kind = detectFileKind(fr.path);
        if (res.summary.cancelled || cancelled()) {
            res.summary.cancelled = true;
            fr.skipped = true;
            fr.error = fileError(fr.path, "已取消，未处理");
            res.files.push_back(fr);
            continue;
        }
        BatchProgress pg;
        pg.fileIndex = fi;
        pg.fileCount = files.size();
        pg.path = fr.path;
        if (progress)
            progress(pg);

        Grouper grouper(p.proc, fi, &res.groups);
        if (fr.kind == FileKind::Tdms) {
            LoadedWaveforms lw;
            std::string e;
            if (!loadTdmsWaveforms(fr.path, p, &lw, &e)) {
                fr.error = fileError(fr.path, e);
                res.files.push_back(fr);
                continue;
            }
            fr.truncated = lw.truncated;
            fr.note = lw.note;
            fr.waveforms = lw.records.size();
            pg.total = fr.waveforms;
            Averager avg;
            avg.setCount(p.averages);
            uint64_t analyzedIndex = 0;
            for (size_t i = 0; i < lw.records.size(); ++i) {
                if (cancelled()) {
                    res.summary.cancelled = true;
                    appendNote(fr.note, "已取消：只处理了前 " + std::to_string(i) + " 条波形");
                    break;
                }
                Record out;
                if (avg.add(lw.records[i], out)) {
                    SingleResult sr = analyzeWaveform(out, p.proc);
                    BatchRow br;
                    br.fileIndex = fi;
                    br.index = analyzedIndex++;
                    br.fitOk = sr.fitOk;
                    br.row = sr.row;
                    if (!sr.fitOk)
                        br.why = "第 " + std::to_string(br.index + 1) + " 条：" + sr.why;
                    grouper.add(br.row, br.fitOk);
                    countRow(fr, br);
                    res.rows.push_back(std::move(br));
                }
                lw.records[i] = Record();  // 处理完即释放，降低峰值内存
                pg.done = i + 1;
                if (progress)
                    progress(pg);
            }
            if (!res.summary.cancelled) {
                const uint64_t dropped = avg.discarded() + static_cast<uint64_t>(avg.pending());
                if (dropped > 0)
                    appendNote(fr.note, std::to_string(dropped) + " 条波形没有凑满一次平均（扫描点变化或在文件末尾），未参与分析");
            }
            fr.analyzed = analyzedIndex;
        } else if (fr.kind == FileKind::FitTxt) {
            std::vector<FitRow> rows;
            std::string e;
            if (!loadFitTxt(fr.path, &rows, &e)) {
                fr.error = fileError(fr.path, e);
                res.files.push_back(fr);
                continue;
            }
            if (rows.empty())
                appendNote(fr.note, "没有数据行");
            fr.waveforms = rows.size();
            pg.total = rows.size();
            for (size_t i = 0; i < rows.size(); ++i) {
                if (cancelled()) {
                    res.summary.cancelled = true;
                    appendNote(fr.note, "已取消：只处理了前 " + std::to_string(i) + " 行");
                    break;
                }
                BatchRow br;
                br.fileIndex = fi;
                br.index = i;
                br.fitOk = true;
                br.row = rows[i];
                br.row.valid = br.row.r2 >= p.proc.r2Threshold;  // 按本次门限重新筛选
                if (p.proc.phys.tau0_us > 0.0)
                    applyTau0(br.row, p.proc);  // 指定了 τ0 时重新反演；否则保留文件里的值
                grouper.add(br.row, true);
                countRow(fr, br);
                res.rows.push_back(std::move(br));
                ++fr.analyzed;
                pg.done = i + 1;
                if (progress)
                    progress(pg);
            }
        } else {
            fr.error = fileError(fr.path, "不支持的文件类型（只支持 .tdms 原始波形和 .txt 拟合结果）");
            res.files.push_back(fr);
            continue;
        }
        grouper.finish();
        fr.ok = true;
        res.files.push_back(fr);
    }

    for (const BatchFileResult &f : res.files) {
        if (f.skipped)
            ++res.summary.filesSkipped;
        else if (f.ok)
            ++res.summary.filesOk;
        else
            ++res.summary.filesFailed;
        res.summary.analyzed += f.analyzed;
        res.summary.valid += f.valid;
        res.summary.rejected += f.rejected;
        res.summary.failed += f.failed;
    }
    for (const BatchRow &r : res.rows) {
        if (!r.fitOk || !r.row.valid)
            continue;
        sTau.add(r.row.tau_us);
        sAlpha.add(r.row.alpha_cm);
        sConc.add(r.row.conc_ppm);
        sR2.add(r.row.r2);
        sSnr.add(r.row.snr);
    }
    res.summary.tauMean_us = sTau.mean();
    res.summary.tauStd_us = sTau.stddev();
    res.summary.alphaMean_cm = sAlpha.mean();
    res.summary.alphaStd_cm = sAlpha.stddev();
    res.summary.concMean_ppm = sConc.mean();
    res.summary.concStd_ppm = sConc.stddev();
    res.summary.r2Mean = sR2.mean();
    res.summary.snrMean = sSnr.mean();
    return res;
}

bool exportXlsx(const BatchResult &r, const BatchParams &p, const std::string &utf8Path, std::string *err)
{
    using xlsx::Cell;
    using xlsx::Style;
    if (r.rows.size() + 1 > static_cast<size_t>(xlsx::kMaxRows)) {
        setErr(err, "拟合结果有 " + std::to_string(r.rows.size()) + " 行，超过 Excel 单张表上限 "
                        + std::to_string(xlsx::kMaxRows - 1) + " 行，请分批导出");
        return false;
    }
    if (r.groups.size() + 1 > static_cast<size_t>(xlsx::kMaxRows)) {
        setErr(err, "分组统计行数超过 Excel 单张表上限");
        return false;
    }
    // 不同目录下可能有同名文件（结果文件按日期 / 样品分目录，文件名只有时分秒），
    // 所以结果表写完整路径，并写与“文件”表一致的文件编号（从 1 起），保证能唯一对应回源文件
    auto pathOf = [&](size_t fi) { return fi < r.files.size() ? r.files[fi].path : std::string(); };
    auto fileNo = [](size_t fi) { return Cell::num(static_cast<double>(fi + 1)); };
    auto timeCell = [](int64_t ms) {
        return ms > 0 ? Cell::dateTime(static_cast<double>(ms) / 1000.0) : Cell::empty();
    };

    xlsx::Workbook wb;
    {
        xlsx::Sheet &s = wb.addSheet("拟合结果");
        s.addHeader({"文件编号", "文件", "序号", "波形序列号", "时间", "波数 cm⁻¹", "扫描周期", "扫描点", "τ µs", "τ 标准误 µs",
                     "A mV", "B mV", "R²", "SNR", "有效", "α cm⁻¹", "浓度 ppm", "卡尔曼浓度 ppm", "反射率",
                     "单程损耗", "去毛刺点数", "迭代次数", "说明"});
        s.setFrozenRows(1);
        s.setColumnWidth(0, 10);
        s.setColumnWidth(1, 40);
        s.setColumnWidth(4, 24);
        s.setColumnWidth(22, 40);
        for (const BatchRow &b : r.rows) {
            const FitRow &x = b.row;
            xlsx::Row row;
            row.push_back(fileNo(b.fileIndex));
            row.push_back(Cell::str(pathOf(b.fileIndex)));
            row.push_back(Cell::num(static_cast<double>(b.index + 1)));
            row.push_back(Cell::num(static_cast<double>(x.seq)));
            row.push_back(timeCell(x.hostTimeMs));
            row.push_back(Cell::num(x.wavenumber));
            row.push_back(Cell::num(static_cast<double>(x.scanCycle)));
            row.push_back(Cell::num(x.scanIndex));
            if (b.fitOk) {
                row.push_back(Cell::num(x.tau_us));
                row.push_back(Cell::num(x.tauStdErr_us));
                row.push_back(Cell::num(x.A_mV));
                row.push_back(Cell::num(x.B_mV));
                row.push_back(Cell::num(x.r2));
                row.push_back(Cell::num(x.snr));
                row.push_back(Cell::boolean(x.valid));
                row.push_back(Cell::num(x.alpha_cm));
                row.push_back(Cell::num(x.conc_ppm));
                row.push_back(Cell::num(x.concKalman_ppm));
                row.push_back(Cell::num(x.reflectivity));
                row.push_back(Cell::num(x.loss));
                row.push_back(Cell::num(x.spikesRemoved));
                row.push_back(Cell::num(x.iterations));
                row.push_back(Cell::str(x.valid ? std::string() : "R² 低于门限"));
            } else {
                for (int k = 0; k < 6; ++k)
                    row.push_back(Cell::empty());
                row.push_back(Cell::boolean(false));
                for (int k = 0; k < 5; ++k)
                    row.push_back(Cell::empty());
                row.push_back(Cell::num(x.spikesRemoved));
                row.push_back(Cell::empty());
                row.push_back(Cell::str(b.why));
            }
            s.addRow(std::move(row));
        }
    }
    {
        xlsx::Sheet &s = wb.addSheet("分组统计");
        s.addHeader({"文件编号", "文件", "时间", "扫描周期", "扫描点", "波数 cm⁻¹", "n", "τ 均值 µs", "τ 标准差 µs",
                     "τ 方差 µs²", "α 均值 cm⁻¹", "α 标准差 cm⁻¹"});
        s.setFrozenRows(1);
        s.setColumnWidth(0, 10);
        s.setColumnWidth(1, 40);
        s.setColumnWidth(2, 24);
        for (const BatchGroup &g : r.groups) {
            s.addRow({fileNo(g.fileIndex), Cell::str(pathOf(g.fileIndex)), timeCell(g.group.hostTimeMs),
                      Cell::num(static_cast<double>(g.group.scanCycle)), Cell::num(g.group.scanIndex),
                      Cell::num(g.group.wavenumber), Cell::num(static_cast<double>(g.group.n)),
                      Cell::num(g.group.tauMean_us), Cell::num(g.group.tauStd_us), Cell::num(g.group.tauVar_us2),
                      Cell::num(g.group.alphaMean_cm), Cell::num(g.group.alphaStd_cm)});
        }
    }
    {
        xlsx::Sheet &s = wb.addSheet("文件");
        s.addHeader({"文件编号", "文件", "类型", "状态", "原始波形条数", "分析条数", "有效", "R² 剔除", "拟合失败", "说明"});
        s.setFrozenRows(1);
        s.setColumnWidth(0, 10);
        s.setColumnWidth(1, 40);
        s.setColumnWidth(9, 60);
        for (size_t fi = 0; fi < r.files.size(); ++fi) {
            const BatchFileResult &f = r.files[fi];
            const char *state = f.skipped ? "未处理" : (f.ok ? "完成" : "失败");
            std::string note = f.ok ? f.note : f.error;
            s.addRow({fileNo(fi), Cell::str(f.path), Cell::str(fileKindName(f.kind)), Cell::str(state),
                      Cell::num(static_cast<double>(f.waveforms)), Cell::num(static_cast<double>(f.analyzed)),
                      Cell::num(static_cast<double>(f.valid)), Cell::num(static_cast<double>(f.rejected)),
                      Cell::num(static_cast<double>(f.failed)), Cell::str(note)});
        }
    }
    {
        xlsx::Sheet &s = wb.addSheet("汇总");
        s.addHeader({"项目", "值"});
        s.setColumnWidth(0, 28);
        s.setColumnWidth(1, 20);
        const BatchSummary &m = r.summary;
        auto kv = [&](const char *k, double v) { s.addRow({Cell::str(k), Cell::num(v)}); };
        kv("文件数", static_cast<double>(m.files));
        kv("成功", static_cast<double>(m.filesOk));
        kv("失败", static_cast<double>(m.filesFailed));
        kv("未处理（已取消）", static_cast<double>(m.filesSkipped));
        kv("分析条数", static_cast<double>(m.analyzed));
        kv("有效", static_cast<double>(m.valid));
        kv("R² 剔除", static_cast<double>(m.rejected));
        kv("拟合失败", static_cast<double>(m.failed));
        kv("τ 均值 µs", m.tauMean_us);
        kv("τ 标准差 µs", m.tauStd_us);
        kv("α 均值 cm⁻¹", m.alphaMean_cm);
        kv("α 标准差 cm⁻¹", m.alphaStd_cm);
        kv("浓度均值 ppm", m.concMean_ppm);
        kv("浓度标准差 ppm", m.concStd_ppm);
        kv("R² 均值", m.r2Mean);
        kv("SNR 均值", m.snrMean);
        kv("R² 门限", p.proc.r2Threshold);
        kv("τ0 µs（0 = 未标定）", p.proc.phys.tau0_us);
        kv("腔长 m", p.proc.phys.cavityLength_m);
        kv("峰值吸收系数 cm⁻¹/ppm", p.proc.phys.kPeak);
        kv("叠加平均条数", p.averages);
        kv("每组统计的有效拟合数", p.proc.phys.repeatGroups);
        s.addRow({Cell::str("已取消"), Cell::boolean(m.cancelled)});
    }
    return wb.save(utf8Path, err);
}

} // namespace batch
} // namespace crds
