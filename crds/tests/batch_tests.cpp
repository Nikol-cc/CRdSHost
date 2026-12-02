// 离线批量分析（S2.7a）：TDMS 导入、批量拟合、筛选统计、TXT 导入、取消、进度、坏文件、导出 Excel
#include "acq/SimModel.h"
#include "engine/BatchAnalysis.h"
#include "engine/Tdms.h"

#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <limits>
#include <random>
#include <string>
#include <vector>

using namespace crds;
namespace fs = std::filesystem;

namespace {

int g_checks = 0;
int g_failed = 0;

void check(bool ok, const char *expr, const char *file, int line)
{
    ++g_checks;
    if (!ok) {
        ++g_failed;
        std::printf("FAIL %s:%d  %s\n", file, line, expr);
    }
}

#define CHECK(x) check((x), #x, __FILE__, __LINE__)

bool contains(const std::string &s, const std::string &sub)
{
    return s.find(sub) != std::string::npos;
}

fs::path g_dir;

std::string pathOf(const std::string &name)
{
    return (g_dir / fs::u8path(name)).u8string();
}

SimParams cleanParams(uint32_t seed)
{
    SimParams sp;
    sp.concentration_ppm = 0.0;  // 无吸收：τ = τ0
    sp.concDriftAmp_ppm = 0.0;
    sp.concWalk_ppm = 0.0;
    sp.spikeProb = 0.2;          // 带毛刺，顺带检验去毛刺
    sp.seed = seed;
    return sp;
}

AcqConfig acqConfig()
{
    AcqConfig cfg;
    cfg.sampleRate = 10e6;
    cfg.recordLength = 2000;  // 200 µs，约 6 个 τ
    cfg.preTrigger = 100;
    return cfg;
}

struct WriteOptions {
    bool waveformProps = true;
    bool metaChannels = true;
    int scanPoints = 0;  // >0：scan_index 按 0..scanPoints-1 轮换，每点 perPoint 条
    int perPoint = 1;
    std::string group = "raw";
    int badSeqAt = -1;      // >=0：seq 通道改用 double 写，第 badSeqAt 条写 badSeqValue（测试越界值）
    double badSeqValue = 0.0;
};

// 用仿真模型生成 n 条衰荡，按 docs/batch-analysis.md 的约定写成 TDMS
bool writeSimTdms(const std::string &path, int n, uint32_t seed, const WriteOptions &o = WriteOptions())
{
    SimModel model(cleanParams(seed));
    const AcqConfig cfg = acqConfig();
    tdms::Writer w;
    std::string err;
    if (!w.open(path, &err)) {
        std::printf("open %s: %s\n", path.c_str(), err.c_str());
        return false;
    }
    const double dt = 1.0 / cfg.sampleRate;
    const int64_t t0 = 1764633600000;  // 2025-12-02 00:00:00 UTC
    if (o.waveformProps)
        w.setWaveformProperties(o.group, "signal", tdms::Timestamp::fromUnixMs(t0), dt, -cfg.preTrigger * dt,
                                cfg.recordLength);
    w.setChannelProperty(o.group, "signal", "unit_string", std::string("V"));
    for (int i = 0; i < n; ++i) {
        Record r;
        model.generate(cfg, i * 0.002, 6251.76, r);
        uint64_t seq = 1000 + static_cast<uint64_t>(i);
        int64_t tms = t0 + i * 2;
        int32_t scanIndex = -1;
        uint64_t cycle = 0;
        double nu = 6251.76;
        if (o.scanPoints > 0) {
            const int k = i / std::max(1, o.perPoint);
            scanIndex = k % o.scanPoints;
            cycle = static_cast<uint64_t>(k / o.scanPoints);
            nu = 6251.0 + 0.1 * scanIndex;
        }
        std::vector<tdms::ChannelData> chans;
        chans.push_back({o.group, "signal", tdms::DataType::Float, r.signal.data(), r.signal.size()});
        double seqD = static_cast<double>(seq);
        if (i == o.badSeqAt)
            seqD = o.badSeqValue;
        if (o.metaChannels) {
            if (o.badSeqAt >= 0)
                chans.push_back({o.group, "seq", tdms::DataType::Double, &seqD, 1});
            else
                chans.push_back({o.group, "seq", tdms::DataType::U64, &seq, 1});
            chans.push_back({o.group, "host_time_ms", tdms::DataType::I64, &tms, 1});
            chans.push_back({o.group, "wavenumber", tdms::DataType::Double, &nu, 1});
            chans.push_back({o.group, "scan_index", tdms::DataType::I32, &scanIndex, 1});
            chans.push_back({o.group, "scan_cycle", tdms::DataType::U64, &cycle, 1});
        }
        if (!w.writeSegment(chans, &err)) {
            std::printf("writeSegment: %s\n", err.c_str());
            return false;
        }
    }
    w.close();
    return true;
}

double trueTau0_us()
{
    return tau0Seconds(cleanParams(1)) * 1e6;
}

batch::BatchParams baseParams()
{
    batch::BatchParams p;
    p.proc.r2Threshold = 0.99;
    p.proc.phys.repeatGroups = 10;
    return p;
}

void writeText(const std::string &path, const std::string &text)
{
    std::ofstream f(fs::u8path(path), std::ios::binary);
    f << text;
}

// ------------------------------------------------------------------

void testDetectAndValidate()
{
    CHECK(batch::detectFileKind("a/b/run.tdms") == batch::FileKind::Tdms);
    CHECK(batch::detectFileKind("RUN.TDMS") == batch::FileKind::Tdms);
    CHECK(batch::detectFileKind("fit_120000.txt") == batch::FileKind::FitTxt);
    CHECK(batch::detectFileKind("数据/结果.TXT") == batch::FileKind::FitTxt);
    CHECK(batch::detectFileKind("x.csv") == batch::FileKind::Unknown);
    CHECK(batch::detectFileKind("noext") == batch::FileKind::Unknown);

    batch::BatchParams p = baseParams();
    CHECK(batch::validate(p).empty());
    p.averages = 0;
    CHECK(contains(batch::validate(p), "平均"));
    p.averages = kMaxAverages + 1;
    CHECK(contains(batch::validate(p), "平均"));
    p = baseParams();
    p.proc.r2Threshold = 1.5;
    CHECK(contains(batch::validate(p), "R²"));
    p = baseParams();
    p.dtOverride_s = 1.0;  // 1 Sa/s
    CHECK(contains(batch::validate(p), "采样率"));
    p = baseParams();
    p.channel.clear();
    CHECK(!batch::validate(p).empty());

    // 参数不合法时不处理任何文件
    p = baseParams();
    p.averages = 0;
    const batch::BatchResult r = batch::runBatch({pathOf("none.tdms")}, p);
    CHECK(!r.paramError.empty());
    CHECK(r.files.empty() && r.rows.empty());
}

void testLoadTdms()
{
    const std::string f = pathOf("load.tdms");
    CHECK(writeSimTdms(f, 5, 11));
    batch::LoadedWaveforms lw;
    std::string err;
    CHECK(batch::loadTdmsWaveforms(f, baseParams(), &lw, &err));
    CHECK(lw.records.size() == 5);
    CHECK(!lw.truncated);
    CHECK(lw.note.empty());
    if (lw.records.size() == 5) {
        const Record &r = lw.records[3];
        CHECK(r.signal.size() == 2000);
        CHECK(r.preTrigger == 100);
        CHECK(std::fabs(r.dt - 1e-7) < 1e-15);
        CHECK(r.seq == 1003);
        CHECK(r.hostTimeMs == 1764633600000 + 6);
        CHECK(r.scanIndex == -1);
        CHECK(std::fabs(r.wavenumber - 6251.76) < 1e-9);
    }

    // 没有元数据通道：序号按文件内顺序，时间取 wf_start_time
    WriteOptions o;
    o.metaChannels = false;
    const std::string f2 = pathOf("nometa.tdms");
    CHECK(writeSimTdms(f2, 3, 12, o));
    CHECK(batch::loadTdmsWaveforms(f2, baseParams(), &lw, &err));
    CHECK(lw.records.size() == 3);
    if (lw.records.size() == 3) {
        CHECK(lw.records[2].seq == 2);
        CHECK(lw.records[2].hostTimeMs == 1764633600000);
        CHECK(lw.records[2].scanIndex == -1);
    }

    // 缺 wf_samples：报错并提示可手动指定；手动指定点数、采样间隔后可读
    o = WriteOptions();
    o.waveformProps = false;
    const std::string f3 = pathOf("noprops.tdms");
    CHECK(writeSimTdms(f3, 4, 13, o));
    CHECK(!batch::loadTdmsWaveforms(f3, baseParams(), &lw, &err));
    CHECK(contains(err, "wf_samples"));
    batch::BatchParams p = baseParams();
    p.recordLengthOverride = 2000;
    CHECK(!batch::loadTdmsWaveforms(f3, p, &lw, &err));
    CHECK(contains(err, "wf_increment"));
    p.dtOverride_s = 1e-7;
    p.preTriggerOverride = 100;
    CHECK(batch::loadTdmsWaveforms(f3, p, &lw, &err));
    CHECK(lw.records.size() == 4);

    // 组名不对：缺通道
    o = WriteOptions();
    o.group = "other";
    const std::string f4 = pathOf("othergroup.tdms");
    CHECK(writeSimTdms(f4, 2, 14, o));
    CHECK(!batch::loadTdmsWaveforms(f4, baseParams(), &lw, &err));
    CHECK(contains(err, "raw/signal"));
    p = baseParams();
    p.group = "other";
    CHECK(batch::loadTdmsWaveforms(f4, p, &lw, &err));
    CHECK(lw.records.size() == 2);

    // 触发位置越界
    p = baseParams();
    p.preTriggerOverride = 1990;
    CHECK(!batch::loadTdmsWaveforms(f, p, &lw, &err));
    CHECK(contains(err, "触发位置"));
}

void testTruncated()
{
    const std::string f = pathOf("trunc.tdms");
    CHECK(writeSimTdms(f, 6, 21));
    // 截掉最后一段的一部分（模拟写入时断电）
    const auto size = fs::file_size(fs::u8path(f));
    fs::resize_file(fs::u8path(f), size - 3000);
    batch::LoadedWaveforms lw;
    std::string err;
    CHECK(batch::loadTdmsWaveforms(f, baseParams(), &lw, &err));
    CHECK(lw.truncated);
    CHECK(lw.records.size() == 5);
    CHECK(contains(lw.note, "不完整"));
}

void testEndToEnd()
{
    const std::string a = pathOf("run_a.tdms");
    const std::string b = pathOf("run_b.tdms");
    CHECK(writeSimTdms(a, 30, 101));
    CHECK(writeSimTdms(b, 30, 202));

    batch::BatchParams p = baseParams();
    p.proc.phys.tau0_us = trueTau0_us();
    std::vector<batch::BatchProgress> prog;
    const auto t0 = std::chrono::steady_clock::now();
    const batch::BatchResult r =
        batch::runBatch({a, b}, p, nullptr, [&](const batch::BatchProgress &pg) { prog.push_back(pg); });
    const double secs = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();

    CHECK(r.paramError.empty());
    CHECK(r.files.size() == 2);
    CHECK(r.summary.filesOk == 2 && r.summary.filesFailed == 0);
    CHECK(r.rows.size() == 60);
    CHECK(r.summary.analyzed == 60);
    CHECK(r.summary.valid == 60);
    CHECK(r.summary.failed == 0);
    CHECK(!r.summary.cancelled);
    // τ 与仿真真值相差 < 1%，标准差小
    const double tauTrue = trueTau0_us();
    CHECK(std::fabs(r.summary.tauMean_us - tauTrue) / tauTrue < 0.01);
    CHECK(r.summary.tauStd_us < 0.02 * tauTrue);
    // τ0 = 真值：吸收接近 0
    CHECK(std::fabs(r.summary.alphaMean_cm) < 2e-8);
    CHECK(r.summary.r2Mean > 0.99);
    CHECK(r.summary.snrMean > 50.0);
    // 行：文件序号、文件内序号、波形序列号、时间
    if (r.rows.size() == 60) {
        CHECK(r.rows[0].fileIndex == 0 && r.rows[0].index == 0 && r.rows[0].row.seq == 1000);
        CHECK(r.rows[35].fileIndex == 1 && r.rows[35].index == 5 && r.rows[35].row.seq == 1005);
        CHECK(r.rows[35].row.hostTimeMs == 1764633600000 + 10);
        CHECK(r.rows[10].row.reflectivity > 0.9999);
        CHECK(r.rows[10].row.valid);
    }
    // 固定波长每 10 个有效拟合一组：每个文件 3 组
    CHECK(r.groups.size() == 6);
    if (r.groups.size() == 6) {
        CHECK(r.groups[0].fileIndex == 0 && r.groups[3].fileIndex == 1);
        CHECK(r.groups[0].group.n == 10);
        CHECK(r.groups[0].group.scanIndex == -1);
        CHECK(std::fabs(r.groups[2].group.tauMean_us - tauTrue) / tauTrue < 0.01);
    }
    // 进度：每个文件开始一次 + 每条一次
    CHECK(prog.size() == 62);
    if (prog.size() == 62) {
        CHECK(prog[0].fileIndex == 0 && prog[0].done == 0 && prog[0].fileCount == 2);
        CHECK(prog[30].done == 30 && prog[30].total == 30);
        CHECK(prog[31].fileIndex == 1 && prog[31].done == 0);
        CHECK(prog[61].done == 30);
    }
    // 速度：60 条 2000 点的拟合，留足 CI 余量
    CHECK(secs < 20.0);

    // 同样的输入得到同样的结果
    const batch::BatchResult r2 = batch::runBatch({a, b}, p);
    CHECK(r2.rows.size() == r.rows.size());
    bool same = r2.rows.size() == r.rows.size();
    for (size_t i = 0; same && i < r.rows.size(); ++i)
        same = r.rows[i].row.tau_us == r2.rows[i].row.tau_us;
    CHECK(same);

    // τ0 未标定：吸收、浓度、反射率为 0
    p.proc.phys.tau0_us = 0.0;
    const batch::BatchResult r3 = batch::runBatch({a}, p);
    CHECK(r3.rows.size() == 30);
    if (!r3.rows.empty()) {
        CHECK(r3.rows[0].row.alpha_cm == 0.0);
        CHECK(r3.rows[0].row.reflectivity == 0.0);
    }
}

void testAveragingAndFilter()
{
    const std::string a = pathOf("avg.tdms");
    CHECK(writeSimTdms(a, 32, 303));

    batch::BatchParams p = baseParams();
    p.averages = 5;
    batch::BatchResult r = batch::runBatch({a}, p);
    CHECK(r.files.size() == 1);
    CHECK(r.files[0].waveforms == 32);
    CHECK(r.files[0].analyzed == 6);
    CHECK(r.rows.size() == 6);
    CHECK(contains(r.files[0].note, "2 条"));
    // 平均后序列号取每组第一条
    if (r.rows.size() == 6)
        CHECK(r.rows[1].row.seq == 1005);
    // 平均降噪：SNR 比不平均时高
    batch::BatchParams p1 = baseParams();
    const batch::BatchResult r1 = batch::runBatch({a}, p1);
    CHECK(r.summary.snrMean > 1.5 * r1.summary.snrMean);

    // R² 门限设成 1：全部拟合成功但都被剔除，不产生分组
    p = baseParams();
    p.proc.r2Threshold = 1.0;
    r = batch::runBatch({a}, p);
    CHECK(r.summary.valid == 0);
    CHECK(r.summary.rejected == 32);
    CHECK(r.groups.empty());
    CHECK(r.summary.tauMean_us == 0.0);
}

void testScanGrouping()
{
    WriteOptions o;
    o.scanPoints = 3;
    o.perPoint = 4;
    const std::string a = pathOf("scan.tdms");
    CHECK(writeSimTdms(a, 24, 404, o));  // 2 个周期 × 3 个扫描点 × 4 条
    batch::BatchParams p = baseParams();
    const batch::BatchResult r = batch::runBatch({a}, p);
    CHECK(r.rows.size() == 24);
    CHECK(r.groups.size() == 6);
    if (r.groups.size() == 6) {
        CHECK(r.groups[0].group.scanIndex == 0 && r.groups[0].group.scanCycle == 0 && r.groups[0].group.n == 4);
        CHECK(r.groups[2].group.scanIndex == 2);
        CHECK(std::fabs(r.groups[2].group.wavenumber - 6251.2) < 1e-9);
        CHECK(r.groups[3].group.scanIndex == 0 && r.groups[3].group.scanCycle == 1);
    }
    // 扫描点变化时不跨点平均：每点 4 条、平均 3 条 → 每点 1 条结果，丢 1 条
    p.averages = 3;
    const batch::BatchResult r2 = batch::runBatch({a}, p);
    CHECK(r2.rows.size() == 6);
    CHECK(contains(r2.files[0].note, "6 条"));
}

void testBadFilesDoNotStopBatch()
{
    const std::string good = pathOf("good.tdms");
    CHECK(writeSimTdms(good, 10, 505));
    const std::string empty = pathOf("empty.tdms");
    writeText(empty, "");
    const std::string garbage = pathOf("garbage.tdms");
    writeText(garbage, "this is not a tdms file at all, just text............");
    const std::string missing = pathOf("missing.tdms");
    const std::string other = pathOf("other.csv");
    writeText(other, "a,b\n");
    WriteOptions o;
    o.group = "x";
    const std::string nochan = pathOf("nochan.tdms");
    CHECK(writeSimTdms(nochan, 2, 506, o));

    const batch::BatchResult r =
        batch::runBatch({empty, good, garbage, missing, other, nochan, good}, baseParams());
    CHECK(r.files.size() == 7);
    CHECK(r.summary.filesOk == 2);
    CHECK(r.summary.filesFailed == 5);
    CHECK(r.rows.size() == 20);
    if (r.files.size() == 7) {
        CHECK(!r.files[0].ok && contains(r.files[0].error, "empty.tdms"));
        CHECK(r.files[1].ok && r.files[1].analyzed == 10);
        CHECK(!r.files[2].ok && contains(r.files[2].error, "garbage.tdms"));
        CHECK(!r.files[3].ok && contains(r.files[3].error, "missing.tdms"));
        CHECK(!r.files[4].ok && contains(r.files[4].error, "不支持"));
        CHECK(!r.files[5].ok && contains(r.files[5].error, "raw/signal"));
        CHECK(r.files[6].ok);
    }
    // 第二个好文件的行，文件序号是 6
    if (r.rows.size() == 20)
        CHECK(r.rows[10].fileIndex == 6 && r.rows[10].index == 0);
}

void testFitFailureMessage()
{
    // 全是噪声（通道断路）：每条拟合失败，说明里带“第 N 条”和原因
    SimParams sp = cleanParams(7);
    sp.faultChannelOpen = true;
    SimModel model(sp);
    const AcqConfig cfg = acqConfig();
    const std::string f = pathOf("open.tdms");
    tdms::Writer w;
    std::string err;
    CHECK(w.open(f, &err));
    w.setWaveformProperties("raw", "signal", tdms::Timestamp::fromUnixMs(0), 1e-7, -1e-5, cfg.recordLength);
    for (int i = 0; i < 3; ++i) {
        Record r;
        model.generate(cfg, 0.0, 6251.76, r);
        CHECK(w.write("raw", "signal", r.signal, &err));
    }
    w.close();
    const batch::BatchResult r = batch::runBatch({f}, baseParams());
    CHECK(r.files.size() == 1 && r.files[0].ok);
    CHECK(r.summary.failed == 3);
    CHECK(r.rows.size() == 3);
    if (r.rows.size() == 3) {
        CHECK(!r.rows[1].fitOk);
        CHECK(contains(r.rows[1].why, "第 2 条"));
        CHECK(contains(r.rows[1].why, "幅值过低"));
    }
    CHECK(r.groups.empty());
}

void testCancel()
{
    const std::string a = pathOf("c1.tdms");
    const std::string b = pathOf("c2.tdms");
    CHECK(writeSimTdms(a, 20, 601));
    CHECK(writeSimTdms(b, 20, 602));
    std::atomic<bool> cancel{false};
    const batch::BatchResult r = batch::runBatch({a, b}, baseParams(), &cancel, [&](const batch::BatchProgress &pg) {
        if (pg.fileIndex == 0 && pg.done == 7)
            cancel = true;
    });
    CHECK(r.summary.cancelled);
    CHECK(r.rows.size() == 7);
    CHECK(r.files.size() == 2);
    if (r.files.size() == 2) {
        CHECK(r.files[0].ok && contains(r.files[0].note, "已取消"));
        CHECK(r.files[1].skipped && !r.files[1].ok);
    }
    CHECK(r.summary.filesSkipped == 1);

    // 开始前就取消：全部跳过
    cancel = true;
    const batch::BatchResult r2 = batch::runBatch({a, b}, baseParams(), &cancel);
    CHECK(r2.rows.empty());
    CHECK(r2.summary.filesSkipped == 2);
}

const char *kFitHeader =
    "host_time_ms\tseq\twavenumber_cm-1\tscan_cycle\tscan_index\ttau_us\ttau_stderr_us\tA_mV\tB_mV\t"
    "R2\tSNR\talpha_cm-1\tconc_ppm\tconc_kalman_ppm\treflectivity\tloss\tspikes\titerations";

void testFitTxt()
{
    fs::create_directories(g_dir / fs::u8path("批量_测试"));
    const std::string f = pathOf("批量_测试/fit_120000.txt");
    std::string text = "% CRDS fit results (valid)\r\n% created\t2026-12-02 12:00:00\r\n% sample\tS1\r\n";
    text += std::string(kFitHeader) + "\r\n";
    text += "1764633600000\t1\t6251.76\t0\t-1\t33.3\t0.01\t500\t2\t0.9990\t150\t0\t0\t0\t0\t0\t0\t5\r\n";
    text += "1764633600100\t2\t6251.76\t0\t-1\t33.5\t0.01\t500\t2\t0.9800\t60\t0\t0\t0\t0\t0\t1\t6\r\n";
    text += "1764633600200\t3\t6251.76\t0\t-1\t33.1\t0.01\t500\t2\t0.9995\t160\t1e-08\t20\t20\t0.99995\t1e-05\t0\t5\r\n";
    writeText(f, text);

    std::vector<FitRow> rows;
    std::string err;
    CHECK(batch::loadFitTxt(f, &rows, &err));
    CHECK(rows.size() == 3);
    if (rows.size() == 3) {
        CHECK(rows[0].hostTimeMs == 1764633600000);
        CHECK(rows[1].seq == 2);
        CHECK(std::fabs(rows[2].tau_us - 33.1) < 1e-12);
        CHECK(std::fabs(rows[2].alpha_cm - 1e-8) < 1e-20);
        CHECK(rows[1].spikesRemoved == 1);
    }

    // 按新门限重新筛选；不给 τ0 时保留文件里的反演值
    batch::BatchParams p = baseParams();
    p.proc.r2Threshold = 0.99;
    p.proc.phys.repeatGroups = 2;
    batch::BatchResult r = batch::runBatch({f}, p);
    CHECK(r.files.size() == 1 && r.files[0].ok);
    CHECK(r.files[0].kind == batch::FileKind::FitTxt);
    CHECK(r.summary.valid == 2 && r.summary.rejected == 1);
    CHECK(r.groups.size() == 1);
    if (r.groups.size() == 1) {
        CHECK(r.groups[0].group.n == 2);
        CHECK(std::fabs(r.groups[0].group.tauMean_us - 33.2) < 1e-9);
    }
    if (r.rows.size() == 3)
        CHECK(std::fabs(r.rows[2].row.alpha_cm - 1e-8) < 1e-20);

    // 给 τ0 时按 τ0 重新反演
    p.proc.phys.tau0_us = 33.3;
    r = batch::runBatch({f}, p);
    if (r.rows.size() == 3) {
        CHECK(std::fabs(r.rows[0].row.alpha_cm) < 1e-15);
        CHECK(r.rows[1].row.alpha_cm < 0.0);  // τ 比 τ0 长
        CHECK(r.rows[2].row.alpha_cm > 0.0);
        CHECK(r.rows[2].row.reflectivity > 0.9999);
    }

    // 只有表头：读取成功，没有数据行
    const std::string hdr = pathOf("rejected_120000.txt");
    writeText(hdr, std::string("% CRDS fit results (rejected by R2 threshold)\n") + kFitHeader + "\n");
    CHECK(batch::loadFitTxt(hdr, &rows, &err));
    CHECK(rows.empty());
    r = batch::runBatch({hdr}, baseParams());
    CHECK(r.files[0].ok && contains(r.files[0].note, "没有数据行"));

    // 空文件、统计文件、列数不对、非数值：报错并带行号
    const std::string emptyTxt = pathOf("empty.txt");
    writeText(emptyTxt, "");
    CHECK(!batch::loadFitTxt(emptyTxt, &rows, &err));
    CHECK(contains(err, "为空"));

    const std::string stats = pathOf("stats_120000.txt");
    writeText(stats, "% CRDS group statistics\nhost_time_ms\tscan_cycle\tscan_index\twavenumber_cm-1\tn\t"
                     "tau_mean_us\ttau_std_us\ttau_var_us2\talpha_mean_cm-1\talpha_std_cm-1\n");
    CHECK(!batch::loadFitTxt(stats, &rows, &err));
    CHECK(contains(err, "统计"));

    const std::string badCols = pathOf("badcols.txt");
    writeText(badCols, std::string(kFitHeader) + "\n1\t2\t3\n");
    CHECK(!batch::loadFitTxt(badCols, &rows, &err));
    CHECK(contains(err, "第 2 行"));

    const std::string badNum = pathOf("badnum.txt");
    writeText(badNum, std::string("% x\n") + kFitHeader
                          + "\n0\t1\t6251.76\t0\t-1\t3,5\t0\t0\t0\t0.99\t1\t0\t0\t0\t0\t0\t0\t1\n");
    CHECK(!batch::loadFitTxt(badNum, &rows, &err));
    CHECK(contains(err, "第 3 行") && contains(err, "tau_us"));

    const std::string noTau = pathOf("notau.txt");
    writeText(noTau, "a\tb\n1\t2\n");
    CHECK(!batch::loadFitTxt(noTau, &rows, &err));
    CHECK(contains(err, "tau_us"));

    // 混合导入：TDMS 与 TXT 一起，坏的 TXT 不影响其他文件
    // （TDMS 读写器目前用窄字符路径打开文件，Windows 上不支持中文路径，见 docs/batch-analysis.md 第 6 节，这里用英文路径）
    const std::string tdmsFile = pathOf("mixed.tdms");
    CHECK(writeSimTdms(tdmsFile, 5, 707));
    r = batch::runBatch({tdmsFile, badNum, f}, baseParams());
    CHECK(r.summary.filesOk == 2 && r.summary.filesFailed == 1);
    CHECK(r.rows.size() == 8);
    if (r.files.size() == 3)
        CHECK(contains(r.files[1].error, "badnum.txt") && contains(r.files[1].error, "第 3 行"));
}

bool startsWithZip(const std::string &path)
{
    std::ifstream in(fs::u8path(path), std::ios::binary);
    char b[4] = {};
    in.read(b, 4);
    return in.gcount() == 4 && b[0] == 'P' && b[1] == 'K' && b[2] == 3 && b[3] == 4;
}

// 回归（PR #48 审查 P2）：导入值在转换和统计前检查范围。
// 原来 R2=inf、seq=1e300、alpha=nan 的行会被当成有效数据，统计结果变成 inf / nan，seq 转整数是未定义行为
std::string fitLine(const std::string &seq, const std::string &r2, const std::string &alpha,
                    const std::string &extra = "0\t5", const std::string &scanIndex = "-1",
                    const std::string &stderrUs = "0.01")
{
    return "1764633600000\t" + seq + "\t6251.76\t0\t" + scanIndex + "\t30\t" + stderrUs + "\t500\t2\t" + r2
           + "\t150\t" + alpha + "\t0\t0\t0\t0\t" + extra + "\n";
}

void testFitTxtRange()
{
    struct Case {
        const char *name;
        std::string line;
        const char *col;
    };
    const std::vector<Case> cases = {
        {"r2inf", fitLine("1", "inf", "0"), "R2"},
        {"r2nan", fitLine("1", "nan", "0"), "R2"},
        {"r2big", fitLine("1", "1.5", "0"), "R2"},
        {"seqhuge", fitLine("1e300", "0.999", "0"), "seq"},
        {"seqneg", fitLine("-1", "0.999", "0"), "seq"},
        {"seqinf", fitLine("inf", "0.999", "0"), "seq"},
        {"alphanan", fitLine("1", "0.999", "nan"), "alpha_cm-1"},
        {"spikes", fitLine("1", "0.999", "0", "1e12\t5"), "spikes"},
        {"iter", fitLine("1", "0.999", "0", "0\t-inf"), "iterations"},
        {"scanidx", fitLine("1", "0.999", "0", "0\t5", "-2"), "scan_index"},
        {"scanidx2", fitLine("1", "0.999", "0", "0\t5", "1e300"), "scan_index"},
    };
    std::vector<FitRow> rows;
    std::string err;
    for (const Case &c : cases) {
        const std::string f = pathOf(std::string("range_") + c.name + ".txt");
        writeText(f, std::string("% x\n") + kFitHeader + "\n" + fitLine("0", "0.999", "0") + c.line);
        err.clear();
        const bool ok = batch::loadFitTxt(f, &rows, &err);
        CHECK(!ok);
        CHECK(contains(err, "第 4 行") && contains(err, c.col) && contains(err, "超出范围"));
        if (ok || !contains(err, c.col))
            std::printf("  case %s: err=%s\n", c.name, err.c_str());
    }

    // 只用于显示的列允许 NaN / Inf；边界值可以正常转换
    const std::string okFile = pathOf("range_ok.txt");
    writeText(okFile, std::string(kFitHeader) + "\n" + fitLine("0", "1", "0", "0\t5", "-1", "nan")
                          + fitLine("18000000000000000000", "-5", "0", "2147483647\t0", "1000000000", "inf"));
    CHECK(batch::loadFitTxt(okFile, &rows, &err));
    CHECK(rows.size() == 2);
    if (rows.size() == 2) {
        CHECK(std::isnan(rows[0].tauStdErr_us));
        CHECK(rows[1].seq == 18000000000000000000ULL);
        CHECK(rows[1].spikesRemoved == 2147483647);
        CHECK(rows[1].scanIndex == 1000000000);
    }

    // 批量：坏值文件失败（带行号），不影响其他文件；汇总统计保持有限值
    const std::string good = pathOf("range_good.txt");
    writeText(good, std::string(kFitHeader) + "\n" + fitLine("0", "0.999", "1e-8") + fitLine("1", "0.998", "2e-8"));
    const std::string bad = pathOf("range_r2inf.txt");
    batch::BatchParams p = baseParams();
    p.proc.r2Threshold = 0.9;
    const batch::BatchResult r = batch::runBatch({bad, good}, p);
    CHECK(r.files.size() == 2);
    if (r.files.size() == 2) {
        CHECK(!r.files[0].ok && contains(r.files[0].error, "第 4 行") && contains(r.files[0].error, "R2"));
        CHECK(r.files[1].ok);
    }
    CHECK(r.summary.valid == 2);
    CHECK(std::isfinite(r.summary.r2Mean) && std::isfinite(r.summary.alphaMean_cm)
          && std::isfinite(r.summary.tauMean_us));
    CHECK(std::fabs(r.summary.r2Mean - 0.9985) < 1e-12);

    // TDMS 元数据通道：越界值报错（原来直接转 uint64 是未定义行为）；NaN 仍按缺省处理
    WriteOptions o;
    o.badSeqAt = 2;
    o.badSeqValue = 1e300;
    const std::string t1 = pathOf("range_seq.tdms");
    CHECK(writeSimTdms(t1, 4, 31, o));
    batch::LoadedWaveforms lw;
    CHECK(!batch::loadTdmsWaveforms(t1, baseParams(), &lw, &err));
    CHECK(contains(err, "seq") && contains(err, "第 3 个值") && contains(err, "超出范围"));
    CHECK(lw.records.empty());

    o.badSeqValue = -5.0;
    const std::string t2 = pathOf("range_seqneg.tdms");
    CHECK(writeSimTdms(t2, 4, 32, o));
    CHECK(!batch::loadTdmsWaveforms(t2, baseParams(), &lw, &err));
    CHECK(contains(err, "seq"));

    o.badSeqValue = std::numeric_limits<double>::quiet_NaN();
    const std::string t3 = pathOf("range_seqnan.tdms");
    CHECK(writeSimTdms(t3, 4, 33, o));
    CHECK(batch::loadTdmsWaveforms(t3, baseParams(), &lw, &err));
    if (lw.records.size() == 4) {
        CHECK(lw.records[1].seq == 1001);
        CHECK(lw.records[2].seq == 2);  // NaN：按文件内顺序
    }
}

bool zipContains(const std::string &path, const std::string &needle)
{
    std::ifstream in(fs::u8path(path), std::ios::binary);
    const std::string data((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    return data.find(needle) != std::string::npos;
}

// 从存储方式（不压缩）的 xlsx 里读第 sheet 张表某单元格的数值；找不到返回 -1
double sheetCellNumber(const std::string &path, int sheet, const std::string &ref)
{
    std::ifstream in(fs::u8path(path), std::ios::binary);
    const std::string data((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    const std::string name = "xl/worksheets/sheet" + std::to_string(sheet) + ".xml";
    // 本地文件头里的文件名后面紧跟文件内容；内容到下一个 ZIP 头为止
    size_t pos = data.find(name + "<?xml");
    if (pos == std::string::npos)
        return -1.0;
    const size_t end = data.find("PK", pos);
    const std::string xml = data.substr(pos, end == std::string::npos ? std::string::npos : end - pos);
    const size_t c = xml.find("<c r=\"" + ref + "\"");
    if (c == std::string::npos)
        return -1.0;
    const size_t v = xml.find("<v>", c);
    const size_t ve = xml.find("</v>", v);
    if (v == std::string::npos || ve == std::string::npos)
        return -1.0;
    return std::stod(xml.substr(v + 3, ve - v - 3));
}

void testExport()
{
    const std::string a = pathOf("exp.tdms");
    CHECK(writeSimTdms(a, 12, 808));
    batch::BatchParams p = baseParams();
    p.proc.phys.tau0_us = trueTau0_us();
    const batch::BatchResult r = batch::runBatch({a, pathOf("missing.tdms")}, p);

    const std::string out = pathOf("批量_测试/结果.xlsx");
    std::string err;
    CHECK(batch::exportXlsx(r, p, out, &err));
    CHECK(err.empty());
    CHECK(fs::exists(fs::u8path(out)));
    CHECK(fs::file_size(fs::u8path(out)) > 1000);
    CHECK(startsWithZip(out));
    // 存储方式不压缩：工作表 XML 和共享字符串可以直接在字节里找到
    CHECK(zipContains(out, "xl/worksheets/sheet4.xml"));
    CHECK(zipContains(out, "exp.tdms"));
    CHECK(zipContains(out, "missing.tdms"));
    CHECK(zipContains(out, "拟合结果"));
    CHECK(zipContains(out, "分组统计"));

    // 回归（PR #48 审查 P2）：不同目录下的同名文件在结果表里能区分——写完整路径和文件编号
    fs::create_directories(g_dir / "2026-12-01" / "S1");
    fs::create_directories(g_dir / "2026-12-02" / "S1");
    const std::string d1 = pathOf("2026-12-01/S1/fit_120000.txt");
    const std::string d2 = pathOf("2026-12-02/S1/fit_120000.txt");
    writeText(d1, std::string(kFitHeader) + "\n" + fitLine("0", "0.999", "0") + fitLine("1", "0.999", "0"));
    writeText(d2, std::string(kFitHeader) + "\n" + fitLine("0", "0.999", "0") + fitLine("1", "0.999", "0"));
    batch::BatchParams p2 = baseParams();
    p2.proc.phys.repeatGroups = 2;
    const batch::BatchResult r2 = batch::runBatch({d1, d2}, p2);
    CHECK(r2.rows.size() == 4 && r2.groups.size() == 2);
    const std::string out2 = pathOf("same_name.xlsx");
    CHECK(batch::exportXlsx(r2, p2, out2, &err));
    CHECK(zipContains(out2, "文件编号"));
    CHECK(zipContains(out2, d1));
    CHECK(zipContains(out2, d2));
    // “拟合结果”第 1 列是文件编号：第 4 行数据来自第 2 个文件
    CHECK(sheetCellNumber(out2, 1, "A5") == 2.0);
    CHECK(sheetCellNumber(out2, 1, "A2") == 1.0);
    // “分组统计”第 2 组来自第 2 个文件
    CHECK(sheetCellNumber(out2, 2, "A3") == 2.0);

    // 目标目录不存在：失败，不崩溃
    CHECK(!batch::exportXlsx(r, p, pathOf("no_such_dir/x.xlsx"), &err));
    CHECK(!err.empty());

    // 空结果也能导出
    CHECK(batch::exportXlsx(batch::BatchResult(), p, pathOf("empty.xlsx"), &err));
    CHECK(startsWithZip(pathOf("empty.xlsx")));
}

} // namespace

int main()
{
    std::random_device rd;
    g_dir = fs::temp_directory_path() / fs::u8path("crds_batch_tests_" + std::to_string(rd()));
    fs::create_directories(g_dir);

    testDetectAndValidate();
    testLoadTdms();
    testTruncated();
    testEndToEnd();
    testAveragingAndFilter();
    testScanGrouping();
    testBadFilesDoNotStopBatch();
    testFitFailureMessage();
    testCancel();
    testFitTxt();
    testFitTxtRange();
    testExport();

    std::error_code ec;
    fs::remove_all(g_dir, ec);
    std::printf("batch_tests: %d checks, %d failed\n", g_checks, g_failed);
    return g_failed == 0 ? 0 : 1;
}
