// TDMS 写入 / 读取测试（S2.4a）：按格式规范手工拼字节对照、往返一致、省略元数据的段、
// 读取器的交错 / 增量元数据 / “与上一段相同”索引、截断文件、坏文件、时间戳换算、路径转义
#include "engine/Tdms.h"

#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <random>
#include <string>
#include <system_error>
#include <vector>

using namespace crds::tdms;

namespace {

int g_failed = 0;
int g_checks = 0;

void check(bool ok, const char *what)
{
    ++g_checks;
    if (!ok) {
        ++g_failed;
        std::printf("  失败：%s\n", what);
    }
}

std::string tmpPath(const char *name)
{
    return (std::filesystem::temp_directory_path() / name).string();
}

std::string readAll(const std::string &path)
{
    std::ifstream in(path, std::ios::binary);
    return std::string(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
}

void writeAll(const std::string &path, const std::string &bytes)
{
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    out.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
}

// ---- 按格式规范手工拼字节（与被测代码独立）----
void u32(std::string &b, uint32_t v)
{
    for (int i = 0; i < 4; ++i)
        b.push_back(static_cast<char>((v >> (8 * i)) & 0xFF));
}
void u64(std::string &b, uint64_t v)
{
    for (int i = 0; i < 8; ++i)
        b.push_back(static_cast<char>((v >> (8 * i)) & 0xFF));
}
void str(std::string &b, const std::string &s)
{
    u32(b, static_cast<uint32_t>(s.size()));
    b += s;
}
void f64(std::string &b, double v)
{
    uint64_t u;
    std::memcpy(&u, &v, 8);
    u64(b, u);
}
void i16(std::string &b, int16_t v)
{
    const uint16_t u = static_cast<uint16_t>(v);
    b.push_back(static_cast<char>(u & 0xFF));
    b.push_back(static_cast<char>(u >> 8));
}
std::string segment(uint32_t toc, const std::string &meta, const std::string &raw)
{
    std::string b = "TDSm";
    u32(b, toc);
    u32(b, 4713);
    u64(b, meta.size() + raw.size());
    u64(b, meta.size());
    return b + meta + raw;
}
constexpr uint32_t kMeta = 0x2, kNewObj = 0x4, kRaw = 0x8, kInterleaved = 0x20, kBigEndian = 0x40;

bool near(double a, double b)
{
    return std::fabs(a - b) <= 1e-12 * std::max(1.0, std::fabs(b));
}

template <typename T>
bool getProp(const Properties &props, const char *name, T *out)
{
    const Value *v = findProperty(props, name);
    if (!v || !std::holds_alternative<T>(*v))
        return false;
    *out = std::get<T>(*v);
    return true;
}

void testGoldenBytes()
{
    std::printf("[与手工拼出的字节一致]\n");
    const std::string path = tmpPath("crds_tdms_golden.tdms");
    {
        Writer w;
        std::string err;
        check(w.open(path, &err), "打开");
        w.setFileProperty("title", std::string("t"));
        check(w.write("g", "c", std::vector<double>{1.0, 2.0}, &err), "写第 1 段");
        check(w.write("g", "c", std::vector<double>{3.0, 4.0}, &err), "写第 2 段");
        check(w.segmentCount() == 2, "共 2 段");
    }
    std::string meta;
    u32(meta, 3);
    str(meta, "/");
    u32(meta, 0xFFFFFFFF);
    u32(meta, 1);
    str(meta, "title");
    u32(meta, 0x20);
    str(meta, "t");
    str(meta, "/'g'");
    u32(meta, 0xFFFFFFFF);
    u32(meta, 0);
    str(meta, "/'g'/'c'");
    u32(meta, 20);
    u32(meta, 10);  // double
    u32(meta, 1);
    u64(meta, 2);
    u32(meta, 0);
    std::string raw1, raw2;
    f64(raw1, 1.0);
    f64(raw1, 2.0);
    f64(raw2, 3.0);
    f64(raw2, 4.0);
    const std::string expected = segment(kMeta | kNewObj | kRaw, meta, raw1) + segment(kRaw, "", raw2);
    const std::string got = readAll(path);
    check(got.size() == expected.size(), "文件长度一致");
    check(got == expected, "逐字节一致（第 2 段只有原始数据）");
    std::error_code ec;
    std::filesystem::remove(path, ec);
}

void testRoundTrip()
{
    std::printf("[多组多通道多类型往返]\n");
    const std::string path = tmpPath("crds_tdms_roundtrip.tdms");
    const Timestamp ts = Timestamp::fromUnixMs(1764547200123LL);  // 2025-12-01 00:00:00.123 UTC
    std::vector<double> d1 = {1.5, -2.25, 3e-9};
    std::vector<float> f1 = {0.5f, -1.0f};
    std::vector<int16_t> s1 = {-32768, 0, 32767};
    std::vector<uint8_t> b1 = {0, 255};
    std::vector<int64_t> l1 = {-(1LL << 40), 7};
    {
        Writer w;
        std::string err;
        check(w.open(path, &err), "打开");
        w.setFileProperty("样品编号", std::string("S001 空腔"));
        w.setFileProperty("cavity_length_m", 0.5);
        w.setFileProperty("averages", int32_t(100));
        w.setFileProperty("records", uint64_t(1) << 40);
        w.setFileProperty("big", int64_t(-5));
        w.setFileProperty("flags", uint32_t(7));
        w.setFileProperty("ok", true);
        w.setFileProperty("start", ts);
        w.setGroupProperty("raw", "desc", std::string("原始波形"));
        w.setChannelProperty("raw", "signal", "unit_string", std::string("V"));
        std::vector<ChannelData> seg = {
            {"raw", "signal", DataType::Double, d1.data(), d1.size()},
            {"raw", "ttl", DataType::Float, f1.data(), f1.size()},
            {"adc", "codes", DataType::I16, s1.data(), s1.size()},
            {"adc", "u8", DataType::U8, b1.data(), b1.size()},
            {"adc", "i64", DataType::I64, l1.data(), l1.size()},
        };
        check(w.writeSegment(seg, &err), "写多通道段");
        check(w.writeSegment(seg, &err), "再写一段同结构");
        // 长度变化：必须重新写元数据
        std::vector<double> d2 = {9.0};
        check(w.write("raw", "signal", d2, &err), "写不同结构的段");
        check(w.segmentCount() == 3, "共 3 段");
    }
    File f;
    std::string err;
    check(readFile(path, &f, &err), "读回");
    check(!f.truncated && f.segments == 3, "3 段完整");
    std::string s;
    double d = 0;
    int32_t i32 = 0;
    uint64_t u64v = 0;
    int64_t i64v = 0;
    uint32_t u32v = 0;
    bool b = false;
    Timestamp t2;
    check(getProp(f.props, "样品编号", &s) && s == "S001 空腔", "中文字符串属性");
    check(getProp(f.props, "cavity_length_m", &d) && d == 0.5, "double 属性");
    check(getProp(f.props, "averages", &i32) && i32 == 100, "int32 属性");
    check(getProp(f.props, "records", &u64v) && u64v == (uint64_t(1) << 40), "uint64 属性");
    check(getProp(f.props, "big", &i64v) && i64v == -5, "int64 属性");
    check(getProp(f.props, "flags", &u32v) && u32v == 7, "uint32 属性");
    check(getProp(f.props, "ok", &b) && b, "bool 属性");
    check(getProp(f.props, "start", &t2) && t2 == ts && t2.toUnixMs() == 1764547200123LL, "时间戳属性");
    const Group *g = f.group("raw");
    check(g && getProp(g->props, "desc", &s) && s == "原始波形", "组属性");
    check(f.groups.size() == 2, "2 个组");
    check(f.channels.size() == 5, "5 个通道");

    const Channel *sig = f.channel("raw", "signal");
    check(sig && sig->data.size() == 7, "signal 共 7 个点（3+3+1）");
    if (sig && sig->data.size() == 7) {
        check(near(sig->data[0], 1.5) && near(sig->data[2], 3e-9) && near(sig->data[4], -2.25) &&
                  near(sig->data[6], 9.0),
              "signal 数值与顺序");
        check(getProp(sig->props, "unit_string", &s) && s == "V", "通道属性");
        check(sig->type == DataType::Double, "signal 类型");
    }
    const Channel *ttl = f.channel("raw", "ttl");
    check(ttl && ttl->data.size() == 4 && ttl->data[1] == -1.0 && ttl->type == DataType::Float, "float 通道");
    const Channel *codes = f.channel("adc", "codes");
    check(codes && codes->data.size() == 6 && codes->data[0] == -32768.0 && codes->data[2] == 32767.0, "int16 通道");
    const Channel *u8c = f.channel("adc", "u8");
    check(u8c && u8c->data.size() == 4 && u8c->data[1] == 255.0, "uint8 通道");
    const Channel *l = f.channel("adc", "i64");
    check(l && l->data.size() == 4 && l->data[0] == -1099511627776.0, "int64 通道");

    // 第 2 段只有原始数据：段头 ToC = kTocRawData
    const std::string bytes = readAll(path);
    uint64_t seg1Len = 0;
    for (int i = 7; i >= 0; --i)
        seg1Len = (seg1Len << 8) | static_cast<unsigned char>(bytes[12 + i]);
    const size_t seg2 = 28 + static_cast<size_t>(seg1Len);
    check(bytes.size() > seg2 + 8 && bytes.compare(seg2, 4, "TDSm") == 0 &&
              static_cast<unsigned char>(bytes[seg2 + 4]) == kRaw,
          "同结构的第 2 段省略元数据");
    std::error_code ec;
    std::filesystem::remove(path, ec);
}

void testPropertiesOnlyThenRaw()
{
    std::printf("[只写属性的段之后不能省略元数据]\n");
    const std::string path = tmpPath("crds_tdms_props.tdms");
    {
        Writer w;
        std::string err;
        w.open(path, &err);
        check(w.write("g", "a", std::vector<double>{1, 2}, &err), "写 a");
        w.setChannelProperty("g", "a", "note", std::string("x"));
        check(w.writeProperties(&err), "只写属性");
        check(w.write("g", "a", std::vector<double>{3, 4}, &err), "再写 a（应带元数据）");
        w.setGroupProperty("g", "closed", true);  // close() 时补写
    }
    File f;
    std::string err;
    check(readFile(path, &f, &err), "读回");
    const Channel *a = f.channel("g", "a");
    check(a && a->data == std::vector<double>({1, 2, 3, 4}), "数据 1 2 3 4");
    std::string s;
    check(a && getProp(a->props, "note", &s) && s == "x", "属性段写入的通道属性");
    bool closed = false;
    const Group *g = f.group("g");
    check(g && getProp(g->props, "closed", &closed) && closed, "close() 补写待写属性");
    check(f.segments == 4, "共 4 段");
    std::error_code ec;
    std::filesystem::remove(path, ec);
}

void testWaveformAndEscaping()
{
    std::printf("[波形属性与路径转义]\n");
    check(groupPath("a'b") == "/'a''b'", "组名单引号转义");
    check(channelPath("g", "it's") == "/'g'/'it''s'", "通道名单引号转义");
    std::vector<std::string> parts;
    check(parsePath("/'a''b'/'c'", &parts) && parts.size() == 2 && parts[0] == "a'b" && parts[1] == "c", "解析转义路径");
    check(parsePath("/", &parts) && parts.empty(), "解析根");
    check(!parsePath("/'a", &parts), "未闭合的引号");
    check(!parsePath("a", &parts), "缺少斜杠");

    const std::string path = tmpPath("crds_tdms_wf.tdms");
    {
        Writer w;
        std::string err;
        w.open(path, &err);
        w.setWaveformProperties("it's", "ch'1", Timestamp::fromUnixMs(0), 1e-7, -2e-5, 4);
        check(w.write("it's", "ch'1", std::vector<float>{1, 2, 3, 4}, &err), "写波形");
    }
    File f;
    std::string err;
    check(readFile(path, &f, &err), "读回");
    const Channel *c = f.channel("it's", "ch'1");
    double dt = 0, off = 0;
    int32_t n = 0;
    Timestamp t0;
    check(c && c->data.size() == 4, "带单引号的名字往返");
    check(c && getProp(c->props, "wf_increment", &dt) && dt == 1e-7, "wf_increment");
    check(c && getProp(c->props, "wf_start_offset", &off) && off == -2e-5, "wf_start_offset");
    check(c && getProp(c->props, "wf_samples", &n) && n == 4, "wf_samples");
    check(c && getProp(c->props, "wf_start_time", &t0) && t0.seconds == kUnixEpochFrom1904 && t0.fractions == 0,
          "wf_start_time");
    std::error_code ec;
    std::filesystem::remove(path, ec);
}

void testTimestamp()
{
    std::printf("[时间戳换算]\n");
    const Timestamp a = Timestamp::fromUnixMs(0);
    check(a.seconds == 2082844800 && a.fractions == 0, "Unix 0 = 1904 起 2082844800 秒");
    const Timestamp b = Timestamp::fromUnixMs(1500);
    check(b.seconds == 2082844801 && b.fractions == 9223372036854775808ull, "1.5 秒的小数部分为 2^63");
    const Timestamp c = Timestamp::fromUnixMs(-1);
    check(c.seconds == 2082844799 && c.toUnixMs() == -1, "负的毫秒");
    bool ok = true;
    for (int64_t ms : {1LL, 999LL, 1000LL, 123456789LL, 1764547200999LL, -1001LL})
        ok = ok && Timestamp::fromUnixMs(ms).toUnixMs() == ms;
    check(ok, "毫秒往返");
}

void testReaderInterleaved()
{
    std::printf("[读取交错数据]\n");
    std::string meta;
    u32(meta, 2);
    str(meta, "/'g'/'a'");
    u32(meta, 20);
    u32(meta, 2);  // I16
    u32(meta, 1);
    u64(meta, 3);
    u32(meta, 0);
    str(meta, "/'g'/'b'");
    u32(meta, 20);
    u32(meta, 2);
    u32(meta, 1);
    u64(meta, 3);
    u32(meta, 0);
    std::string raw;
    for (int i = 0; i < 3; ++i) {
        i16(raw, static_cast<int16_t>(i));        // a
        i16(raw, static_cast<int16_t>(-10 - i));  // b
    }
    const std::string path = tmpPath("crds_tdms_interleaved.tdms");
    writeAll(path, segment(kMeta | kNewObj | kRaw | kInterleaved, meta, raw));
    File f;
    std::string err;
    check(readFile(path, &f, &err), "读回");
    const Channel *a = f.channel("g", "a");
    const Channel *b = f.channel("g", "b");
    check(a && a->data == std::vector<double>({0, 1, 2}), "a = 0 1 2");
    check(b && b->data == std::vector<double>({-10, -11, -12}), "b = -10 -11 -12");
    check(f.group("g") != nullptr, "组由通道路径自动建立");
    std::error_code ec;
    std::filesystem::remove(path, ec);
}

void testReaderIncremental()
{
    std::printf("[读取增量元数据与“与上一段相同”索引]\n");
    // 段 1：新对象列表，a（I32×2）
    std::string m1;
    u32(m1, 1);
    str(m1, "/'g'/'a'");
    u32(m1, 20);
    u32(m1, 3);
    u32(m1, 1);
    u64(m1, 2);
    u32(m1, 0);
    std::string r1;
    u32(r1, 1);
    u32(r1, 2);
    // 段 2：增量元数据（不设新对象列表），追加 b（double×1），a 沿用
    std::string m2;
    u32(m2, 1);
    str(m2, "/'g'/'b'");
    u32(m2, 20);
    u32(m2, 10);
    u32(m2, 1);
    u64(m2, 1);
    u32(m2, 0);
    std::string r2;
    u32(r2, 3);
    u32(r2, 4);
    f64(r2, 0.5);
    // 段 3：a 用“与上一段相同”索引并加属性；原始数据两块
    std::string m3;
    u32(m3, 1);
    str(m3, "/'g'/'a'");
    u32(m3, 0);
    u32(m3, 1);
    str(m3, "k");
    u32(m3, 3);
    u32(m3, 42);
    std::string r3;
    for (int k = 0; k < 2; ++k) {
        u32(r3, 5 + 2 * k);
        u32(r3, 6 + 2 * k);
        f64(r3, 1.5 + k);
    }
    // 段 4：没有元数据，沿用上一段对象列表
    std::string r4;
    u32(r4, 9);
    u32(r4, 10);
    f64(r4, 3.5);
    const std::string path = tmpPath("crds_tdms_incremental.tdms");
    writeAll(path, segment(kMeta | kNewObj | kRaw, m1, r1) + segment(kMeta | kRaw, m2, r2) +
                       segment(kMeta | kRaw, m3, r3) + segment(kRaw, "", r4));
    File f;
    std::string err;
    check(readFile(path, &f, &err), "读回");
    const Channel *a = f.channel("g", "a");
    const Channel *b = f.channel("g", "b");
    check(a && a->data == std::vector<double>({1, 2, 3, 4, 5, 6, 7, 8, 9, 10}), "a = 1..10");
    check(b && b->data == std::vector<double>({0.5, 1.5, 2.5, 3.5}), "b = 0.5 1.5 2.5 3.5");
    int32_t k = 0;
    check(a && getProp(a->props, "k", &k) && k == 42, "增量段里的属性");
    check(f.segments == 4, "4 段");
    std::error_code ec;
    std::filesystem::remove(path, ec);
}

void testTruncated()
{
    std::printf("[截断文件]\n");
    const std::string path = tmpPath("crds_tdms_trunc.tdms");
    {
        Writer w;
        std::string err;
        w.open(path, &err);
        for (int k = 0; k < 3; ++k)
            w.write("g", "c", std::vector<double>{double(k), double(k) + 0.5}, &err);
    }
    const std::string full = readAll(path);
    // 最后一段原始数据少 5 个字节：读出前两段，标记截断
    writeAll(path, full.substr(0, full.size() - 5));
    File f;
    std::string err;
    check(readFile(path, &f, &err), "截断文件可以读");
    const Channel *c = f.channel("g", "c");
    check(f.truncated, "标记为截断");
    check(c && c->data == std::vector<double>({0, 0.5, 1, 1.5}), "只读出完整的数据块");

    // 只剩半个段头
    writeAll(path, full.substr(0, full.size() - 16 - 28 + 10));
    check(readFile(path, &f, &err) && f.truncated, "半个段头也能读");

    // 段长写成 0xFFFFFFFFFFFFFFFF（写入未完成的标记），数据其实是完整的
    std::string m = full;
    const size_t last = full.size() - 16 - 28;
    for (int i = 0; i < 8; ++i)
        m[last + 12 + i] = static_cast<char>(0xFF);
    writeAll(path, m);
    check(readFile(path, &f, &err), "段长未知的最后一段");
    c = f.channel("g", "c");
    check(f.truncated && c && c->data.size() == 6, "按文件剩余长度读出完整数据");
    std::error_code ec;
    std::filesystem::remove(path, ec);
}

void testCorrupt()
{
    std::printf("[坏文件]\n");
    const std::string path = tmpPath("crds_tdms_bad.tdms");
    File f;
    std::string err;

    writeAll(path, "TDSh" + std::string(24, '\0'));
    check(!readFile(path, &f, &err) && err.find("索引文件") != std::string::npos, "索引文件给出提示");
    writeAll(path, std::string("NOPE") + std::string(40, '\0'));
    check(!readFile(path, &f, &err), "标识不对");
    check(!readFile(tmpPath("crds_tdms_no_such_file.tdms"), &f, &err), "文件不存在");

    auto oneChannel = [](uint32_t dim, uint64_t count, uint32_t type) {
        std::string m;
        u32(m, 1);
        str(m, "/'g'/'c'");
        u32(m, 20);
        u32(m, type);
        u32(m, dim);
        u64(m, count);
        u32(m, 0);
        return m;
    };
    std::string raw;
    f64(raw, 1.0);
    writeAll(path, segment(kMeta | kNewObj | kRaw, oneChannel(1, 1ull << 60, 10), raw));
    check(!readFile(path, &f, &err), "个数超出段长度");
    writeAll(path, segment(kMeta | kNewObj | kRaw, oneChannel(2, 1, 10), raw));
    check(!readFile(path, &f, &err), "维度不为 1");
    writeAll(path, segment(kMeta | kNewObj | kRaw, oneChannel(1, 1, 0x20), raw));
    check(!readFile(path, &f, &err) && err.find("字符串") != std::string::npos, "字符串通道数据");
    writeAll(path, segment(kMeta | kNewObj | kRaw | kBigEndian, oneChannel(1, 1, 10), raw));
    check(!readFile(path, &f, &err) && err.find("大端") != std::string::npos, "大端");
    writeAll(path, segment(kRaw, "", raw));
    check(!readFile(path, &f, &err), "第一段就没有元数据");

    std::string seg = segment(kMeta | kNewObj | kRaw, oneChannel(1, 1, 10), raw);
    seg[20] = static_cast<char>(0x7F);  // 原始数据偏移改得比段长还大
    writeAll(path, seg);
    check(!readFile(path, &f, &err), "原始数据偏移越界");

    // 随机翻转字节：不崩溃、不越界（在 ASan 下跑）
    std::string good;
    {
        Writer w;
        w.open(path, &err);
        w.setFileProperty("p", std::string("abc"));
        w.write("g", "c", std::vector<double>{1, 2, 3}, &err);
        w.write("g", "c", std::vector<double>{4, 5, 6}, &err);
        w.write("g", "d", std::vector<int16_t>{7, 8}, &err);
    }
    good = readAll(path);
    std::mt19937 rng(12345);
    int readable = 0;
    for (int it = 0; it < 500; ++it) {
        std::string bad = good;
        const int flips = 1 + static_cast<int>(rng() % 4);
        for (int k = 0; k < flips; ++k)
            bad[rng() % bad.size()] = static_cast<char>(rng() & 0xFF);
        writeAll(path, bad);
        if (readFile(path, &f, &err))
            ++readable;
    }
    std::printf("    随机损坏 500 次，其中 %d 次仍可读\n", readable);
    check(true, "随机损坏不崩溃");
    std::error_code ec;
    std::filesystem::remove(path, ec);
}

void testPropertyOrderVsChannelOrder()
{
    std::printf("[属性设置顺序不影响通道数据顺序]\n");
    const std::string path = tmpPath("crds_tdms_order.tdms");
    {
        Writer w;
        std::string err;
        w.open(path, &err);
        // 先给后面的通道设属性，再按 a、b 顺序写数据（Codex #33 复现场景）
        w.setChannelProperty("g", "b", "unit", std::string("V"));
        std::vector<double> va = {1, 2};
        std::vector<double> vb = {10, 20};
        check(w.writeSegment({{"g", "a", DataType::Double, va.data(), va.size()},
                              {"g", "b", DataType::Double, vb.data(), vb.size()}},
                             &err),
              "写 a、b");
        // 跨组：先给组 h 的通道设属性，再按 g/c、h/x 顺序写，且类型不同
        w.setChannelProperty("h", "x", "note", std::string("late"));
        w.setGroupProperty("h", "kind", std::string("aux"));
        std::vector<double> vc = {100, 200, 300};
        std::vector<int16_t> vx = {-1, -2};
        check(w.writeSegment({{"g", "c", DataType::Double, vc.data(), vc.size()},
                              {"h", "x", DataType::I16, vx.data(), vx.size()}},
                             &err),
              "写 g/c、h/x");
        // 再写一段与上一段相同的索引（省略元数据），顺序也必须保持
        check(w.writeSegment({{"g", "c", DataType::Double, vc.data(), vc.size()},
                              {"h", "x", DataType::I16, vx.data(), vx.size()}},
                             &err),
              "重复写 g/c、h/x");
    }
    File f;
    std::string err;
    check(readFile(path, &f, &err), "读回");
    const Channel *a = f.channel("g", "a");
    const Channel *b = f.channel("g", "b");
    const Channel *c = f.channel("g", "c");
    const Channel *x = f.channel("h", "x");
    check(a && a->data == std::vector<double>({1, 2}), "a 读到 1 2");
    check(b && b->data == std::vector<double>({10, 20}), "b 读到 10 20");
    check(c && c->data == std::vector<double>({100, 200, 300, 100, 200, 300}), "g/c 两段数据正确");
    check(x && x->data == std::vector<double>({-1, -2, -1, -2}), "h/x 两段数据正确");
    std::string s;
    check(b && getProp(b->props, "unit", &s) && s == "V", "b 的属性仍在");
    check(x && getProp(x->props, "note", &s) && s == "late", "h/x 的属性仍在");
    const Group *h = f.group("h");
    check(h && getProp(h->props, "kind", &s) && s == "aux", "组 h 的属性仍在");
    std::error_code ec;
    std::filesystem::remove(path, ec);
}

void testManySegmentsGrowth()
{
    std::printf("[逐段读入时几何扩容]\n");
    // 直接检查预留策略：模拟 2000 段、每段 1000 点，重新分配次数应为 O(log N)
    // （修复前每段精确 reserve，每段都重新分配一次，共 2000 次）
    std::vector<double> v;
    int reallocs = 0;
    const double *prev = v.data();
    size_t prevCap = v.capacity();
    for (int seg = 0; seg < 2000; ++seg) {
        reserveForAppend(v, 1000);
        if (v.capacity() != prevCap || v.data() != prev)
            ++reallocs;
        for (int i = 0; i < 1000; ++i)
            v.push_back(static_cast<double>(i));
        prev = v.data();
        prevCap = v.capacity();
    }
    std::printf("    2000 段共重新分配 %d 次\n", reallocs);
    check(v.size() == 2000000, "共 2000000 点");
    check(reallocs <= 32, "重新分配次数为对数级（不超过 32 次）");
    std::vector<double> w;
    reserveForAppend(w, 0);
    check(w.capacity() == 0, "追加 0 个点不分配");
    reserveForAppend(w, 5);
    check(w.capacity() >= 5, "首次按需预留");

    // 端到端：写 2000 段（每段 1000 个 double，省略元数据），读回点数和首尾数值正确
    const std::string path = tmpPath("crds_tdms_many.tdms");
    {
        Writer wr;
        std::string err;
        wr.open(path, &err);
        std::vector<double> seg(1000);
        bool ok = true;
        for (int k = 0; k < 2000; ++k) {
            for (int i = 0; i < 1000; ++i)
                seg[static_cast<size_t>(i)] = k * 1000.0 + i;
            ok = ok && wr.write("g", "c", seg, &err);
        }
        check(ok, "写 2000 段");
    }
    File f;
    std::string err;
    check(readFile(path, &f, &err), "读回");
    const Channel *c = f.channel("g", "c");
    check(c && c->data.size() == 2000000, "读回 2000000 点");
    check(c && c->data.size() == 2000000 && c->data.front() == 0.0 && c->data[1234567] == 1234567.0 &&
              c->data.back() == 1999999.0,
          "数值与顺序正确");
    check(f.segments == 2000, "2000 段");
    std::error_code ec;
    std::filesystem::remove(path, ec);
}

void testChannelTypeFixed()
{
    std::printf("[通道首次写入后不能改变数据类型]\n");
    // Codex #33 复现场景：同一通道先 float 后 double，两次都返回成功。NI 规范要求首次写入后类型固定
    const std::string path = tmpPath("crds_tdms_typefix.tdms");
    {
        Writer w;
        std::string err;
        w.open(path, &err);
        check(w.write("g", "c", std::vector<float>{1, 2}, &err), "首次按 float 写 g/c");
        const uint64_t bytesBefore = w.bytesWritten();
        const uint64_t segsBefore = w.segmentCount();
        err.clear();
        check(!w.write("g", "c", std::vector<double>{3, 4}, &err), "紧接着按 double 写被拒绝");
        check(err.find("类型") != std::string::npos, "错误信息说明是类型变化");
        check(w.bytesWritten() == bytesBefore && w.segmentCount() == segsBefore, "被拒绝时没有写任何字节");

        // 隔段再出现：中间写别的通道，上一段索引里已经没有 g/c，仍要拒绝
        check(w.write("g", "d", std::vector<int16_t>{7}, &err), "写另一个通道 g/d");
        check(!w.write("g", "c", std::vector<int16_t>{5}, &err), "隔段后按 int16 写 g/c 被拒绝");
        std::vector<float> fc = {9};
        std::vector<double> dd = {8};
        check(!w.writeSegment({{"g", "c", DataType::Float, fc.data(), fc.size()},
                               {"g", "d", DataType::Double, dd.data(), dd.size()}},
                              &err),
              "多通道段里任一通道换类型，整段被拒绝");
        check(w.write("g", "c", std::vector<float>{3, 4}, &err), "按原类型 float 继续写可以");

        // 只设过属性、没写过数据的通道，首次写数据时可以选任意类型
        w.setChannelProperty("g", "e", "unit", std::string("V"));
        check(w.writeProperties(&err), "只写 g/e 的属性");
        check(w.write("g", "e", std::vector<double>{0.5}, &err), "g/e 首次写数据按 double");

        // 0 个点的通道也会在索引里声明类型，之后同样不能换
        std::vector<double> none;
        check(w.writeSegment({{"g", "z", DataType::Double, none.data(), 0}}, &err), "g/z 写 0 个 double");
        check(!w.write("g", "z", std::vector<float>{1}, &err), "g/z 之后换 float 被拒绝");
    }
    File f;
    std::string err;
    check(readFile(path, &f, &err), "读回");
    const Channel *c = f.channel("g", "c");
    check(c && c->type == DataType::Float && c->data == std::vector<double>({1, 2, 3, 4}),
          "g/c 只有 float 数据 1 2 3 4");
    const Channel *d = f.channel("g", "d");
    check(d && d->type == DataType::I16 && d->data == std::vector<double>({7}), "g/d 为 int16 数据 7");
    const Channel *e = f.channel("g", "e");
    check(e && e->type == DataType::Double && e->data == std::vector<double>({0.5}), "g/e 为 double 数据 0.5");

    // 重新 open 后是新文件，类型记录清空
    {
        Writer w;
        std::string err2;
        w.open(path, &err2);
        check(w.write("g", "c", std::vector<float>{1}, &err2), "第一个文件 float");
        w.open(path, &err2);
        check(w.write("g", "c", std::vector<double>{1}, &err2), "重新打开后可按 double 写");
    }
    std::error_code ec;
    std::filesystem::remove(path, ec);
}

void testWriterErrors()
{
    std::printf("[写入器参数检查]\n");
    Writer w;
    std::string err;
    check(!w.write("g", "c", std::vector<double>{1}, &err), "未打开时写入失败");
    const std::string path = tmpPath("crds_tdms_werr.tdms");
    w.open(path, &err);
    std::vector<double> v = {1};
    check(!w.writeSegment({{"g", "c", DataType::String, v.data(), 1}}, &err), "字符串通道被拒绝");
    check(!w.writeSegment({{"g", "c", DataType::Double, nullptr, 1}}, &err), "空指针被拒绝");
    check(!w.writeSegment({{"g", "c", DataType::Double, v.data(), 1}, {"g", "c", DataType::Double, v.data(), 1}},
                          &err),
          "同一段通道重复被拒绝");
    check(!w.writeSegment({}, &err), "空段被拒绝");
    check(w.writeSegment({{"g", "c", DataType::Double, v.data(), 0}}, &err), "0 个点的通道可以写");
    w.close();
    File f;
    check(readFile(path, &f, &err) && f.channel("g", "c") && f.channel("g", "c")->data.empty(), "0 个点读回为空");
    check(!w.open("/nonexistent_dir_crds/x.tdms", &err), "目录不存在时打开失败");
    std::error_code ec;
    std::filesystem::remove(path, ec);
}

} // namespace

int main()
{
    testGoldenBytes();
    testRoundTrip();
    testPropertiesOnlyThenRaw();
    testPropertyOrderVsChannelOrder();
    testWaveformAndEscaping();
    testTimestamp();
    testReaderInterleaved();
    testReaderIncremental();
    testTruncated();
    testCorrupt();
    testManySegmentsGrowth();
    testChannelTypeFixed();
    testWriterErrors();
    std::printf("%d 项检查，%d 项失败\n", g_checks, g_failed);
    return g_failed == 0 ? 0 : 1;
}
