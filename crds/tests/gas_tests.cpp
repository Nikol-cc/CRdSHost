// 气体标定库（S2.5b-1）：JSON 解析 / 序列化、标定库读写与校验、线强温度修正、谱线参数、端到端浓度
#include "algo/GasLibrary.h"
#include "algo/Json.h"
#include "algo/Voigt.h"

#include <clocale>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

#ifndef CRDS_GAS_EXAMPLE
#error "需要定义 CRDS_GAS_EXAMPLE（示例标定库文件路径）"
#endif

using namespace crds;

namespace {

int g_checks = 0;
int g_failed = 0;

void check(bool cond, const char *what, int line)
{
    ++g_checks;
    if (!cond) {
        ++g_failed;
        std::printf("  失败（第 %d 行）：%s\n", line, what);
    }
}
#define CHECK(c) check((c), #c, __LINE__)

bool nearRel(double a, double b, double rel)
{
    return std::fabs(a - b) <= rel * std::fabs(b);
}

bool contains(const std::string &s, const std::string &part)
{
    return s.find(part) != std::string::npos;
}

// 确定性高斯噪声（与 voigt_tests 相同的 LCG + Box–Muller）
class Noise {
public:
    explicit Noise(uint64_t seed) : m_s(seed) {}
    double uniform()
    {
        m_s = m_s * 6364136223846793005ULL + 1442695040888963407ULL;
        return (static_cast<double>(m_s >> 11) + 0.5) / 9007199254740992.0;
    }
    double gauss()
    {
        const double u1 = uniform(), u2 = uniform();
        return std::sqrt(-2.0 * std::log(u1)) * std::cos(6.283185307179586 * u2);
    }

private:
    uint64_t m_s;
};

// 解析失败时返回错误信息（成功返回空串）
std::string parseErr(const std::string &text)
{
    json::Value v;
    std::string err;
    if (json::parse(text, &v, &err))
        return std::string();
    return err.empty() ? std::string("（空错误信息）") : err;
}

void testJsonValid()
{
    std::printf("JSON：合法文档\n");
    json::Value v;
    std::string err = "x";
    CHECK(json::parse(" { \"a\" : [1, -2.5e3, 0, -0, 1E-2, true, false, null], \"b\": {\"c\": \"d\"}, \"e\": [] } ", &v,
                      &err));
    CHECK(err.empty());
    CHECK(v.isObject() && v.size() == 3u);
    const json::Value *a = v.find("a");
    CHECK(a && a->isArray() && a->items().size() == 8u);
    if (a && a->items().size() == 8u) {
        CHECK(a->items()[0].asNumber() == 1.0);
        CHECK(a->items()[1].asNumber() == -2500.0);
        CHECK(a->items()[2].asNumber() == 0.0);
        CHECK(a->items()[3].asNumber() == 0.0 && std::signbit(a->items()[3].asNumber()));
        CHECK(a->items()[4].asNumber() == 0.01);
        CHECK(a->items()[5].isBool() && a->items()[5].asBool());
        CHECK(a->items()[6].isBool() && !a->items()[6].asBool());
        CHECK(a->items()[7].isNull());
    }
    CHECK(v.find("b") && v.find("b")->find("c") && v.find("b")->find("c")->asString() == "d");
    CHECK(v.find("e") && v.find("e")->isArray() && v.find("e")->items().empty());
    CHECK(v.find("zz") == nullptr);
    // 成员保持文件中的顺序
    CHECK(v.members()[0].first == "a" && v.members()[1].first == "b" && v.members()[2].first == "e");

    // 转义与 Unicode
    CHECK(json::parse("\"a\\\"b\\\\c\\/d\\b\\f\\n\\r\\t\"", &v, &err));
    CHECK(v.asString() == std::string("a\"b\\c/d\b\f\n\r\t"));
    CHECK(json::parse("\"\\u4e2d\\u6587\"", &v, &err));
    CHECK(v.asString() == "中文");
    CHECK(json::parse("\"\\ud83d\\ude00\"", &v, &err));  // 代理对 → U+1F600
    CHECK(v.asString() == "\xF0\x9F\x98\x80");
    CHECK(json::parse("\"\\u00e9\\u0041\"", &v, &err));
    CHECK(v.asString() == "\xC3\xA9" "A");
    CHECK(json::parse("\"温度 cm⁻¹ γ\"", &v, &err));  // 原样 UTF-8
    CHECK(v.asString() == "温度 cm⁻¹ γ");
    CHECK(json::parse("\"\\u0000\"", &v, &err));
    CHECK(v.asString().size() == 1u && v.asString()[0] == '\0');

    // 数字：极值、下溢
    CHECK(json::parse("1.7976931348623157e308", &v, &err) && v.asNumber() == 1.7976931348623157e308);
    CHECK(json::parse("1e-400", &v, &err) && v.asNumber() == 0.0);
    CHECK(json::parse("-1e-400", &v, &err) && v.asNumber() == 0.0);
    CHECK(json::parse("0.000000000000000000000000000000000000000000000000000000000000000000000000000000000000000"
                      "000000000000000000000000000000000000000000000000000000000000000000000000000000000000000"
                      "000000000000000000000000000000000000000000000000000000000000000000000000000000000000000"
                      "000000000000000000000000000000000000000000000000000000000000000000000000000000000000000001",
                      &v, &err)
          && v.asNumber() == 0.0);
    CHECK(json::parse("1.5e-21", &v, &err) && v.asNumber() == 1.5e-21);

    // BOM 跳过
    CHECK(json::parse("\xEF\xBB\xBF{\"k\": 1}", &v, &err) && v.find("k"));
}

void testJsonInvalid()
{
    std::printf("JSON：非法输入报错（带行列号）\n");
    struct Bad {
        const char *text;
        const char *part;  // 错误信息应包含
    } bads[] = {
        {"", "意外的文件结尾"},
        {"   ", "意外的文件结尾"},
        {"{\"a\": 1,}", "多了逗号"},
        {"[1, 2,]", "多了逗号"},
        {"{\"a\": 1", "缺少 }"},
        {"[1, 2", "缺少 ]"},
        {"{\"a\" 1}", "缺少冒号"},
        {"{a: 1}", "键必须是字符串"},
        {"{\"a\": 1 \"b\": 2}", "缺少逗号"},
        {"[1 2]", "缺少逗号"},
        {"\"abc", "未闭合"},
        {"\"a\\x\"", "无效的转义符"},
        {"\"\\u12G4\"", "十六进制"},
        {"\"\\ud83d\"", "缺少低位代理"},
        {"\"\\ud83d\\u0041\"", "缺少低位代理"},
        {"\"\\ude00\"", "孤立的低位代理"},
        {"\"a\nb\"", "控制字符"},
        {"\"\xC3\x28\"", "UTF-8"},           // 续字节错误
        {"\"\xC0\xAF\"", "UTF-8"},           // 超长编码
        {"\"\xED\xA0\x80\"", "UTF-8"},       // UTF-8 编码的代理区
        {"\"\xF4\x90\x80\x80\"", "UTF-8"},   // 超出 U+10FFFF
        {"\"\xE4\xB8\"", "UTF-8"},           // 截断
        {"01", "前导零"},
        {"-", "数字格式错误"},
        {"+1", "无法识别"},
        {"1.", "小数点后面缺少数字"},
        {".5", "无法识别"},
        {"1e", "指数部分缺少数字"},
        {"1e+", "指数部分缺少数字"},
        {"1e400", "超出范围"},
        {"-1e400", "超出范围"},
        {"NaN", "无法识别"},
        {"Infinity", "无法识别"},
        {"tru", "无法识别"},
        {"nul", "无法识别"},
        {"{\"a\": 1, \"a\": 2}", "重复"},
        {"{} {}", "多余内容"},
        {"1 2", "多余内容"},
    };
    for (const auto &b : bads) {
        const std::string e = parseErr(b.text);
        const bool ok = !e.empty() && contains(e, b.part) && contains(e, "行") && contains(e, "列");
        if (!ok)
            std::printf("  输入 [%s]：错误信息 [%s]，期望包含 [%s]\n", b.text, e.c_str(), b.part);
        CHECK(ok);
    }
    // 行列号：第 3 行，列按 UTF-8 字符计
    {
        const std::string e = parseErr("{\n  \"名称\": 1,\n  \"x\": tru\n}");
        CHECK(contains(e, "第 3 行第 8 列"));
        const std::string e2 = parseErr("{\"温度\": 1, \"温度\": 2}");
        CHECK(contains(e2, "第 1 行第 11 列"));  // 指向重复的键
        CHECK(contains(e2, "温度"));
    }
    // 嵌套深度
    {
        std::string deep(static_cast<size_t>(json::kMaxDepth), '[');
        deep += std::string(static_cast<size_t>(json::kMaxDepth), ']');
        CHECK(parseErr(deep).empty());
        std::string tooDeep(static_cast<size_t>(json::kMaxDepth) + 1, '[');
        tooDeep += std::string(static_cast<size_t>(json::kMaxDepth) + 1, ']');
        CHECK(contains(parseErr(tooDeep), "嵌套层数"));
        // 很深的输入不会栈溢出
        CHECK(contains(parseErr(std::string(100000, '[')), "嵌套层数"));
    }
    // out 为空指针、err 为空指针不崩溃
    CHECK(json::parse("[1]", nullptr, nullptr));
    CHECK(!json::parse("[1,", nullptr, nullptr));
}

void testJsonSerialize()
{
    std::printf("JSON：序列化与往返\n");
    CHECK(json::formatNumber(296.0) == "296");
    CHECK(json::formatNumber(0.1) == "0.1");
    CHECK(json::formatNumber(1.5e-21) == "1.5e-21");
    CHECK(json::formatNumber(-0.008) == "-0.008");
    CHECK(json::formatNumber(std::nan("")) == "null");
    // 任意 double 往返
    Noise rng(7);
    bool allRound = true;
    for (int i = 0; i < 2000; ++i) {
        const double d = (rng.uniform() - 0.5) * std::pow(10.0, std::floor(rng.uniform() * 80.0 - 40.0));
        json::Value v;
        if (!json::parse(json::formatNumber(d), &v, nullptr) || v.asNumber() != d)
            allRound = false;
    }
    CHECK(allRound);

    json::Value o = json::Value::object();
    o.set("名称", json::Value::string("引号\" 反斜杠\\ 换行\n 制表\t 控制\x01"));
    json::Value arr = json::Value::array();
    arr.push(json::Value::number(1.0));
    arr.push(json::Value::number(2.5));
    o.set("数组", std::move(arr));
    json::Value nested = json::Value::array();
    nested.push(json::Value::object());
    nested.push(json::Value::array());
    nested.push(json::Value::null());
    o.set("嵌套", std::move(nested));
    o.set("b", json::Value::boolean(false));
    // set 已有键：替换值，位置不变
    o.set("名称", json::Value::string("引号\" 反斜杠\\ 换行\n 制表\t 控制\x01 中文"));
    CHECK(o.members()[0].first == "名称");
    for (int indent : {0, 2, 4}) {
        const std::string text = json::serialize(o, indent);
        json::Value back;
        std::string err;
        CHECK(json::parse(text, &back, &err));
        CHECK(back == o);
    }
    const std::string pretty = json::serialize(o, 2);
    CHECK(contains(pretty, "\"数组\": [1, 2.5]"));  // 标量数组写在一行
    CHECK(contains(pretty, "\\u0001"));
    CHECK(json::serialize(json::Value::number(std::nan("")), 0) == "null");
    CHECK(json::Value::number(1.0) != json::Value::string("1"));
}

void testJsonLocale()
{
    std::printf("JSON：数字读写与区域设置无关\n");
    const char *names[] = {"de_DE.UTF-8", "de_DE.utf8", "de_DE", "de-DE", "German_Germany.1252", "fr_FR.UTF-8"};
    const char *got = nullptr;
    for (const char *n : names) {
        if (std::setlocale(LC_ALL, n)) {
            got = n;
            break;
        }
    }
    if (!got) {
        std::printf("  本机没有逗号作小数点的区域设置，跳过\n");
        return;
    }
    std::printf("  区域设置 %s\n", got);
    json::Value v;
    CHECK(json::parse("[1.5, 2.25e-3]", &v, nullptr));
    CHECK(v.items().size() == 2u && v.items()[0].asNumber() == 1.5 && v.items()[1].asNumber() == 2.25e-3);
    CHECK(json::formatNumber(1.5) == "1.5");
    // 标定库的错误信息里的数字也不受影响
    gas::Partition q;
    q.kind = gas::Partition::Kind::Table;
    q.points = {{200.0, 100.0}, {300.0, 200.0}};
    std::string err;
    CHECK(gas::partitionRatio(q, 350.5, &err) == 0.0);
    CHECK(contains(err, "350.5"));
    std::setlocale(LC_ALL, "C");
}

gas::Library sampleLibrary()
{
    gas::Library lib;
    lib.note = "测试";
    gas::Species a;
    a.name = "A";
    a.massAmu = 16.0313;
    a.partition.kind = gas::Partition::Kind::PowerLaw;
    a.partition.exponent = 1.5;
    gas::Line l;
    l.id = "L1";
    l.center = 6000.0;
    l.strength296 = 1e-21;
    l.lowerEnergy = 100.0;
    l.gammaAir = 0.06;
    l.nAir = 0.75;
    l.gammaSelf = 0.08;
    l.nSelf = 0.7;
    l.shiftAir = -0.008;
    a.lines.push_back(l);
    gas::Species b;
    b.name = "B";
    b.massAmu = 44.0;
    b.partition.kind = gas::Partition::Kind::Table;
    b.partition.points = {{200.0, 100.0}, {300.0, 200.0}, {400.0, 320.0}};
    gas::Line lb;
    lb.id = "R1";
    lb.center = 3000.0;
    lb.strength296 = 2e-20;
    lb.lowerEnergy = 500.0;
    lb.gammaAir = 0.07;
    lb.nAir = 0.7;
    lb.gammaSelf = 0.07;
    lb.nSelf = 0.7;
    lb.note = "备注 \"引号\"";
    b.lines.push_back(lb);
    lib.species = {a, b};
    return lib;
}

void testLibraryParse()
{
    std::printf("标定库：示例文件、往返、文件读写\n");
    gas::Library lib;
    std::string err;
    std::vector<std::string> warn;
    CHECK(gas::loadLibrary(CRDS_GAS_EXAMPLE, &lib, &err, &warn));
    if (!err.empty())
        std::printf("  %s\n", err.c_str());
    CHECK(warn.empty());
    CHECK(lib.species.size() == 2u);
    const gas::Species *a = lib.find("EXAMPLE-A");
    CHECK(a && a->lines.size() == 2u && a->partition.kind == gas::Partition::Kind::PowerLaw);
    if (a && a->lines.size() == 2u) {
        const gas::Line *l2 = a->line("L2");
        CHECK(l2 != nullptr);
        // L2 没写 gamma_self / n_self / shift_air：取空气展宽的值、频移 0
        CHECK(l2 && l2->gammaSelf == 0.065 && l2->nSelf == 0.7 && l2->shiftAir == 0.0);
        CHECK(a->line("L1") && a->line("L1")->shiftAir == -0.008);
        CHECK(a->line("nope") == nullptr);
    }
    const gas::Species *b = lib.find("EXAMPLE-B");
    CHECK(b && b->partition.kind == gas::Partition::Kind::Table && b->partition.points.size() == 5u);
    CHECK(lib.find("CH4") == nullptr);

    // 往返：toJson → parseLibrary 完全一致
    {
        gas::Library back;
        CHECK(gas::parseLibrary(gas::toJson(lib), &back, &err));
        CHECK(back == lib);
        const gas::Library s = sampleLibrary();
        CHECK(gas::parseLibrary(gas::toJson(s), &back, &err));
        CHECK(back == s);
        gas::Library changed = s;
        changed.species[1].lines[0].lowerEnergy = 500.0000000001;
        CHECK(changed != s);
    }

    // 文件读写：中文路径、BOM、覆盖写
    namespace fs = std::filesystem;
    const fs::path dir = fs::temp_directory_path() / fs::u8path("crds_标定库_测试");
    std::error_code ec;
    fs::create_directories(dir, ec);
    const fs::path file = dir / fs::u8path("气体库.json");
    const std::string path = file.u8string();
    {
        const gas::Library s = sampleLibrary();
        CHECK(gas::saveLibrary(path, s, &err));
        gas::Library back;
        CHECK(gas::loadLibrary(path, &back, &err));
        CHECK(back == s);
        // 覆盖写：内容更短也不残留旧内容
        gas::Library small = s;
        small.species.resize(1);
        CHECK(gas::saveLibrary(path, small, &err));
        CHECK(gas::loadLibrary(path, &back, &err));
        CHECK(back == small);
    }
    {
        std::ofstream out(file, std::ios::binary | std::ios::trunc);
        const std::string text = "\xEF\xBB\xBF" + gas::toJson(sampleLibrary());
        out.write(text.data(), static_cast<std::streamsize>(text.size()));
    }
    {
        gas::Library back;
        CHECK(gas::loadLibrary(path, &back, &err));
        CHECK(back == sampleLibrary());
    }
    // 读不存在的文件
    {
        gas::Library back;
        CHECK(!gas::loadLibrary((dir / fs::u8path("不存在.json")).u8string(), &back, &err));
        CHECK(contains(err, "无法打开"));
    }
    // 文件内容错误：信息带文件名和行列号
    {
        std::ofstream out(file, std::ios::binary | std::ios::trunc);
        out << "{\n  \"version\": 1,\n  \"species\": [,]\n}";
        out.close();
        gas::Library back;
        CHECK(!gas::loadLibrary(path, &back, &err));
        CHECK(contains(err, "气体库.json") && contains(err, "第 3 行"));
    }
    // 序列化后超过读取上限（16 MiB）：返回错误，原文件不被覆盖（PR #39 审查 P2）
    {
        const gas::Library s = sampleLibrary();
        CHECK(gas::saveLibrary(path, s, &err));
        gas::Library big = s;
        gas::Line tmpl = big.species[0].lines[0];
        tmpl.note = std::string(400, 'x');
        big.species[0].lines.reserve(50000);
        for (int i = 0; i < 50000; ++i) {
            tmpl.id = "N" + std::to_string(i);
            big.species[0].lines.push_back(tmpl);
        }
        CHECK(gas::toJson(big).size() > 16u * 1024u * 1024u);
        CHECK(!gas::saveLibrary(path, big, &err));
        CHECK(contains(err, "16 MiB") && contains(err, "未保存"));
        gas::Library back;
        CHECK(gas::loadLibrary(path, &back, &err));
        CHECK(back == s);
    }
    // 无效的库不保存
    {
        gas::Library bad = sampleLibrary();
        bad.species[0].massAmu = 0.0;
        CHECK(!gas::saveLibrary(path, bad, &err));
        CHECK(contains(err, "未保存") && contains(err, "mass_amu"));
    }
    fs::remove_all(dir, ec);
}

// 把 sampleLibrary 的 JSON 文本中某段替换后解析，返回错误信息
std::string libErr(const std::string &from, const std::string &to, std::vector<std::string> *warn = nullptr)
{
    std::string text = gas::toJson(sampleLibrary());
    const size_t pos = text.find(from);
    if (pos == std::string::npos)
        return "（测试数据里找不到 " + from + "）";
    text.replace(pos, from.size(), to);
    gas::Library lib;
    std::string err;
    if (gas::parseLibrary(text, &lib, &err, warn))
        return std::string();
    return err.empty() ? std::string("（空错误信息）") : err;
}

void testLibraryValidation()
{
    std::printf("标定库：校验与错误位置\n");
    struct Case {
        const char *from, *to;
        const char *part1, *part2;
    } cases[] = {
        {"\"version\": 1", "\"version\": 2", "不支持的版本 2", ""},
        {"\"version\": 1,", "", "缺少字段 version", ""},
        {"\"format\": \"crds-gas-library\"", "\"format\": \"other\"", "format 必须是", ""},
        {"\"mass_amu\": 16.0313", "\"mass_amu\": -1", "气体 \"A\"（第 1 种）", "mass_amu"},
        {"\"mass_amu\": 16.0313", "\"mass_amu\": \"16\"", "气体 \"A\"", "必须是数字，实际是字符串"},
        {"\"name\": \"B\"", "\"name\": \"A\"", "第 2 种", "重复"},
        {"\"name\": \"B\"", "\"name\": \"\"", "第 2 种", "name 不能为空"},
        {"\"strength_296\": 2e-20", "\"strength_296\": 0", "谱线 \"R1\"（第 1 条）", "strength_296"},
        {"\"center_cm\": 6000", "\"center_cm\": -6000", "谱线 \"L1\"", "center_cm"},
        {"\"lower_energy_cm\": 100", "\"lower_energy_cm\": -1", "谱线 \"L1\"", "lower_energy_cm"},
        {"\"gamma_air\": 0.06", "\"gamma_air\": -0.06", "谱线 \"L1\"", "gamma_air"},
        {"\"n_air\": 0.75", "\"n_air\": 9", "谱线 \"L1\"", "n_air"},
        {"\"shift_air\": -0.008", "\"shift_air\": 3", "谱线 \"L1\"", "shift_air"},
        {"\"gamma_air\": 0.06,", "", "谱线 \"L1\"", "缺少字段 gamma_air"},
        {"\"id\": \"L1\"", "\"id\": 5", "谱线（第 1 条）", "id 必须是字符串"},
        {"\"exponent\": 1.5", "\"exponent\": -1", "气体 \"A\"", "exponent"},
        {"\"type\": \"power\"", "\"type\": \"tips\"", "partition", "power"},
        {"[400, 320]", "[250, 320]", "第 3 项", "严格递增"},
        {"[200, 100]", "[297, 100]", "气体 \"B\"", "296 K"},
        {"[300, 200]", "[300, -200]", "第 2 项", "Q 必须大于 0"},
        {"[200, 100]", "[200]", "第 1 项", "[温度, Q]"},
        {"\"species\": [", "\"species\": 1, \"x\": [", "species 必须是数组", ""},
    };
    for (const auto &c : cases) {
        const std::string e = libErr(c.from, c.to);
        const bool ok = !e.empty() && contains(e, c.part1) && contains(e, c.part2);
        if (!ok)
            std::printf("  替换 [%s]→[%s]：错误信息 [%s]\n", c.from, c.to, e.c_str());
        CHECK(ok);
    }
    // 谱线编号重复
    {
        gas::Library lib = sampleLibrary();
        lib.species[0].lines.push_back(lib.species[0].lines[0]);
        std::string err;
        CHECK(!gas::validateLibrary(lib, &err));
        CHECK(contains(err, "第 2 条") && contains(err, "重复"));
        lib.species[0].lines[1].id = "L2";
        CHECK(gas::validateLibrary(lib, &err));
        // 不同气体里的谱线可以同名
        lib.species[1].lines[0].id = "L1";
        CHECK(gas::validateLibrary(lib, &err));
    }
    // 空库、没有谱线
    {
        gas::Library lib;
        std::string err;
        CHECK(!gas::validateLibrary(lib, &err) && contains(err, "没有任何气体"));
        lib = sampleLibrary();
        lib.species[1].lines.clear();
        CHECK(!gas::validateLibrary(lib, &err) && contains(err, "没有任何谱线"));
        lib = sampleLibrary();
        lib.species[0].lines[0].strength296 = std::nan("");
        CHECK(!gas::validateLibrary(lib, &err) && contains(err, "strength_296"));
    }
    // 未知字段：给警告，不报错
    {
        std::vector<std::string> warn;
        CHECK(libErr("\"mass_amu\": 16.0313", "\"mass_amu\": 16.0313, \"color\": \"red\"", &warn).empty());
        CHECK(warn.size() == 1u && contains(warn[0], "气体 \"A\"") && contains(warn[0], "color"));
        warn.clear();
        CHECK(libErr("\"id\": \"R1\"", "\"id\": \"R1\", \"broadener\": \"N2\"", &warn).empty());
        CHECK(warn.size() == 1u && contains(warn[0], "谱线 \"R1\"") && contains(warn[0], "broadener"));
    }
    // JSON 本身错误
    {
        gas::Library lib;
        std::string err;
        CHECK(!gas::parseLibrary("[1, 2]", &lib, &err) && contains(err, "顶层必须是对象"));
        CHECK(!gas::parseLibrary("{", &lib, &err) && contains(err, "JSON 格式错误"));
    }
}

// 独立按公式计算的参考线强（直接用 exp，不用 expm1）
double refStrength(double s0, double e, double nu, double t, double qRatio)
{
    const double c2 = 1.438776877;
    return s0 * qRatio * std::exp(-c2 * e / t) / std::exp(-c2 * e / 296.0) * (1.0 - std::exp(-c2 * nu / t))
        / (1.0 - std::exp(-c2 * nu / 296.0));
}

void testLineStrength()
{
    std::printf("线强温度修正\n");
    const gas::Library lib = sampleLibrary();
    const gas::Species &a = lib.species[0];
    const gas::Species &b = lib.species[1];
    std::string err;
    // 参考温度下等于库里的值
    CHECK(nearRel(gas::lineStrengthAt(a, a.lines[0], 296.0, &err), 1e-21, 1e-14));
    CHECK(nearRel(gas::lineStrengthAt(b, b.lines[0], 296.0, &err), 2e-20, 1e-14));
    // 与 Python 按同一公式算出的值对照
    CHECK(nearRel(gas::lineStrengthAt(a, a.lines[0], 320.0, &err), 9.226670670124368e-22, 1e-12));
    CHECK(nearRel(gas::lineStrengthAt(b, b.lines[0], 350.0, &err), 2.1936066783193715e-20, 1e-12));
    {
        gas::Species lin = a;
        lin.partition.exponent = 1.0;
        lin.lines[0].center = 1500.0;
        lin.lines[0].lowerEnergy = 1000.0;
        CHECK(nearRel(gas::lineStrengthAt(lin, lin.lines[0], 250.0, &err), 4.843378039287312e-22, 1e-12));
    }
    // 与独立公式对照：温度扫描、两种配分函数
    bool allNear = true;
    for (int t = 200; t <= 400; t += 7) {
        const double T = t;
        const double qa = std::pow(296.0 / T, 1.5);
        const double sa = gas::lineStrengthAt(a, a.lines[0], T, &err);
        allNear = allNear && nearRel(sa, refStrength(1e-21, 100.0, 6000.0, T, qa), 1e-12);
        // 表格线性插值：Q(296) = 196
        const double qT = T <= 300.0 ? 100.0 + (T - 200.0) : 200.0 + 1.2 * (T - 300.0);
        const double sb = gas::lineStrengthAt(b, b.lines[0], T, &err);
        allNear = allNear && nearRel(sb, refStrength(2e-20, 500.0, 3000.0, T, 196.0 / qT), 1e-12);
    }
    CHECK(allNear);
    // 低态能量高的线温度升高时变强，低态能量低的线变弱（物理趋势）
    {
        gas::Species hot = a;
        hot.lines[0].lowerEnergy = 2000.0;
        CHECK(gas::lineStrengthAt(hot, hot.lines[0], 320.0) > hot.lines[0].strength296);
        gas::Species cold = a;
        cold.lines[0].lowerEnergy = 0.0;
        CHECK(gas::lineStrengthAt(cold, cold.lines[0], 320.0) < cold.lines[0].strength296);
    }
    // 配分函数比值
    CHECK(nearRel(gas::partitionRatio(a.partition, 148.0), std::pow(2.0, 1.5), 1e-14));
    CHECK(nearRel(gas::partitionRatio(b.partition, 296.0), 1.0, 1e-15));
    CHECK(nearRel(gas::partitionRatio(b.partition, 400.0), 196.0 / 320.0, 1e-14));
    CHECK(nearRel(gas::partitionRatio(b.partition, 200.0), 196.0 / 100.0, 1e-14));
    // 超出表范围、非法温度
    CHECK(gas::partitionRatio(b.partition, 401.0, &err) == 0.0 && contains(err, "超出配分函数表范围"));
    CHECK(gas::lineStrengthAt(b, b.lines[0], 150.0, &err) == 0.0 && contains(err, "超出"));
    CHECK(gas::lineStrengthAt(a, a.lines[0], 0.0, &err) == 0.0 && !err.empty());
    CHECK(gas::lineStrengthAt(a, a.lines[0], std::nan(""), &err) == 0.0);
    CHECK(gas::lineStrengthAt(a, a.lines[0], -5.0) == 0.0);
}

void testLineParams()
{
    std::printf("谱线参数：频移、多普勒、洛伦兹（含自展宽）\n");
    const gas::Library lib = sampleLibrary();
    const gas::Species &a = lib.species[0];
    const gas::Line &l = a.lines[0];
    gas::Conditions c;
    c.temperature_K = 310.0;
    c.pressure_Pa = 0.5 * 101325.0;
    gas::LineParams p = gas::lineParamsAt(a, l, c);
    CHECK(p.ok);
    CHECK(p.why.empty());
    CHECK(nearRel(p.center, 6000.0 - 0.008 * 0.5, 1e-15));
    CHECK(nearRel(p.gammaD, voigt::dopplerHwhm(p.center, 310.0, 16.0313), 1e-15));
    CHECK(nearRel(p.gammaL, 0.06 * 0.5 * std::pow(296.0 / 310.0, 0.75), 1e-13));
    CHECK(nearRel(p.strength, gas::lineStrengthAt(a, l, 310.0), 1e-15));
    // 自身摩尔分数加权：x = 0.2
    c.selfFraction = 0.2;
    p = gas::lineParamsAt(a, l, c);
    CHECK(p.ok);
    CHECK(nearRel(p.gammaL, 0.5 * (0.8 * 0.06 * std::pow(296.0 / 310.0, 0.75) + 0.2 * 0.08 * std::pow(296.0 / 310.0, 0.7)),
                  1e-13));
    // 纯自身气体
    c.selfFraction = 1.0;
    p = gas::lineParamsAt(a, l, c);
    CHECK(p.ok && nearRel(p.gammaL, 0.5 * 0.08 * std::pow(296.0 / 310.0, 0.7), 1e-13));
    // 非法条件
    gas::Conditions bad;
    bad.temperature_K = 0.0;
    CHECK(!gas::lineParamsAt(a, l, bad).ok && contains(gas::lineParamsAt(a, l, bad).why, "温度"));
    bad = gas::Conditions();
    bad.pressure_Pa = -1.0;
    CHECK(!gas::lineParamsAt(a, l, bad).ok && contains(gas::lineParamsAt(a, l, bad).why, "压力"));
    bad = gas::Conditions();
    bad.selfFraction = 1.5;
    CHECK(!gas::lineParamsAt(a, l, bad).ok && contains(gas::lineParamsAt(a, l, bad).why, "摩尔分数"));
    bad.selfFraction = std::nan("");
    CHECK(!gas::lineParamsAt(a, l, bad).ok);
    // 表格配分函数超出范围
    bad = gas::Conditions();
    bad.temperature_K = 500.0;
    const gas::Species &b = lib.species[1];
    CHECK(!gas::lineParamsAt(b, b.lines[0], bad).ok && contains(gas::lineParamsAt(b, b.lines[0], bad).why, "超出"));
    // 浓度：面积非法、条件非法
    std::string err;
    CHECK(gas::concentrationPpm(a, l, std::nan(""), gas::Conditions(), &err) == 0.0 && contains(err, "积分面积"));
    CHECK(gas::concentrationPpm(b, b.lines[0], 1e-9, bad, &err) == 0.0 && contains(err, "超出"));
}

void testEndToEnd()
{
    std::printf("端到端：标定库 → 310 K、0.5 atm 合成吸收谱 → 拟合 → 浓度\n");
    gas::Library lib;
    std::string err;
    CHECK(gas::loadLibrary(CRDS_GAS_EXAMPLE, &lib, &err));
    const gas::Species *sp = lib.find("EXAMPLE-A");
    CHECK(sp != nullptr);
    if (!sp)
        return;
    const gas::Line *ln = sp->line("L1");
    CHECK(ln != nullptr);
    if (!ln)
        return;
    gas::Conditions c;
    c.temperature_K = 310.0;
    c.pressure_Pa = 0.5 * 101325.0;
    const gas::LineParams lp = gas::lineParamsAt(*sp, *ln, c);
    CHECK(lp.ok);
    const double ppm = 2.0;
    const double area = voigt::areaFromConcentrationPpm(ppm, lp.strength, c.temperature_K, c.pressure_Pa);
    const double peak = area * voigt::profile(lp.center, lp.center, lp.gammaD, lp.gammaL);
    std::printf("  S(310 K)=%.4e（S296=%.4e），ν0=%.4f，γD=%.5f，γL=%.5f，峰值 α=%.3e cm⁻¹\n", lp.strength,
                ln->strength296, lp.center, lp.gammaD, lp.gammaL, peak);

    // 400 点，线性基线，噪声为峰值的 0.5%
    Noise rng(2026);
    std::vector<double> nu, y;
    for (int i = 0; i < 400; ++i) {
        const double v = lp.center - 0.3 + 0.6 * i / 399;
        nu.push_back(v);
        y.push_back(area * voigt::profile(v, lp.center, lp.gammaD, lp.gammaL) + 2e-9 + 1e-9 * (v - lp.center)
                    + 0.005 * peak * rng.gauss());
    }
    voigt::VoigtFitOptions o;
    o.fixGammaD = true;
    o.gammaD = lp.gammaD;
    const voigt::VoigtFitResult r = voigt::fitVoigt(nu.data(), y.data(), static_cast<int>(nu.size()), o);
    CHECK(r.ok);
    const double got = gas::concentrationPpm(*sp, *ln, r.area, c, &err);
    // 不做温度修正（直接用 S296）的结果，用来证明修正生效
    const double naive = voigt::concentrationPpmFromArea(r.area, ln->strength296, c.temperature_K, c.pressure_Pa);
    std::printf("  拟合 γL=%.5f，浓度 %.4f ppm（真值 %.1f）；不做线强温度修正时 %.4f ppm\n", r.gammaL, got, ppm,
                naive);
    CHECK(err.empty());
    CHECK(std::fabs(got - ppm) < 0.01 * ppm);
    CHECK(std::fabs(naive - ppm) > 0.03 * ppm);
    CHECK(std::fabs(r.center - lp.center) < 2e-4);
    CHECK(nearRel(r.gammaL, lp.gammaL, 0.05));
}

} // namespace

int main()
{
    testJsonValid();
    testJsonInvalid();
    testJsonSerialize();
    testJsonLocale();
    testLibraryParse();
    testLibraryValidation();
    testLineStrength();
    testLineParams();
    testEndToEnd();
    std::printf("%d 项检查，%d 项失败\n", g_checks, g_failed);
    return g_failed == 0 ? 0 : 1;
}
