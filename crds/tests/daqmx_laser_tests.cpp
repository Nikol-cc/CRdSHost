// NI-DAQmx 激光控制（S2.9b-1）测试：用假驱动函数表模拟 6363 的 AO / DO，CI 上即可运行。
// 覆盖：通道与量程、写电压、越界与非有限值不调驱动、驱动失败保持原值、打开时关断出光、高 / 低电平有效、
// 关闭时关断并清任务、缺函数、未配置出光线、出光线必须是单根物理线、选项校验、LaserScanner 驱动一周期
#include "acq/AuxDevices.h"
#include "acq/DaqmxApi.h"
#include "acq/DaqmxLaserControl.h"

#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

using namespace crds;
namespace dq = crds::daqmx;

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

// ---------------- 假驱动 ----------------
struct Fake {
    int created = 0;
    std::vector<intptr_t> cleared;
    std::string aoChan;
    double aoMin = 0, aoMax = 0;
    dq::int32 aoUnits = 0;
    std::string doLines;
    dq::int32 doGrouping = -1;
    std::vector<double> aoWrites;
    std::vector<int> doWrites;
    dq::int32 createTaskRc = 0;
    dq::int32 aoChanRc = 0;
    dq::int32 doChanRc = 0;
    dq::int32 aoWriteRc = 0;
    dq::int32 doWriteRc = 0;
    bool doWriteNothing = false;  // 返回成功但写入 0 条
    bool autoStartSeen = true;
};
Fake *g = nullptr;

dq::int32 fCreateTask(const char *, dq::TaskHandle *t)
{
    if (g->createTaskRc < 0)
        return g->createTaskRc;
    ++g->created;
    *t = reinterpret_cast<dq::TaskHandle>(static_cast<intptr_t>(0x100 + g->created));
    return 0;
}
dq::int32 fClearTask(dq::TaskHandle t)
{
    g->cleared.push_back(reinterpret_cast<intptr_t>(t));
    return 0;
}
dq::int32 fErrInfo(char *buf, dq::uInt32 n)
{
    std::snprintf(buf, n, "假驱动错误说明");
    return 0;
}
dq::int32 fCreateAO(dq::TaskHandle, const char *ch, const char *, dq::float64 mn, dq::float64 mx, dq::int32 units,
                    const char *)
{
    if (g->aoChanRc < 0)
        return g->aoChanRc;
    g->aoChan = ch;
    g->aoMin = mn;
    g->aoMax = mx;
    g->aoUnits = units;
    return 0;
}
dq::int32 fWriteAO(dq::TaskHandle, dq::bool32 autoStart, dq::float64, dq::float64 v, dq::bool32 *)
{
    if (g->aoWriteRc < 0)
        return g->aoWriteRc;
    g->autoStartSeen = g->autoStartSeen && autoStart != 0;
    g->aoWrites.push_back(v);
    return g->aoWriteRc;
}
dq::int32 fCreateDO(dq::TaskHandle, const char *lines, const char *, dq::int32 grouping)
{
    if (g->doChanRc < 0)
        return g->doChanRc;
    g->doLines = lines;
    g->doGrouping = grouping;
    return 0;
}
dq::int32 fWriteDO(dq::TaskHandle, dq::int32 n, dq::bool32 autoStart, dq::float64, dq::bool32, const dq::uInt8 *data,
                   dq::int32 *written, dq::bool32 *)
{
    if (g->doWriteRc < 0)
        return g->doWriteRc;
    g->autoStartSeen = g->autoStartSeen && autoStart != 0;
    if (g->doWriteNothing) {
        *written = 0;
        return 0;
    }
    for (dq::int32 i = 0; i < n; ++i)
        g->doWrites.push_back(data[i]);
    *written = n;
    return 0;
}

dq::Api fakeApi()
{
    dq::Api a;
    a.CreateTask = fCreateTask;
    a.ClearTask = fClearTask;
    a.GetExtendedErrorInfo = fErrInfo;
    a.CreateAOVoltageChan = fCreateAO;
    a.WriteAnalogScalarF64 = fWriteAO;
    a.CreateDOChan = fCreateDO;
    a.WriteDigitalLines = fWriteDO;
    return a;
}

DaqmxLaserOptions withLine(bool activeHigh = true)
{
    DaqmxLaserOptions o;
    o.device = "Dev2";
    o.aoChannel = "ao1";
    o.minVoltage = -2.0;
    o.maxVoltage = 5.0;
    o.emissionLine = "port0/line3";
    o.emissionActiveHigh = activeHigh;
    return o;
}

// ---------------- 用例 ----------------

void testOpenAndWrite()
{
    std::printf("打开：AO 通道与量程、DO 线、打开时关断；写电压\n");
    Fake f;
    g = &f;
    const dq::Api api = fakeApi();
    CHECK(api.completeLaser());
    CHECK(!api.complete());  // 激光控制所需的函数与采集卡所需的分开判断
    DaqmxLaserControl lc(&api, withLine());
    CHECK(contains(lc.model(), "Dev2/ao1"));
    CHECK(std::isnan(lc.voltage()));
    std::string err;
    CHECK(lc.open(&err));
    CHECK(lc.isOpen());
    CHECK(f.created == 2);
    CHECK(f.aoChan == "Dev2/ao1");
    CHECK(f.aoMin == -2.0 && f.aoMax == 5.0);
    CHECK(f.aoUnits == dq::Val_Volts);
    CHECK(f.doLines == "Dev2/port0/line3");
    CHECK(f.doGrouping == dq::Val_ChanForAllLines);
    CHECK(f.doWrites.size() == 1 && f.doWrites[0] == 0);  // 打开时关断
    CHECK(f.aoWrites.empty());                             // 打开不改变 AO 输出
    CHECK(!lc.emission());
    CHECK(std::isnan(lc.voltage()));
    CHECK(lc.minVoltage() == -2.0 && lc.maxVoltage() == 5.0);

    CHECK(lc.setVoltage(1.25, &err));
    CHECK(lc.setVoltage(-2.0, &err));  // 端点可用
    CHECK(lc.setVoltage(5.0, &err));
    CHECK(f.aoWrites.size() == 3 && f.aoWrites[0] == 1.25 && f.aoWrites[2] == 5.0);
    CHECK(lc.voltage() == 5.0);
    CHECK(f.autoStartSeen);

    CHECK(lc.setEmission(true, &err));
    CHECK(lc.emission());
    CHECK(f.doWrites.back() == 1);
    CHECK(lc.setEmission(false, &err));
    CHECK(!lc.emission());
    CHECK(f.doWrites.back() == 0);
}

void testRejectWithoutDriverCall()
{
    std::printf("越界、非有限值、未打开：不调驱动，输出保持原值\n");
    Fake f;
    g = &f;
    const dq::Api api = fakeApi();
    DaqmxLaserControl lc(&api, withLine());
    std::string err;
    CHECK(!lc.setVoltage(1.0, &err));
    CHECK(contains(err, "未打开"));
    CHECK(!lc.setEmission(true, &err));
    CHECK(lc.open(&err));
    CHECK(lc.setVoltage(1.0, &err));
    const size_t n = f.aoWrites.size();
    err.clear();
    CHECK(!lc.setVoltage(5.01, &err));
    CHECK(contains(err, "超出输出范围"));
    CHECK(!lc.setVoltage(-2.5, &err));
    CHECK(!lc.setVoltage(std::nan(""), &err));
    CHECK(contains(err, "有限数"));
    CHECK(!lc.setVoltage(INFINITY, &err));
    CHECK(f.aoWrites.size() == n);
    CHECK(lc.voltage() == 1.0);
}

void testDriverFailure()
{
    std::printf("驱动写入失败：返回 false、保持原值、错误信息带错误码和说明\n");
    Fake f;
    g = &f;
    const dq::Api api = fakeApi();
    DaqmxLaserControl lc(&api, withLine());
    std::string err;
    CHECK(lc.open(&err));
    CHECK(lc.setVoltage(2.0, &err));
    f.aoWriteRc = dq::Err_DeviceNotAvailable;
    err.clear();
    CHECK(!lc.setVoltage(3.0, &err));
    CHECK(lc.voltage() == 2.0);
    CHECK(contains(err, "3 V"));
    CHECK(contains(err, "-201003"));
    CHECK(contains(err, "假驱动错误说明"));
    CHECK(contains(err, "无法访问"));

    // 正数为警告：照常输出
    f.aoWriteRc = 1;
    CHECK(lc.setVoltage(3.0, &err));
    CHECK(lc.voltage() == 3.0);

    f.doWriteRc = -200000;
    err.clear();
    CHECK(!lc.setEmission(true, &err));
    CHECK(!lc.emission());
    CHECK(contains(err, "打开激光出光") && contains(err, "-200000"));
    f.doWriteRc = 0;
    f.doWriteNothing = true;
    CHECK(!lc.setEmission(true, &err));
    CHECK(contains(err, "未写入"));
    CHECK(!lc.emission());
}

void testActiveLow()
{
    std::printf("低电平出光：打开时写 1（关断），出光写 0\n");
    Fake f;
    g = &f;
    const dq::Api api = fakeApi();
    DaqmxLaserControl lc(&api, withLine(false));
    std::string err;
    CHECK(lc.open(&err));
    CHECK(f.doWrites.size() == 1 && f.doWrites[0] == 1);
    CHECK(lc.setEmission(true, &err));
    CHECK(f.doWrites.back() == 0);
    lc.close();
    CHECK(f.doWrites.back() == 1);  // 关闭时关断
}

void testCloseTurnsOffAndClears()
{
    std::printf("关闭：先关断出光，再清除两个任务；析构同样处理\n");
    Fake f;
    g = &f;
    const dq::Api api = fakeApi();
    {
        DaqmxLaserControl lc(&api, withLine());
        std::string err;
        CHECK(lc.open(&err));
        CHECK(lc.setEmission(true, &err));
        lc.close();
        CHECK(!lc.isOpen());
        CHECK(!lc.emission());
        CHECK(f.doWrites.back() == 0);
        CHECK(f.cleared.size() == 2);
        lc.close();  // 可重复调用
        CHECK(f.cleared.size() == 2);
        CHECK(!lc.setVoltage(1.0, &err));

        // 重新打开后析构
        CHECK(lc.open(&err));
        CHECK(lc.setEmission(true, &err));
    }
    CHECK(f.doWrites.back() == 0);
    CHECK(f.cleared.size() == 4);
}

void testOpenFailures()
{
    std::printf("打开失败：缺函数、选项不合法、建任务 / 通道失败时清理已建任务\n");
    Fake f;
    g = &f;
    std::string err;
    {
        dq::Api api = fakeApi();
        api.WriteDigitalLines = nullptr;
        DaqmxLaserControl lc(&api, withLine());
        CHECK(!lc.open(&err));
        CHECK(contains(err, "缺少激光控制所需的函数"));
        CHECK(f.created == 0);
        DaqmxLaserControl none(nullptr, withLine());
        CHECK(!none.open(&err));
    }
    const dq::Api api = fakeApi();
    {
        DaqmxLaserOptions o = withLine();
        o.maxVoltage = 10.5;
        DaqmxLaserControl lc(&api, o);
        err.clear();
        CHECK(!lc.open(&err));
        CHECK(contains(err, "±10 V"));
        o = withLine();
        o.minVoltage = 3.0;
        o.maxVoltage = 3.0;
        CHECK(!DaqmxLaserControl::validateOptions(o, &err));
        CHECK(contains(err, "下限必须小于上限"));
        o = withLine();
        o.device.clear();
        CHECK(!DaqmxLaserControl::validateOptions(o, &err));
        o = withLine();
        o.aoChannel.clear();
        CHECK(!DaqmxLaserControl::validateOptions(o, &err));
        o = withLine();
        o.writeTimeoutS = 0.0;
        CHECK(!DaqmxLaserControl::validateOptions(o, &err));
        CHECK(DaqmxLaserControl::validateOptions(withLine(), &err));
        CHECK(f.created == 0);
    }
    {
        f.aoChanRc = dq::Err_InvalidDeviceID;
        DaqmxLaserControl lc(&api, withLine());
        err.clear();
        CHECK(!lc.open(&err));
        CHECK(contains(err, "Dev2/ao1") && contains(err, "设备名不存在"));
        CHECK(!lc.isOpen());
        CHECK(f.created == 1 && f.cleared.size() == 1);
        f.aoChanRc = 0;
    }
    {
        f.doChanRc = -200170;
        DaqmxLaserControl lc(&api, withLine());
        CHECK(!lc.open(&err));
        CHECK(contains(err, "Dev2/port0/line3"));
        CHECK(f.created == 3 && f.cleared.size() == 3);  // AO、DO 两个任务都清掉
        f.doChanRc = 0;
    }
    {
        f.doWriteRc = -200000;
        DaqmxLaserControl lc(&api, withLine());
        CHECK(!lc.open(&err));  // 打开时关断失败：不打开
        CHECK(contains(err, "关断激光出光"));
        CHECK(f.cleared.size() == 5);
        f.doWriteRc = 0;
    }
    {
        f.createTaskRc = dq::Err_ResourceReserved;
        DaqmxLaserControl lc(&api, withLine());
        CHECK(!lc.open(&err));
        CHECK(contains(err, "被占用"));
        f.createTaskRc = 0;
    }
}

void testEmissionLineMustBeSingle()
{
    std::printf("出光控制线必须是单根物理线：范围、列表、整个端口等在建任务前拒绝\n");
    // 合法
    CHECK(DaqmxLaserControl::isSingleDigitalLine("port0/line0"));
    CHECK(DaqmxLaserControl::isSingleDigitalLine("port0/line3"));
    CHECK(DaqmxLaserControl::isSingleDigitalLine("port2/line31"));
    CHECK(DaqmxLaserControl::isSingleDigitalLine("Port1/Line7"));  // NI 通道名不区分大小写
    // 不合法：NI 能接受但对应多根线，或格式不对
    const char *bad[] = {
        "port0/line0:1",            // 范围
        "port0/line0:7",
        "port0/line0,port0/line1",  // 列表
        "port0/line0, port0/line1",
        "port0",                    // 整个端口
        "port0/",
        "port0/line",
        "port0/linex",
        "port0/line0/",
        "/port0/line0",
        "Dev1/port0/line0",         // 设备名应放在 device，不要重复
        "line0",
        "PFI0",
        "port0/line0 ",             // 空白
        " port0/line0",
        "port0 /line0",
        "port0/line1234",           // 数字过长
        "portx/line0",
        "",
    };
    for (const char *s : bad) {
        if (DaqmxLaserControl::isSingleDigitalLine(s))
            std::printf("  误判为单根线：\"%s\"\n", s);
        CHECK(!DaqmxLaserControl::isSingleDigitalLine(s));
    }

    // open() 在建任务前拒绝，驱动完全不被调用（修复前会建 DO 任务并只给一个字节，驱动越界读取）
    Fake f;
    g = &f;
    const dq::Api api = fakeApi();
    const char *rejected[] = {"port0/line0:1", "port0", "port0/line0,port0/line1"};
    for (const char *s : rejected) {
        DaqmxLaserOptions o = withLine();
        o.emissionLine = s;
        std::string err;
        CHECK(!DaqmxLaserControl::validateOptions(o, &err));
        CHECK(contains(err, "单根物理线"));
        CHECK(contains(err, s));
        DaqmxLaserControl lc(&api, o);
        err.clear();
        CHECK(!lc.open(&err));
        CHECK(!lc.isOpen());
        CHECK(contains(err, "单根物理线"));
    }
    CHECK(f.created == 0);
    CHECK(f.doLines.empty());
    CHECK(f.doWrites.empty());
    CHECK(f.cleared.empty());

    // 空字符串表示不由本卡控制出光，仍然合法
    DaqmxLaserOptions none = withLine();
    none.emissionLine.clear();
    std::string err;
    CHECK(DaqmxLaserControl::validateOptions(none, &err));
}

void testNoEmissionLine()
{
    std::printf("未配置出光控制线：只建 AO 任务，setEmission 返回 false\n");
    Fake f;
    g = &f;
    const dq::Api api = fakeApi();
    DaqmxLaserOptions o;
    DaqmxLaserControl lc(&api, o);
    CHECK(lc.doPhysicalLine().empty());
    std::string err;
    CHECK(lc.open(&err));
    CHECK(f.created == 1);
    CHECK(f.aoChan == "Dev1/ao0");
    CHECK(f.aoMin == -10.0 && f.aoMax == 10.0);
    CHECK(f.doWrites.empty());
    CHECK(!lc.setEmission(true, &err));
    CHECK(contains(err, "未配置出光控制线"));
    CHECK(lc.setVoltage(-10.0, &err));
    lc.close();
    CHECK(f.cleared.size() == 1);
    CHECK(f.doWrites.empty());
}

void testScanner()
{
    std::printf("LaserScanner 驱动 DaqmxLaserControl：走完一周期，输出失败时停止\n");
    Fake f;
    g = &f;
    const dq::Api api = fakeApi();
    DaqmxLaserControl lc(&api, withLine());
    std::string err;
    CHECK(lc.open(&err));
    LaserScanner sc(&lc);
    LaserScanConfig cfg;
    cfg.startVoltage = 0.0;
    cfg.stopVoltage = 4.0;
    cfg.steps = 5;
    CHECK(sc.start(cfg, &err));
    for (int i = 0; i < 5; ++i)
        CHECK(sc.next(&err));
    CHECK(sc.cycle() == 1);
    CHECK(sc.index() == 0);
    const std::vector<double> expect = {0, 1, 2, 3, 4, 0};
    CHECK(f.aoWrites == expect);

    // 超出本卡设定范围的扫描配置：start 失败，不输出
    LaserScanConfig bad = cfg;
    bad.stopVoltage = 6.0;
    const size_t n = f.aoWrites.size();
    LaserScanner sc2(&lc);
    CHECK(!sc2.start(bad, &err));
    CHECK(f.aoWrites.size() == n);

    // 扫描中掉线：next 失败并停止
    f.aoWriteRc = dq::Err_DeviceNotAvailable;
    CHECK(!sc.next(&err));
    CHECK(!sc.running());
    CHECK(contains(err, "-201003"));
}

} // namespace

int main()
{
    testOpenAndWrite();
    testRejectWithoutDriverCall();
    testDriverFailure();
    testActiveLow();
    testCloseTurnsOffAndClears();
    testOpenFailures();
    testEmissionLineMustBeSingle();
    testNoEmissionLine();
    testScanner();
    std::printf("%d 项检查，%d 项失败\n", g_checks, g_failed);
    return g_failed == 0 ? 0 : 1;
}
