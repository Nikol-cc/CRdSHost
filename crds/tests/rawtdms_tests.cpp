// 录制原始波形 TDMS（S2.4b）：写入器往返、批量分析读回、分卷（形状 / 平均次数 / 大小）、不覆盖已有文件、
// 空文件、写入失败后停写、只读；引擎三种模式（不保存 / 平均后 / 原始）与离线批量分析结果一致、
// 写入失败只停 TDMS 而 TXT 照常、TXT 与 TDMS 共用时间戳
#include "acq/SimModel.h"
#include "engine/BatchAnalysis.h"
#include "engine/CrdsEngine.h"
#include "engine/RawTdms.h"
#include "engine/Results.h"
#include "engine/Tdms.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <system_error>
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

fs::path u8(const std::string &s)
{
#if defined(__cpp_char8_t)
    return fs::path(std::u8string(s.begin(), s.end()));
#else
    return fs::u8path(s);
#endif
}

std::string str(const fs::path &p)
{
#if defined(__cpp_char8_t)
    const std::u8string u = p.u8string();
    return std::string(u.begin(), u.end());
#else
    return p.u8string();
#endif
}

fs::path g_root;

fs::path freshDir(const std::string &name)
{
    const fs::path d = g_root / u8(name);
    std::error_code ec;
    fs::create_directories(d, ec);
    return d;
}

void makeWritable(const fs::path &root)
{
    std::error_code ec;
    if (!fs::exists(root, ec))
        return;
    for (auto it = fs::recursive_directory_iterator(root, ec); !ec && it != fs::recursive_directory_iterator();
         it.increment(ec))
        fs::permissions(it->path(), fs::perms::owner_write, fs::perm_options::add, ec);
}

SimParams cleanParams(uint32_t seed)
{
    SimParams sp;
    sp.concentration_ppm = 0.0;
    sp.concDriftAmp_ppm = 0.0;
    sp.concWalk_ppm = 0.0;
    sp.spikeProb = 0.2;  // 带毛刺：平均后模式写的是去毛刺前的波形
    sp.seed = seed;
    return sp;
}

AcqConfig acqConfig(int length = 2000, double rate = 10e6, int pre = 100)
{
    AcqConfig cfg;
    cfg.sampleRate = rate;
    cfg.recordLength = length;
    cfg.preTrigger = pre;
    return cfg;
}

Record makeRecord(SimModel &m, const AcqConfig &cfg, uint64_t i)
{
    Record r;
    m.generate(cfg, static_cast<double>(i) * 0.002, 6251.76, r);
    r.seq = 500 + i;
    r.hostTimeMs = 1764633600000 + static_cast<int64_t>(i) * 2;
    r.wavenumber = 6251.0 + 0.01 * static_cast<double>(i);
    r.scanIndex = static_cast<int>(i % 3);
    r.scanCycle = i / 3;
    r.configVersion = 7;
    return r;
}

bool isReadOnly(const std::string &path)
{
    std::error_code ec;
    const fs::perms p = fs::status(u8(path), ec).permissions();
    return !ec && (p & fs::perms::owner_write) == fs::perms::none;
}

std::vector<std::string> findFiles(const fs::path &root, const std::string &prefix, const std::string &ext)
{
    std::vector<std::string> out;
    std::error_code ec;
    for (auto it = fs::recursive_directory_iterator(root, ec); !ec && it != fs::recursive_directory_iterator();
         it.increment(ec)) {
        const std::string name = str(it->path().filename());
        if (name.rfind(prefix, 0) == 0 && str(it->path().extension()) == ext)
            out.push_back(str(it->path()));
    }
    std::sort(out.begin(), out.end());
    return out;
}

const tdms::Value *fileProp(const tdms::File &f, const std::string &name)
{
    return tdms::findProperty(f.props, name);
}

double numProp(const tdms::File &f, const std::string &name)
{
    const tdms::Value *v = fileProp(f, name);
    if (!v)
        return -1e300;
    if (const auto *d = std::get_if<double>(v))
        return *d;
    if (const auto *i = std::get_if<int32_t>(v))
        return *i;
    return -1e300;
}

std::string strProp(const tdms::File &f, const std::string &name)
{
    const tdms::Value *v = fileProp(f, name);
    if (!v)
        return std::string();
    if (const auto *s = std::get_if<std::string>(v))
        return *s;
    return std::string();
}

batch::BatchParams loadParams()
{
    batch::BatchParams p;
    p.averages = 1;
    return p;
}

// ---- 写入器 ----

void testRoundTrip()
{
    std::printf("写入器往返：批量分析读回、属性、只读\n");
    const fs::path dir = freshDir("往返 目录");
    SimModel model(cleanParams(3));
    const AcqConfig cfg = acqConfig();
    std::vector<Record> recs;
    for (uint64_t i = 0; i < 5; ++i)
        recs.push_back(makeRecord(model, cfg, i));

    RawTdmsWriter w;
    RawTdmsOptions opt;
    opt.mode = RawTdmsMode::Raw;
    tdms::Properties props = {{"cavity_length_m", 0.5}, {"sample_id", std::string("样品-1")}};
    std::string err;
    CHECK(w.open(str(dir), "101500", opt, props, &err));
    CHECK(w.isOpen());
    for (const Record &r : recs)
        CHECK(w.write(r, 1, &err));
    Record empty;  // 空波形跳过，不计数
    CHECK(w.write(empty, 1, &err));
    CHECK(w.records() == 5);
    CHECK(w.files().size() == 1);
    CHECK(w.bytes() > 5 * 2000 * sizeof(float));
    w.close();
    CHECK(!w.isOpen());
    CHECK(!w.write(recs[0], 1, &err));  // 关闭后不能再写
    CHECK(w.files().size() == 1 && contains(w.files()[0], "raw_101500.tdms"));
    CHECK(isReadOnly(w.files()[0]));

    std::error_code ec;
    CHECK(fs::file_size(u8(w.files()[0]), ec) == w.bytes());

    batch::LoadedWaveforms lw;
    CHECK(batch::loadTdmsWaveforms(w.files()[0], loadParams(), &lw, &err));
    CHECK(lw.records.size() == 5);
    CHECK(lw.note.empty());
    for (size_t i = 0; i < lw.records.size() && i < recs.size(); ++i) {
        const Record &a = lw.records[i];
        const Record &b = recs[i];
        CHECK(a.signal == b.signal);
        CHECK(std::fabs(a.dt - b.dt) < 1e-18);
        CHECK(a.preTrigger == b.preTrigger);
        CHECK(a.seq == b.seq);
        CHECK(a.hostTimeMs == b.hostTimeMs);
        CHECK(a.wavenumber == b.wavenumber);
        CHECK(a.scanIndex == b.scanIndex);
        CHECK(a.scanCycle == b.scanCycle);
        CHECK(a.configVersion == b.configVersion);
    }

    tdms::File f;
    CHECK(tdms::readFile(w.files()[0], &f, &err));
    CHECK(!f.truncated);
    CHECK(strProp(f, "raw_mode") == "raw");
    CHECK(numProp(f, "averages_applied") == 1);
    CHECK(numProp(f, "part") == 1);
    CHECK(numProp(f, "cavity_length_m") == 0.5);
    CHECK(strProp(f, "sample_id") == "样品-1");
    const tdms::Value *created = fileProp(f, "created");
    CHECK(created && std::get_if<tdms::Timestamp>(created)
          && std::get_if<tdms::Timestamp>(created)->toUnixMs() == recs[0].hostTimeMs);
    const tdms::Channel *sig = f.channel("raw", "signal");
    CHECK(sig && sig->type == tdms::DataType::Float);
    if (sig) {
        const tdms::Value *u = tdms::findProperty(sig->props, "unit_string");
        CHECK(u && std::get_if<std::string>(u) && *std::get_if<std::string>(u) == "V");
    }
    const tdms::Channel *si = f.channel("raw", "scan_index");
    CHECK(si && si->type == tdms::DataType::I32);
    const tdms::Channel *seq = f.channel("raw", "seq");
    CHECK(seq && seq->type == tdms::DataType::U64);
}

void testModeOffAndBadArgs()
{
    std::printf("写入器：模式为不保存、时间戳为空时拒绝打开\n");
    const fs::path dir = freshDir("off");
    RawTdmsWriter w;
    RawTdmsOptions opt;
    std::string err;
    CHECK(!w.open(str(dir), "101500", opt, {}, &err));
    CHECK(!err.empty());
    opt.mode = RawTdmsMode::Averaged;
    err.clear();
    CHECK(!w.open(str(dir), "", opt, {}, &err));
    CHECK(!err.empty());
    CHECK(findFiles(dir, "raw_", ".tdms").empty());
    CHECK(std::string(rawTdmsModeName(RawTdmsMode::Off)) == "off");
    CHECK(std::string(rawTdmsModeName(RawTdmsMode::Averaged)) == "averaged");
    CHECK(RawTdmsWriter::fileName("1", 1) == "raw_1.tdms");
    CHECK(RawTdmsWriter::fileName("1", 3) == "raw_1_p3.tdms");
}

void testNoOverwrite()
{
    std::printf("写入器：目标文件已存在时不覆盖\n");
    const fs::path dir = freshDir("no-overwrite");
    const fs::path existing = dir / "raw_120000.tdms";
    {
        std::ofstream f(existing, std::ios::binary);
        f << "old data";
    }
    RawTdmsWriter w;
    RawTdmsOptions opt;
    opt.mode = RawTdmsMode::Raw;
    std::string err;
    CHECK(!w.open(str(dir), "120000", opt, {}, &err));
    CHECK(contains(err, "已存在"));
    std::ifstream in(existing, std::ios::binary);
    const std::string content((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    CHECK(content == "old data");

    // 分卷时下一卷已存在：写入失败，不覆盖，已写的第一卷保留
    const fs::path p2 = dir / "raw_130000_p2.tdms";
    {
        std::ofstream f(p2, std::ios::binary);
        f << "keep";
    }
    SimModel model(cleanParams(5));
    CHECK(w.open(str(dir), "130000", opt, {}, &err));
    CHECK(w.write(makeRecord(model, acqConfig(2000), 0), 1, &err));
    err.clear();
    CHECK(!w.write(makeRecord(model, acqConfig(1000), 1), 1, &err));
    CHECK(contains(err, "分卷") && contains(err, "已存在"));
    CHECK(!w.isOpen());
    std::ifstream in2(p2, std::ios::binary);
    const std::string c2((std::istreambuf_iterator<char>(in2)), std::istreambuf_iterator<char>());
    CHECK(c2 == "keep");
    batch::LoadedWaveforms lw;
    CHECK(batch::loadTdmsWaveforms(str(dir / "raw_130000.tdms"), loadParams(), &lw, &err));
    CHECK(lw.records.size() == 1);
    CHECK(isReadOnly(str(dir / "raw_130000.tdms")));
}

void testSplitOnShape()
{
    std::printf("写入器：点数、采样间隔、触发位置、平均次数变化时分卷\n");
    const fs::path dir = freshDir("split-shape");
    SimModel model(cleanParams(9));
    RawTdmsWriter w;
    RawTdmsOptions opt;
    opt.mode = RawTdmsMode::Averaged;
    std::string err;
    CHECK(w.open(str(dir), "090000", opt, {}, &err));
    uint64_t i = 0;
    for (int k = 0; k < 3; ++k)
        CHECK(w.write(makeRecord(model, acqConfig(2000), i++), 4, &err));
    for (int k = 0; k < 2; ++k)
        CHECK(w.write(makeRecord(model, acqConfig(1000), i++), 4, &err));  // 点数变
    CHECK(w.write(makeRecord(model, acqConfig(1000, 5e6), i++), 4, &err));  // 采样间隔变
    CHECK(w.write(makeRecord(model, acqConfig(1000, 5e6, 50), i++), 4, &err));  // 触发位置变
    CHECK(w.write(makeRecord(model, acqConfig(1000, 5e6, 50), i++), 8, &err));  // 平均次数变
    CHECK(w.write(makeRecord(model, acqConfig(1000, 5e6, 50), i++), 8, &err));
    w.close();
    CHECK(w.records() == 9);
    CHECK(w.files().size() == 5);
    const std::vector<size_t> expect = {3, 2, 1, 1, 2};
    const std::vector<int> samples = {2000, 1000, 1000, 1000, 1000};
    const std::vector<int> pres = {100, 100, 100, 50, 50};
    const std::vector<int> avgs = {4, 4, 4, 4, 8};
    uint64_t seq = 500;
    for (size_t k = 0; k < w.files().size() && k < expect.size(); ++k) {
        CHECK(contains(w.files()[k], k == 0 ? "raw_090000.tdms" : "raw_090000_p" + std::to_string(k + 1) + ".tdms"));
        CHECK(isReadOnly(w.files()[k]));
        batch::LoadedWaveforms lw;
        CHECK(batch::loadTdmsWaveforms(w.files()[k], loadParams(), &lw, &err));
        CHECK(lw.records.size() == expect[k]);
        for (const Record &r : lw.records) {
            CHECK(static_cast<int>(r.signal.size()) == samples[k]);
            CHECK(r.preTrigger == pres[k]);
            CHECK(r.seq == seq++);
        }
        tdms::File f;
        CHECK(tdms::readFile(w.files()[k], &f, &err));
        CHECK(numProp(f, "part") == static_cast<double>(k + 1));
        CHECK(numProp(f, "averages_applied") == avgs[k]);
        CHECK(strProp(f, "raw_mode") == "averaged");
    }
}

void testSplitOnSize()
{
    std::printf("写入器：超过单文件上限时分卷\n");
    const fs::path dir = freshDir("split-size");
    SimModel model(cleanParams(11));
    RawTdmsWriter w;
    RawTdmsOptions opt;
    opt.mode = RawTdmsMode::Raw;
    opt.maxFileBytes = 30000;  // 每条约 8 KB：每卷 3 条
    std::string err;
    CHECK(w.open(str(dir), "100000", opt, {}, &err));
    for (uint64_t i = 0; i < 10; ++i)
        CHECK(w.write(makeRecord(model, acqConfig(2000), i), 1, &err));
    w.close();
    CHECK(w.records() == 10);
    CHECK(w.files().size() == 4);
    uint64_t total = 0, bytes = 0;
    std::error_code ec;
    for (const std::string &p : w.files()) {
        const uint64_t sz = fs::file_size(u8(p), ec);
        bytes += sz;
        CHECK(sz <= opt.maxFileBytes);
        batch::LoadedWaveforms lw;
        CHECK(batch::loadTdmsWaveforms(p, loadParams(), &lw, &err));
        total += lw.records.size();
    }
    CHECK(total == 10);
    CHECK(bytes == w.bytes());

    // 单条就超过上限：每卷一条，照样写，不丢数据
    RawTdmsWriter w2;
    opt.maxFileBytes = 100;
    CHECK(w2.open(str(dir), "100001", opt, {}, &err));
    for (uint64_t i = 0; i < 3; ++i)
        CHECK(w2.write(makeRecord(model, acqConfig(2000), i), 1, &err));
    w2.close();
    CHECK(w2.files().size() == 3);
}

void testSplitOnSizeKeepsAveragingGroups()
{
    std::printf("写入器：按大小分卷只在平均组开头分，录制开始时的半组不写\n");
    const fs::path dir = freshDir("split-size-groups");
    SimModel model(cleanParams(12));
    RawTdmsWriter w;
    RawTdmsOptions opt;
    opt.mode = RawTdmsMode::Raw;
    opt.maxFileBytes = 30000;  // 每条约 8 KB：不按组时每卷 3 条
    std::string err;
    CHECK(w.open(str(dir), "100100", opt, {}, &err));
    // 前 2 条是录制开始前那组的后半：跳过
    for (uint64_t i = 0; i < 2; ++i)
        CHECK(w.write(makeRecord(model, acqConfig(2000), i), 1, &err, false));
    CHECK(w.records() == 0);
    // 之后每 4 条一组
    for (uint64_t i = 0; i < 12; ++i) {
        Record r = makeRecord(model, acqConfig(2000), 2 + i);
        r.scanIndex = -1;
        r.scanCycle = 0;
        CHECK(w.write(r, 1, &err, i % 4 == 0));
    }
    w.close();
    CHECK(w.records() == 12);
    CHECK(w.files().size() == 3);
    batch::BatchParams bp;
    bp.averages = 4;
    const batch::BatchResult br = batch::runBatch(w.files(), bp);
    CHECK(br.paramError.empty());
    CHECK(br.rows.size() == 3);
    for (const std::string &p : w.files()) {
        batch::LoadedWaveforms lw;
        CHECK(batch::loadTdmsWaveforms(p, loadParams(), &lw, &err));
        CHECK(lw.records.size() == 4);
    }
}

void testEmptyFile()
{
    std::printf("写入器：一条都没写就关闭，文件仍然合法、有属性\n");
    const fs::path dir = freshDir("empty");
    RawTdmsWriter w;
    RawTdmsOptions opt;
    opt.mode = RawTdmsMode::Raw;
    std::string err;
    CHECK(w.open(str(dir), "110000", opt, {{"sample_id", std::string("S")}}, &err));
    w.close();
    CHECK(w.files().size() == 1);
    tdms::File f;
    CHECK(tdms::readFile(w.files()[0], &f, &err));
    CHECK(strProp(f, "sample_id") == "S");
    CHECK(strProp(f, "raw_mode") == "raw");
    CHECK(f.channel("raw", "signal") == nullptr);
    batch::LoadedWaveforms lw;
    CHECK(!batch::loadTdmsWaveforms(w.files()[0], loadParams(), &lw, &err));
    CHECK(isReadOnly(w.files()[0]));
}

void testWriteFailure()
{
#if !defined(_WIN32)
    std::printf("写入器：写入失败（目录被删）后停写\n");
    const fs::path dir = freshDir("fail");
    SimModel model(cleanParams(13));
    RawTdmsWriter w;
    RawTdmsOptions opt;
    opt.mode = RawTdmsMode::Raw;
    std::string err;
    CHECK(w.open(str(dir), "140000", opt, {}, &err));
    CHECK(w.write(makeRecord(model, acqConfig(2000), 0), 1, &err));
    std::error_code ec;
    fs::remove_all(dir, ec);
    err.clear();
    CHECK(!w.write(makeRecord(model, acqConfig(1000), 1), 1, &err));  // 分卷时目录已不存在
    CHECK(!err.empty());
    CHECK(!w.isOpen());
    CHECK(!w.write(makeRecord(model, acqConfig(1000), 2), 1, &err));
    CHECK(w.records() == 1);
#endif
}

// ---- ResultWriter：时间戳与 abandon ----

std::string hhmmss(std::time_t t)
{
    std::tm tm{};
#if defined(_WIN32)
    localtime_s(&tm, &t);
#else
    localtime_r(&t, &tm);
#endif
    char buf[16];
    std::strftime(buf, sizeof(buf), "%H%M%S", &tm);
    return buf;
}

std::string ymd(std::time_t t)
{
    std::tm tm{};
#if defined(_WIN32)
    localtime_s(&tm, &t);
#else
    localtime_r(&t, &tm);
#endif
    char buf[16];
    std::strftime(buf, sizeof(buf), "%Y-%m-%d", &tm);
    return buf;
}

void testResultWriterStamp()
{
    std::printf("ResultWriter：时间戳避开已有 raw_*.tdms；abandon 删除刚建的文件\n");
    const fs::path root = freshDir("stamp");
    const std::time_t now = std::time(nullptr);
    // 当前秒和之后几秒都预先放一个 raw_ 文件：无论 open 落在哪一秒，都必须换一个时间戳
    std::vector<std::string> taken;
    for (int k = 0; k < 4; ++k) {
        const fs::path d = root / ymd(now + k) / "S1";
        std::error_code ec;
        fs::create_directories(d, ec);
        const std::string stamp = hhmmss(now + k);
        taken.push_back(stamp);
        std::ofstream f(d / ("raw_" + stamp + ".tdms"), std::ios::binary);
        f << "x";
    }
    ResultWriter rw;
    std::string err;
    CHECK(rw.open(str(root), "S1", {}, &err));
    CHECK(!rw.stamp().empty());
    CHECK(std::find(taken.begin(), taken.end(), rw.stamp()) == taken.end());
    const std::string dir = rw.directory();
    const size_t rawBefore = findFiles(u8(dir), "raw_", ".tdms").size();
    CHECK(rawBefore >= 1);
    rw.abandon();
    CHECK(!rw.isOpen());
    CHECK(findFiles(u8(dir), "fit_", ".txt").empty());
    CHECK(findFiles(u8(dir), "rejected_", ".txt").empty());
    CHECK(findFiles(u8(dir), "stats_", ".txt").empty());
    CHECK(findFiles(u8(dir), "raw_", ".tdms").size() == rawBefore);  // 已有的不动
}

// ---- 引擎 ----

struct EngineRun {
    std::vector<FitRow> rows;
    std::vector<std::pair<int, std::string>> logs;
};

void setupEngine(CrdsEngine &e, EngineRun &run)
{
    CrdsEngine::Callbacks cb;
    cb.row = [&run](const FitRow &r) { run.rows.push_back(r); };
    cb.log = [&run](int level, const std::string &m) { run.logs.emplace_back(level, m); };
    e.setCallbacks(cb);
    ProcParams p;
    p.phys.repeatGroups = 5;
    e.setParams(p);
}

void testEngineMode(RawTdmsMode mode, const std::string &name)
{
    std::printf("引擎：%s 模式，与离线批量分析结果一致\n", name.c_str());
    const fs::path root = freshDir("engine-" + name);
    CrdsEngine e;
    EngineRun run;
    setupEngine(e, run);
    RecordingOptions opt;
    opt.rawTdms.mode = mode;
    std::string err;
    CHECK(e.startRecording(str(root), "样品 A", &err, opt));
    CHECK(e.stats().rawTdmsActive == (mode != RawTdmsMode::Off));

    const int averages = 4;
    SimModel model(cleanParams(17));
    const AcqConfig cfg = acqConfig();
    for (uint64_t i = 0; i < 40; ++i) {
        Record r = makeRecord(model, cfg, i);
        r.scanIndex = -1;
        r.scanCycle = 0;
        e.processForTest(r, averages);
    }
    const EngineStats st = e.stats();
    e.stopRecording();
    CHECK(!e.stats().rawTdmsActive);

    const std::vector<std::string> tdmsFiles = findFiles(root, "raw_", ".tdms");
    const std::vector<std::string> fitFiles = findFiles(root, "fit_", ".txt");
    CHECK(fitFiles.size() == 1);
    CHECK(run.rows.size() == 10);
    if (mode == RawTdmsMode::Off) {
        CHECK(tdmsFiles.empty());
        CHECK(st.rawTdmsRecords == 0);
        return;
    }
    CHECK(tdmsFiles.size() == 1);
    if (tdmsFiles.size() != 1 || fitFiles.size() != 1)
        return;
    // 同目录、同时间戳
    const fs::path tp = u8(tdmsFiles[0]);
    const fs::path fp = u8(fitFiles[0]);
    CHECK(tp.parent_path() == fp.parent_path());
    CHECK(str(tp.filename()).substr(4) == str(fp.filename()).substr(4, str(fp.filename()).size() - 8) + ".tdms");
    CHECK(isReadOnly(tdmsFiles[0]));
    CHECK(st.rawTdmsRecords == (mode == RawTdmsMode::Raw ? 40u : 10u));
    std::error_code ec;
    CHECK(st.rawTdmsBytes == fs::file_size(tp, ec));

    tdms::File f;
    CHECK(tdms::readFile(tdmsFiles[0], &f, &err));
    CHECK(strProp(f, "sample_id") == "样品 A");
    CHECK(strProp(f, "raw_mode") == rawTdmsModeName(mode));
    CHECK(numProp(f, "averages_applied") == (mode == RawTdmsMode::Raw ? 1 : averages));
    CHECK(fileProp(f, "r2_threshold") != nullptr);
    CHECK(fileProp(f, "cavity_length_m") != nullptr);

    // 离线批量分析：原始模式按同样条数平均，平均后模式不再平均，τ 应与在线逐条一致
    batch::BatchParams bp;
    bp.proc = e.params();
    bp.averages = mode == RawTdmsMode::Raw ? averages : 1;
    const batch::BatchResult br = batch::runBatch({tdmsFiles[0]}, bp);
    CHECK(br.paramError.empty());
    CHECK(br.rows.size() == run.rows.size());
    for (size_t i = 0; i < br.rows.size() && i < run.rows.size(); ++i) {
        CHECK(br.rows[i].fitOk);
        CHECK(br.rows[i].row.seq == run.rows[i].seq);
        CHECK(std::fabs(br.rows[i].row.tau_us - run.rows[i].tau_us) <= 1e-9 * run.rows[i].tau_us);
        CHECK(br.rows[i].row.spikesRemoved == run.rows[i].spikesRemoved);
        CHECK(br.rows[i].row.valid == run.rows[i].valid);
    }
}

// 引擎录到的 TDMS 按卷号排序（_p10 排在 _p2 之后）
std::vector<std::string> sortedParts(std::vector<std::string> v)
{
    std::sort(v.begin(), v.end(), [](const std::string &a, const std::string &b) {
        return a.size() != b.size() ? a.size() < b.size() : a < b;
    });
    return v;
}

void testEngineRawSplitAndStartAlignment()
{
    std::printf("引擎：原始模式按大小分卷、录制开始时平均器有半组，离线分析与在线一致\n");
    const fs::path root = freshDir("engine-raw-split");
    CrdsEngine e;
    EngineRun run;
    setupEngine(e, run);
    const int averages = 4;
    SimModel model(cleanParams(23));
    const AcqConfig cfg = acqConfig();
    uint64_t i = 0;
    // 录制前先进 2 条：平均器里留下半组
    for (; i < 2; ++i) {
        Record r = makeRecord(model, cfg, i);
        r.scanIndex = -1;
        r.scanCycle = 0;
        e.processForTest(r, averages);
    }
    CHECK(run.rows.empty());

    RecordingOptions opt;
    opt.rawTdms.mode = RawTdmsMode::Raw;
    opt.rawTdms.maxFileBytes = 30000;  // 每条约 8 KB，小于一组
    std::string err;
    CHECK(e.startRecording(str(root), "S", &err, opt));
    for (; i < 42; ++i) {
        Record r = makeRecord(model, cfg, i);
        r.scanIndex = -1;
        r.scanCycle = 0;
        e.processForTest(r, averages);
    }
    e.stopRecording();
    // 在线：第 1 组含录制前的 2 条，共 10 组
    CHECK(run.rows.size() == 10);
    const std::vector<std::string> files = sortedParts(findFiles(root, "raw_", ".tdms"));
    // 跳过录制开始时的半组 2 条；之后每组约 32 KB 超过上限，每组一卷：9 个整组 + 末尾没凑满的 2 条，共 10 卷
    CHECK(files.size() == 10);
    batch::BatchParams bp;
    bp.proc = e.params();
    bp.averages = averages;
    const batch::BatchResult br = batch::runBatch(files, bp);
    CHECK(br.paramError.empty());
    // 离线：去掉含录制前数据的第 1 组，其余 9 组与在线逐条一致
    CHECK(br.rows.size() == 9);
    for (size_t k = 0; k < br.rows.size() && k + 1 < run.rows.size(); ++k) {
        const FitRow &on = run.rows[k + 1];
        CHECK(br.rows[k].fitOk);
        CHECK(br.rows[k].row.seq == on.seq);
        CHECK(std::fabs(br.rows[k].row.tau_us - on.tau_us) <= 1e-9 * on.tau_us);
    }
}

void testEngineWriteFailure()
{
#if !defined(_WIN32)
    std::printf("引擎：TDMS 写入失败只停 TDMS，TXT 照常\n");
    const fs::path root = freshDir("engine-fail");
    CrdsEngine e;
    EngineRun run;
    setupEngine(e, run);
    RecordingOptions opt;
    opt.rawTdms.mode = RawTdmsMode::Raw;
    std::string err;
    CHECK(e.startRecording(str(root), "S", &err, opt));
    SimModel model(cleanParams(19));
    for (uint64_t i = 0; i < 4; ++i)
        e.processForTest(makeRecord(model, acqConfig(2000), i), 1);
    // 删掉录制目录：下一次分卷时无法建新文件（Linux 下已打开的 TXT 仍可写）
    const std::vector<std::string> tdmsFiles = findFiles(root, "raw_", ".tdms");
    CHECK(tdmsFiles.size() == 1);
    if (tdmsFiles.size() != 1)
        return;
    const fs::path dir = u8(tdmsFiles[0]).parent_path();
    std::error_code ec;
    makeWritable(dir);
    fs::remove_all(dir, ec);
    for (uint64_t i = 4; i < 8; ++i)
        e.processForTest(makeRecord(model, acqConfig(1000), i), 1);  // 点数变：要分卷
    const EngineStats st = e.stats();
    CHECK(!st.rawTdmsActive);
    CHECK(st.rawTdmsRecords == 4);
    CHECK(st.recording);
    bool logged = false;
    for (const auto &l : run.logs)
        logged = logged || (l.first == 3 && contains(l.second, "TDMS") && contains(l.second, "TXT"));
    CHECK(logged);
    CHECK(run.rows.size() == 8);  // 处理照常
    e.stopRecording();
#endif
}

void testEngineStartFailure()
{
    std::printf("引擎：录制目录建不了时开始录制失败，TDMS 不处于写入状态\n");
    // ResultWriter 的时间戳已避开同名 raw_*.tdms，TDMS 单独打不开的情形难以稳定构造；
    // 打不开后删除 TXT 的 abandon() 在 testResultWriterStamp 里单独测
    const fs::path root = freshDir("engine-start");
    const fs::path fileAsRoot = root / "not-a-dir";
    {
        std::ofstream f(fileAsRoot);
        f << "x";
    }
    CrdsEngine e;
    EngineRun run;
    setupEngine(e, run);
    RecordingOptions opt;
    opt.rawTdms.mode = RawTdmsMode::Averaged;
    std::string err;
    CHECK(!e.startRecording(str(fileAsRoot), "S", &err, opt));
    CHECK(!err.empty());
    CHECK(!e.recording());
    CHECK(!e.stats().rawTdmsActive);
}

} // namespace

int main()
{
    std::error_code ec;
    g_root = fs::temp_directory_path(ec) / u8("crds_rawtdms_tests 原始波形");
    makeWritable(g_root);
    fs::remove_all(g_root, ec);
    fs::create_directories(g_root, ec);

    testRoundTrip();
    testModeOffAndBadArgs();
    testNoOverwrite();
    testSplitOnShape();
    testSplitOnSize();
    testSplitOnSizeKeepsAveragingGroups();
    testEmptyFile();
    testWriteFailure();
    testResultWriterStamp();
    testEngineMode(RawTdmsMode::Off, "off");
    testEngineMode(RawTdmsMode::Averaged, "averaged");
    testEngineMode(RawTdmsMode::Raw, "raw");
    testEngineRawSplitAndStartAlignment();
    testEngineWriteFailure();
    testEngineStartFailure();

    makeWritable(g_root);
    fs::remove_all(g_root, ec);
    std::printf("%d 项检查，%d 项失败\n", g_checks, g_failed);
    return g_failed == 0 ? 0 : 1;
}
