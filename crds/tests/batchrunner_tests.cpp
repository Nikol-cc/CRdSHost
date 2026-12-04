// 离线批量分析界面支撑（S2.7b）：选文件夹收集文件、列表去重、总进度、后台线程运行 / 取消 / 取结果
#include "acq/SimModel.h"
#include "engine/BatchRunner.h"
#include "engine/Tdms.h"

#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <random>
#include <string>
#include <thread>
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

bool endsWith(const std::string &s, const std::string &suffix)
{
    return s.size() >= suffix.size() && s.compare(s.size() - suffix.size(), suffix.size(), suffix) == 0;
}

fs::path g_dir;

std::string u8(const fs::path &p)
{
    return p.u8string();
}

fs::path sub(const std::string &rel)
{
    return g_dir / fs::u8path(rel);
}

void writeText(const fs::path &p, const std::string &text)
{
    fs::create_directories(p.parent_path());
    std::ofstream f(p, std::ios::binary);
    f << text;
}

// 最小的拟合结果 TXT：tau_us、R2 两列，rows 行
std::string fitTxt(int rows, double r2 = 0.999)
{
    std::string s = "% crds fit results\ntau_us\tR2\n";
    for (int i = 0; i < rows; ++i)
        s += std::to_string(20.0 + 0.001 * (i % 7)) + "\t" + std::to_string(r2) + "\n";
    return s;
}

batch::BatchParams baseParams()
{
    batch::BatchParams p;
    p.proc.r2Threshold = 0.99;
    p.proc.phys.repeatGroups = 10;
    return p;
}

// 用仿真模型写 n 条衰荡的 TDMS（docs/batch-analysis.md 第 2 节的约定，不带元数据通道）
bool writeSimTdms(const fs::path &path, int n)
{
    SimParams sp;
    sp.concentration_ppm = 0.0;
    sp.concDriftAmp_ppm = 0.0;
    sp.concWalk_ppm = 0.0;
    sp.seed = 7;
    SimModel model(sp);
    AcqConfig cfg;
    cfg.sampleRate = 10e6;
    cfg.recordLength = 2000;
    cfg.preTrigger = 100;
    tdms::Writer w;
    std::string err;
    if (!w.open(u8(path), &err)) {
        std::printf("open: %s\n", err.c_str());
        return false;
    }
    const double dt = 1.0 / cfg.sampleRate;
    w.setWaveformProperties("raw", "signal", tdms::Timestamp::fromUnixMs(1764633600000), dt, -cfg.preTrigger * dt,
                            cfg.recordLength);
    for (int i = 0; i < n; ++i) {
        Record r;
        model.generate(cfg, i * 0.002, 6251.76, r);
        std::vector<tdms::ChannelData> chans;
        chans.push_back({"raw", "signal", tdms::DataType::Float, r.signal.data(), r.signal.size()});
        if (!w.writeSegment(chans, &err)) {
            std::printf("writeSegment: %s\n", err.c_str());
            return false;
        }
    }
    w.close();
    return true;
}

// ------------------------------------------------------------------

void testCollect()
{
    const fs::path root = sub("收集");
    writeText(root / "fit_120000.txt", fitTxt(1));
    writeText(root / "rejected_120000.txt", fitTxt(1));
    writeText(root / "stats_120000.txt", "% group statistics\n");
    writeText(root / "STATS_130000.TXT", "% group statistics\n");  // 前缀和扩展名不区分大小写
    writeText(root / "raw_120000.TDMS", "x");                      // 只按扩展名收集，内容由 runBatch 检查
    writeText(root / "notes.csv", "x");
    writeText(root / "noext", "x");
    writeText(root / fs::u8path("子目录") / "fit_130000.txt", fitTxt(1));
    writeText(root / fs::u8path("子目录") / fs::u8path("更深") / fs::u8path("样品_1.tdms"), "x");
    fs::create_directories(root / "dir.txt");  // 目录即使带 .txt 扩展名也不收集

    batch::CollectResult cr;
    std::string err;
    CHECK(batch::collectBatchFiles(u8(root), false, &cr, &err));
    CHECK(err.empty());
    CHECK(cr.files.size() == 3);
    CHECK(cr.statsSkipped == 2);
    bool sorted = true;
    for (size_t i = 1; i < cr.files.size(); ++i)
        sorted = sorted && cr.files[i - 1] < cr.files[i];
    CHECK(sorted);
    if (cr.files.size() == 3) {
        CHECK(endsWith(cr.files[0], "fit_120000.txt"));
        CHECK(endsWith(cr.files[1], "raw_120000.TDMS"));
        CHECK(endsWith(cr.files[2], "rejected_120000.txt"));
    }
    for (const std::string &f : cr.files)
        CHECK(fs::exists(fs::u8path(f)));  // 返回的 UTF-8 路径能原样打开

    CHECK(batch::collectBatchFiles(u8(root), true, &cr, &err));
    CHECK(cr.files.size() == 5);
    CHECK(cr.statsSkipped == 2);
    bool hasDeep = false, hasSub = false;
    for (const std::string &f : cr.files) {
        hasDeep = hasDeep || endsWith(f, "样品_1.tdms");
        hasSub = hasSub || contains(f, "子目录");
        CHECK(fs::exists(fs::u8path(f)));
    }
    CHECK(hasDeep);
    CHECK(hasSub);

    // 空目录：成功、没有文件
    fs::create_directories(sub("空目录"));
    CHECK(batch::collectBatchFiles(u8(sub("空目录")), true, &cr, &err));
    CHECK(cr.files.empty() && cr.statsSkipped == 0);

    // 错误：不存在、是文件、空路径；失败时结果清空
    cr.files.push_back("残留");
    err.clear();
    CHECK(!batch::collectBatchFiles(u8(sub("不存在")), true, &cr, &err));
    CHECK(contains(err, "不存在"));
    CHECK(cr.files.empty());
    err.clear();
    CHECK(!batch::collectBatchFiles(u8(root / "fit_120000.txt"), false, &cr, &err));
    CHECK(contains(err, "不是目录"));
    err.clear();
    CHECK(!batch::collectBatchFiles("", false, &cr, &err));
    CHECK(!err.empty());
    CHECK(!batch::collectBatchFiles(u8(sub("不存在")), false, &cr, nullptr));  // err 可为空指针
}

void testCollectLimit()
{
    const fs::path root = sub("上限");
    fs::create_directories(root);
    for (size_t i = 0; i <= batch::kMaxBatchFiles; ++i) {
        std::ofstream f(root / ("f" + std::to_string(i) + ".txt"), std::ios::binary);
    }
    batch::CollectResult cr;
    std::string err;
    CHECK(!batch::collectBatchFiles(u8(root), false, &cr, &err));
    CHECK(contains(err, std::to_string(batch::kMaxBatchFiles)));
    CHECK(cr.files.empty());
    fs::remove(root / ("f" + std::to_string(batch::kMaxBatchFiles) + ".txt"));
    CHECK(batch::collectBatchFiles(u8(root), false, &cr, &err));
    CHECK(cr.files.size() == batch::kMaxBatchFiles);
    std::error_code ec;
    fs::remove_all(root, ec);
}

void testAppendUnique()
{
    std::vector<std::string> list = {"C:/data/a.tdms", "C:/data/b.txt"};
    // Windows 规则：分隔符、ASCII 大小写不同视为同一个文件；add 内部重复也只加一次
    size_t n = batch::appendUnique(list, {"c:\\DATA\\A.tdms", "C:/data/c.txt", "C:/data/c.txt", "", "C:/数据/d.txt"},
                                   true);
    CHECK(n == 2);
    CHECK(list.size() == 4);
    if (list.size() == 4) {
        CHECK(list[2] == "C:/data/c.txt");
        CHECK(list[3] == "C:/数据/d.txt");  // 顺序保持、原样保存
    }
    // 非 Windows 规则：大小写和反斜杠都有意义
    std::vector<std::string> l2 = {"/d/a.tdms"};
    n = batch::appendUnique(l2, {"/d/A.tdms", "/d/a.tdms", "/d\\a.tdms"}, false);
    CHECK(n == 2);
    CHECK(l2.size() == 3);
    // 空 add
    CHECK(batch::appendUnique(l2, {}, false) == 0);
#ifdef _WIN32
    CHECK(batch::platformUsesWindowsPathRules());
#else
    CHECK(!batch::platformUsesWindowsPathRules());
#endif
}

void testPermille()
{
    batch::BatchProgress p;
    CHECK(batch::overallPermille(p) == 0);  // 没有文件
    p.fileCount = 4;
    CHECK(batch::overallPermille(p) == 0);
    p.fileIndex = 1;
    CHECK(batch::overallPermille(p) == 250);  // 第 2 个文件刚开始（总条数未知）
    p.total = 100;
    p.done = 50;
    CHECK(batch::overallPermille(p) == 375);
    p.fileIndex = 3;
    p.done = 100;
    CHECK(batch::overallPermille(p) == 1000);
    p.done = 1000;  // done 超过 total 也不超过 1000
    CHECK(batch::overallPermille(p) == 1000);
    p.fileIndex = 9;  // 越界的 fileIndex
    CHECK(batch::overallPermille(p) == 1000);
}

// 等待线程结束（最多 timeoutMs），返回是否结束
bool waitDone(batch::BatchRunner &r, int timeoutMs)
{
    const auto t0 = std::chrono::steady_clock::now();
    while (r.running()) {
        if (std::chrono::steady_clock::now() - t0 > std::chrono::milliseconds(timeoutMs))
            return false;
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
    return true;
}

void testRunnerComplete()
{
    const fs::path a = sub("运行/fit_a.txt");
    const fs::path b = sub("运行/fit_b.txt");
    const fs::path t = sub("运行/raw_1.tdms");
    writeText(a, fitTxt(30));
    writeText(b, fitTxt(20, 0.5));  // 全部低于 R² 门限
    CHECK(writeSimTdms(t, 6));
    const std::vector<std::string> files = {u8(a), u8(b), u8(t), u8(sub("运行/坏.tdms"))};

    batch::BatchRunner r;
    batch::BatchResult res;
    CHECK(!r.takeResult(&res));  // 还没开始
    std::string err;
    std::atomic<int> calls{0};
    std::atomic<bool> release{false};
    // 第一次进度回调时停住工作线程，确定地检查“运行中”状态
    CHECK(r.start(files, baseParams(), &err, [&](const batch::BatchProgress &) {
        if (calls.fetch_add(1) == 0) {
            while (!release.load())
                std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
    }));
    CHECK(err.empty());
    while (calls.load() == 0)
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    CHECK(r.running());
    CHECK(!r.takeResult(&res));  // 运行中没有结果
    std::string err2;
    CHECK(!r.start(files, baseParams(), &err2));  // 运行中再开始：拒绝
    CHECK(contains(err2, "还在进行"));
    const batch::BatchProgress mid = r.progress();
    CHECK(mid.fileCount == 4 && mid.fileIndex == 0 && endsWith(mid.path, "fit_a.txt"));
    release.store(true);
    CHECK(waitDone(r, 60000));
    CHECK(r.takeResult(&res));
    batch::BatchResult again;
    CHECK(!r.takeResult(&again));  // 只能取一次

    CHECK(res.paramError.empty());
    CHECK(res.files.size() == 4);
    CHECK(res.summary.filesOk == 3);
    CHECK(res.summary.filesFailed == 1);
    CHECK(!res.summary.cancelled);
    if (res.files.size() == 4) {
        CHECK(res.files[0].ok && res.files[0].valid == 30);
        CHECK(res.files[1].ok && res.files[1].valid == 0 && res.files[1].rejected == 20);
        CHECK(res.files[2].ok && res.files[2].analyzed == 6);
        CHECK(!res.files[3].ok && contains(res.files[3].error, "坏.tdms"));
    }
    CHECK(res.rows.size() == 56);
    CHECK(calls.load() > 0);

    // 进度快照：最后一次是最后一个文件
    const batch::BatchProgress pg = r.progress();
    CHECK(pg.fileCount == 4);
    CHECK(pg.fileIndex == 3);
    CHECK(endsWith(pg.path, "坏.tdms"));
}

void testRunnerRejects()
{
    batch::BatchRunner r;
    std::string err;
    CHECK(!r.start({}, baseParams(), &err));
    CHECK(contains(err, "没有要分析的文件"));
    batch::BatchParams bad = baseParams();
    bad.averages = 0;
    err.clear();
    CHECK(!r.start({u8(sub("x.txt"))}, bad, &err));
    CHECK(contains(err, "平均"));
    CHECK(!r.running());
    batch::BatchResult res;
    CHECK(!r.takeResult(&res));
    CHECK(!r.start({}, baseParams(), nullptr));  // err 可为空指针
}

void testRunnerCancel()
{
    std::vector<std::string> files;
    for (int i = 0; i < 5; ++i) {
        const fs::path p = sub("取消/fit_" + std::to_string(i) + ".txt");
        writeText(p, fitTxt(200));
        files.push_back(u8(p));
    }
    batch::BatchRunner r;
    std::string err;
    // 第 2 个文件处理到第 10 行时取消（在工作线程的进度回调里调用 cancel，结果确定）
    CHECK(r.start(files, baseParams(), &err, [&r](const batch::BatchProgress &p) {
        if (p.fileIndex == 1 && p.done == 10)
            r.cancel();
    }));
    r.wait();
    CHECK(!r.running());
    batch::BatchResult res;
    CHECK(r.takeResult(&res));
    CHECK(res.summary.cancelled);
    CHECK(res.files.size() == 5);
    if (res.files.size() == 5) {
        CHECK(res.files[0].ok && res.files[0].analyzed == 200);
        CHECK(res.files[1].analyzed == 10);
        CHECK(contains(res.files[1].note, "已取消"));
        CHECK(res.files[2].skipped && res.files[3].skipped && res.files[4].skipped);
    }
    CHECK(res.summary.filesSkipped == 3);
    CHECK(res.rows.size() == 210);

    // 取消后可以再开一批，取消标志已复位
    CHECK(r.start({files[0]}, baseParams(), &err));
    r.wait();
    CHECK(r.takeResult(&res));
    CHECK(!res.summary.cancelled);
    CHECK(res.rows.size() == 200);
}

void testRunnerDestructWhileRunning()
{
    std::vector<std::string> files;
    for (int i = 0; i < 40; ++i) {
        const fs::path p = sub("析构/fit_" + std::to_string(i) + ".txt");
        writeText(p, fitTxt(2000));
        files.push_back(u8(p));
    }
    std::atomic<bool> started{false};
    std::atomic<uint64_t> lastFile{0};
    const auto t0 = std::chrono::steady_clock::now();
    {
        batch::BatchRunner r;
        std::string err;
        CHECK(r.start(files, baseParams(), &err, [&](const batch::BatchProgress &p) {
            started.store(true);
            lastFile.store(p.fileIndex);
        }));
        while (!started.load())
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        // 析构：取消并等待线程结束，不崩溃、不挂起
    }
    const double ms =
        std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
    CHECK(lastFile.load() < 39);  // 析构时取消生效，没有跑完全部文件
    std::printf("destruct while running: %.1f ms, stopped at file %llu\n", ms,
                static_cast<unsigned long long>(lastFile.load()));

    // 结果没取走就开始下一批：上一批结果丢弃，新一批正常
    batch::BatchRunner r;
    std::string err;
    CHECK(r.start({files[0]}, baseParams(), &err));
    r.wait();
    CHECK(r.start({files[1], files[2]}, baseParams(), &err));
    r.wait();
    batch::BatchResult res;
    CHECK(r.takeResult(&res));
    CHECK(res.files.size() == 2);
    CHECK(!r.takeResult(&res));
}

} // namespace

int main()
{
    std::random_device rd;
    g_dir = fs::temp_directory_path() / fs::u8path("crds_batchrunner_tests_" + std::to_string(rd()));
    fs::create_directories(g_dir);

    testCollect();
    testCollectLimit();
    testAppendUnique();
    testPermille();
    testRunnerComplete();
    testRunnerRejects();
    testRunnerCancel();
    testRunnerDestructWhileRunning();

    std::error_code ec;
    fs::remove_all(g_dir, ec);
    std::printf("batchrunner_tests: %d checks, %d failed\n", g_checks, g_failed);
    return g_failed == 0 ? 0 : 1;
}
