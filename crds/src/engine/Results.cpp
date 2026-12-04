#include "Results.h"

#include <chrono>
#include <ctime>
#include <filesystem>
#include <iomanip>
#include <mutex>
#include <sstream>

namespace fs = std::filesystem;

namespace crds {

namespace {

std::tm localNow()
{
    const std::time_t t = std::time(nullptr);
    std::tm tm{};
#if defined(_WIN32)
    localtime_s(&tm, &t);
#else
    localtime_r(&t, &tm);
#endif
    return tm;
}

std::string fmtTime(const char *f)
{
    const std::tm tm = localNow();
    std::ostringstream os;
    os << std::put_time(&tm, f);
    return os.str();
}

const char *kFitHeader =
    "host_time_ms\tseq\twavenumber_cm-1\tscan_cycle\tscan_index\ttau_us\ttau_stderr_us\tA_mV\tB_mV\t"
    "R2\tSNR\talpha_cm-1\tconc_ppm\tconc_kalman_ppm\treflectivity\tloss\tspikes\titerations";

const char *kStatsHeader =
    "host_time_ms\tscan_cycle\tscan_index\twavenumber_cm-1\tn\ttau_mean_us\ttau_std_us\ttau_var_us2\t"
    "alpha_mean_cm-1\talpha_std_cm-1";

} // namespace

std::string sanitizeFileName(const std::string &s)
{
    std::string out;
    for (char c : s) {
        const unsigned char u = static_cast<unsigned char>(c);
        if (u < 0x20 || std::string("\\/:*?\"<>|").find(c) != std::string::npos)
            out += '_';
        else
            out += c;
    }
    if (out.empty())
        out = "default";
    return out;
}

ResultWriter::~ResultWriter()
{
    close();
}

bool ResultWriter::open(const std::string &root, const std::string &sampleId,
                        const std::vector<std::pair<std::string, std::string>> &meta, std::string *err)
{
    close();
    std::error_code ec;
    // 路径按 UTF-8 处理，Windows 下中文目录也能用
    const fs::path dir = fs::u8path(root) / fmtTime("%Y-%m-%d") / fs::u8path(sanitizeFileName(sampleId));
    fs::create_directories(dir, ec);
    if (ec) {
        if (err)
            *err = "无法创建目录：" + ec.message();
        return false;
    }
    // 每次录制用不冲突的文件名：同一秒内再次录制、或两个工作台写同一样品目录时追加 _2、_3……
    // 绝不截断已有结果文件。进程内用互斥量保证“检查存在 + 创建”不被交错
    static std::mutex s_nameMutex;
    std::lock_guard<std::mutex> nameLock(s_nameMutex);
    const std::string base = fmtTime("%H%M%S");
    fs::path pFit, pRej, pSta;
    std::string stamp;
    bool found = false;
    for (int n = 1; n <= 999 && !found; ++n) {
        stamp = n == 1 ? base : base + "_" + std::to_string(n);
        pFit = dir / ("fit_" + stamp + ".txt");
        pRej = dir / ("rejected_" + stamp + ".txt");
        pSta = dir / ("stats_" + stamp + ".txt");
        // 原始波形 TDMS 用同一个时间戳（raw_<stamp>.tdms），一并避开
        const fs::path pRaw = dir / ("raw_" + stamp + ".tdms");
        found = !fs::exists(pFit, ec) && !fs::exists(pRej, ec) && !fs::exists(pSta, ec) && !fs::exists(pRaw, ec);
    }
    if (!found) {
        if (err)
            *err = "同一秒内录制次数过多，无法生成不冲突的文件名";
        return false;
    }

    m_fit.open(pFit, std::ios::out);
    m_rejected.open(pRej, std::ios::out);
    m_stats.open(pSta, std::ios::out);
    if (!m_fit || !m_rejected || !m_stats) {
        if (err)
            *err = "无法创建结果文件";
        m_fit.close();
        m_rejected.close();
        m_stats.close();
        return false;
    }

    // 表头：% 开头的行是元数据，Matlab: readtable(f,'FileType','text','Delimiter','\t','CommentStyle','%')
    auto writeMeta = [&](std::ofstream &f, const char *kind, const char *cols) {
        f << "% CRDS " << kind << "\n";
        f << "% created\t" << fmtTime("%Y-%m-%d %H:%M:%S") << "\n";
        f << "% sample\t" << sampleId << "\n";
        for (const auto &kv : meta)
            f << "% " << kv.first << "\t" << kv.second << "\n";
        f << cols << "\n";
    };
    writeMeta(m_fit, "fit results (valid)", kFitHeader);
    writeMeta(m_rejected, "fit results (rejected by R2 threshold)", kFitHeader);
    writeMeta(m_stats, "group statistics", kStatsHeader);

    m_dir = dir.u8string();
    m_stamp = stamp;
    m_paths = {pFit.u8string(), pRej.u8string(), pSta.u8string()};
    m_open = true;
    return true;
}

void ResultWriter::writeFit(const FitRow &r)
{
    if (!m_open)
        return;
    std::ofstream &f = r.valid ? m_fit : m_rejected;
    f << r.hostTimeMs << '\t' << r.seq << '\t' << std::setprecision(10) << r.wavenumber << '\t' << r.scanCycle
      << '\t' << r.scanIndex << '\t' << std::setprecision(9) << r.tau_us << '\t' << r.tauStdErr_us << '\t'
      << r.A_mV << '\t' << r.B_mV << '\t' << r.r2 << '\t' << r.snr << '\t' << r.alpha_cm << '\t' << r.conc_ppm
      << '\t' << r.concKalman_ppm << '\t' << std::setprecision(12) << r.reflectivity << '\t'
      << std::setprecision(9) << r.loss << '\t' << r.spikesRemoved << '\t' << r.iterations << '\n';
}

void ResultWriter::writeGroup(const GroupRow &g)
{
    if (!m_open)
        return;
    m_stats << g.hostTimeMs << '\t' << g.scanCycle << '\t' << g.scanIndex << '\t' << std::setprecision(10)
            << g.wavenumber << '\t' << g.n << '\t' << std::setprecision(9) << g.tauMean_us << '\t' << g.tauStd_us
            << '\t' << g.tauVar_us2 << '\t' << g.alphaMean_cm << '\t' << g.alphaStd_cm << '\n';
}

void ResultWriter::flush()
{
    if (!m_open)
        return;
    m_fit.flush();
    m_rejected.flush();
    m_stats.flush();
}

void ResultWriter::abandon()
{
    if (!m_open)
        return;
    m_fit.close();
    m_rejected.close();
    m_stats.close();
    std::error_code ec;
    for (const auto &p : m_paths)
        fs::remove(fs::u8path(p), ec);
    m_paths.clear();
    m_open = false;
}

void ResultWriter::close()
{
    if (!m_open)
        return;
    m_fit.close();
    m_rejected.close();
    m_stats.close();
    std::error_code ec;
    for (const auto &p : m_paths) {
        const fs::path fp = fs::u8path(p);
        fs::permissions(fp, fs::perms::owner_write | fs::perms::group_write | fs::perms::others_write,
                        fs::perm_options::remove, ec);
    }
    m_paths.clear();
    m_open = false;
}

} // namespace crds
