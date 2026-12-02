// TDMS 读写器的 UTF-8 路径测试（#50）：中文目录 + 中文文件名的新建、写入、读取、磁盘文件名核对，
// 以及离线批量分析按中文路径导入 TDMS。
// Windows 上窄字符 fstream 按系统代码页（GBK 等）解释路径，修复前这里会打不开或建出乱码文件名；
// Linux 的窄字符路径本来就是 UTF-8，这些用例在 Linux 上修复前后都通过，回归价值在 Windows CI。
#include "engine/BatchAnalysis.h"
#include "engine/Tdms.h"

#include <cmath>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <string>
#include <system_error>
#include <variant>
#include <vector>

using namespace crds;
namespace fs = std::filesystem;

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

bool contains(const std::string &s, const std::string &sub)
{
    return s.find(sub) != std::string::npos;
}

fs::path g_dir;

std::string pathOf(const std::string &utf8Name)
{
    return (g_dir / fs::u8path(utf8Name)).u8string();
}

void testWriteReadUtf8()
{
    std::printf("[中文路径写入与读取]\n");
    const std::string name = "原始波形_测试.tdms";
    const std::string path = pathOf(name);

    tdms::Writer w;
    std::string err;
    check(w.open(path, &err), "中文路径可以新建 TDMS");
    w.setChannelProperty("raw", "signal", "unit_string", std::string("伏"));
    const std::vector<double> v = {1.5, -2.25, 3.0};
    check(w.write("raw", "signal", v, &err), "中文路径可以写入");
    w.close();

    // 文件名按 UTF-8 解释：磁盘上就是这个名字，而不是按代码页转出的乱码名
    std::error_code ec;
    check(fs::exists(g_dir / fs::u8path(name), ec), "磁盘上的文件名就是中文原名");
    int entries = 0;
    bool nameOk = false;
    for (const fs::directory_entry &e : fs::directory_iterator(g_dir, ec)) {
        ++entries;
        nameOk = e.path().filename().u8string() == name;
    }
    check(entries == 1 && nameOk, "目录里只有这一个文件，名字一致");

    tdms::File f;
    check(tdms::readFile(path, &f, &err), "中文路径可以读取");
    const tdms::Channel *c = f.channel("raw", "signal");
    check(c && c->data == v, "中文路径读回数据一致");
    const tdms::Value *unit = c ? tdms::findProperty(c->props, "unit_string") : nullptr;
    check(unit && std::holds_alternative<std::string>(*unit) && std::get<std::string>(*unit) == "伏",
          "中文属性读回一致");

    // 覆盖写：同一中文路径再次 open 会截断重写
    check(w.open(path, &err), "同一中文路径可以重新打开（覆盖）");
    check(w.write("raw", "signal", std::vector<double>{7.0}, &err), "覆盖后写入");
    w.close();
    check(tdms::readFile(path, &f, &err) && f.channel("raw", "signal")
              && f.channel("raw", "signal")->data == std::vector<double>{7.0},
          "覆盖后读回只有新数据");

    fs::remove(fs::u8path(path), ec);
}

void testErrorsUtf8()
{
    std::printf("[中文路径错误信息]\n");
    tdms::File f;
    std::string err;
    const std::string missing = pathOf("不存在.tdms");
    check(!tdms::readFile(missing, &f, &err), "中文路径不存在时读取失败");
    check(contains(err, missing), "错误信息里的路径是 UTF-8 原文");

    tdms::Writer w;
    const std::string noDir = (g_dir / fs::u8path("没有这个目录") / fs::u8path("x.tdms")).u8string();
    check(!w.open(noDir, &err), "中文目录不存在时新建失败");
    check(contains(err, noDir), "新建失败的错误信息里的路径是 UTF-8 原文");
}

// 按 docs/batch-analysis.md 第 2 节的约定写 3 条合成衰荡波形：平台 → 指数衰减，τ = 20 µs
bool writeRingdowns(const std::string &path, int records)
{
    const int n = 1000;
    const int pre = 100;
    const double dt = 1e-7;
    const double tau = 20e-6;
    const int knee = 150;
    std::vector<float> sig;
    sig.reserve(static_cast<size_t>(n) * static_cast<size_t>(records));
    for (int r = 0; r < records; ++r)
        for (int i = 0; i < n; ++i) {
            const double t = (i - knee) * dt;
            const double y = i < knee ? 1.0 : std::exp(-t / tau);
            sig.push_back(static_cast<float>(0.01 + y));
        }
    tdms::Writer w;
    std::string err;
    if (!w.open(path, &err))
        return false;
    w.setWaveformProperties("raw", "signal", tdms::Timestamp::fromUnixMs(1764633600000), dt, -pre * dt, n);
    const bool ok = w.write("raw", "signal", sig, &err);
    w.close();
    return ok;
}

void testBatchUtf8()
{
    std::printf("[离线批量分析导入中文路径的 TDMS]\n");
    std::error_code ec;
    fs::create_directories(g_dir / fs::u8path("样品甲"), ec);
    const std::string path = pathOf("样品甲/衰荡_120000.tdms");
    check(writeRingdowns(path, 3), "写入中文路径的原始波形");

    batch::BatchParams p;
    check(batch::validate(p).empty(), "缺省参数合法");
    batch::LoadedWaveforms lw;
    std::string err;
    check(batch::loadTdmsWaveforms(path, p, &lw, &err), "loadTdmsWaveforms 能打开中文路径");
    check(lw.records.size() == 3, "读到 3 条波形");
    check(!contains(err, "英文路径"), "不再提示改用英文路径");

    const batch::BatchResult r = batch::runBatch({path}, p);
    check(r.files.size() == 1 && r.files[0].ok, "runBatch 处理中文路径的文件成功");
    check(r.files.size() == 1 && r.files[0].error.empty(), "没有文件级错误");
    check(r.rows.size() == 3, "每条波形一行结果");

    fs::remove_all(g_dir / fs::u8path("样品甲"), ec);
}

} // namespace

int main()
{
    std::error_code ec;
    g_dir = fs::temp_directory_path() / fs::u8path("crds_tdms_中文路径");
    fs::remove_all(g_dir, ec);
    ec.clear();
    fs::create_directories(g_dir, ec);
    if (ec) {
        std::printf("无法创建临时目录：%s\n", ec.message().c_str());
        return 1;
    }

    testWriteReadUtf8();
    testErrorsUtf8();
    testBatchUtf8();

    fs::remove_all(g_dir, ec);
    std::printf("%d 项检查，%d 项失败\n", g_checks, g_failed);
    return g_failed == 0 ? 0 : 1;
}
