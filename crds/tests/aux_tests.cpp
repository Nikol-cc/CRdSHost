// 外部辅助设备（S2.9a）：辅助传感器与激光扫描的接口、仿真实现、元数据
#include "acq/AuxDevices.h"

#include <clocale>
#include <cmath>
#include <cstdio>
#include <string>
#include <vector>

using namespace crds;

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

AuxChannelConfig channel(const std::string &name, AuxQuantity q, double lo = -1e9, double hi = 1e9)
{
    AuxChannelConfig ch;
    ch.name = name;
    ch.quantity = q;
    ch.minValid = lo;
    ch.maxValid = hi;
    return ch;
}

std::vector<AuxChannelConfig> defaultChannels()
{
    return {
        channel("cell_temp", AuxQuantity::Temperature, -20.0, 80.0),
        channel("cell_pressure", AuxQuantity::Pressure, 50.0, 120.0),
        channel("flow", AuxQuantity::FlowRate, 0.0, 10.0),
        channel("rh", AuxQuantity::Humidity, 0.0, 100.0),
        channel("wind_dir", AuxQuantity::WindDirection, 0.0, 360.0),
    };
}

void testChannelValidation()
{
    CHECK(validate(defaultChannels()).empty());

    AuxChannelConfig ch = channel("t1", AuxQuantity::Temperature);
    CHECK(validate(ch).empty());

    ch.name = "";
    CHECK(contains(validate(ch), "为空"));
    ch.name = "1abc";
    CHECK(contains(validate(ch), "字母开头"));
    ch.name = "温度";
    CHECK(contains(validate(ch), "字母开头"));
    ch.name = "a-b";
    CHECK(contains(validate(ch), "下划线"));
    ch.name = std::string(kMaxAuxNameLength + 1, 'a');
    CHECK(contains(validate(ch), "超过"));
    ch.name = std::string(kMaxAuxNameLength, 'a');
    CHECK(validate(ch).empty());

    ch = channel("t1", AuxQuantity::Temperature);
    ch.gain = 0.0;
    CHECK(contains(validate(ch), "gain"));
    ch.gain = std::nan("");
    CHECK(contains(validate(ch), "gain"));
    ch.gain = 1.0;
    ch.offset = INFINITY;
    CHECK(contains(validate(ch), "offset"));
    ch.offset = 0.0;
    ch.minValid = 10.0;
    ch.maxValid = 10.0;
    CHECK(contains(validate(ch), "下限必须小于上限"));
    ch.maxValid = std::nan("");
    CHECK(contains(validate(ch), "有限数"));

    // 重复名：指出第几个通道
    std::vector<AuxChannelConfig> dup = defaultChannels();
    dup.push_back(channel("flow", AuxQuantity::FlowRate));
    const std::string e = validate(dup);
    CHECK(contains(e, "第 6 个"));
    CHECK(contains(e, "重复"));

    // 第 2 个通道出错时指出是第 2 个
    std::vector<AuxChannelConfig> bad = defaultChannels();
    bad[1].name = "";
    CHECK(contains(validate(bad), "第 2 个"));

    std::vector<AuxChannelConfig> many;
    for (int i = 0; i <= kMaxAuxChannels; ++i)
        many.push_back(channel("c" + std::to_string(i), AuxQuantity::Other));
    CHECK(contains(validate(many), "超过"));
    many.pop_back();
    CHECK(validate(many).empty());

    // 空通道表合法（没有接辅助设备）
    CHECK(validate(std::vector<AuxChannelConfig>()).empty());
}

void testUnitsAndNames()
{
    CHECK(std::string(auxQuantityUnit(AuxQuantity::Temperature)) == "°C");
    CHECK(std::string(auxQuantityUnit(AuxQuantity::Pressure)) == "kPa");
    CHECK(std::string(auxQuantityUnit(AuxQuantity::Other)).empty());
    CHECK(std::string(auxQuantityName(AuxQuantity::FlowRate)) == "流速");
    AuxChannelConfig ch = channel("p", AuxQuantity::Pressure);
    CHECK(auxEffectiveUnit(ch) == "kPa");
    ch.unit = "hPa";
    CHECK(auxEffectiveUnit(ch) == "hPa");
    CHECK(std::string(auxStatusName(AuxStatus::OutOfRange)) == "超范围");
}

void testClassify()
{
    const AuxChannelConfig ch = channel("t", AuxQuantity::Temperature, 0.0, 50.0);
    CHECK(classifyAuxValue(ch, 25.0) == AuxStatus::Ok);
    CHECK(classifyAuxValue(ch, 0.0) == AuxStatus::Ok);    // 边界算正常
    CHECK(classifyAuxValue(ch, 50.0) == AuxStatus::Ok);
    CHECK(classifyAuxValue(ch, -0.1) == AuxStatus::OutOfRange);
    CHECK(classifyAuxValue(ch, 50.1) == AuxStatus::OutOfRange);
    CHECK(classifyAuxValue(ch, std::nan("")) == AuxStatus::Error);
    CHECK(classifyAuxValue(ch, INFINITY) == AuxStatus::Error);
}

void testFormatNumber()
{
    CHECK(formatAuxNumber(25.5) == "25.5");
    CHECK(formatAuxNumber(-0.125) == "-0.125");
    CHECK(formatAuxNumber(101.325) == "101.325");
    CHECK(formatAuxNumber(1e-12) == "1e-12");
    CHECK(formatAuxNumber(std::nan("")).empty());
    CHECK(formatAuxNumber(-INFINITY).empty());

    // 区域设置把小数点换成逗号时，输出仍然是 '.'
    const char *loc = std::setlocale(LC_NUMERIC, "de_DE.UTF-8");
    if (!loc)
        loc = std::setlocale(LC_NUMERIC, "de_DE");
    if (!loc)
        loc = std::setlocale(LC_NUMERIC, "German");
    if (loc) {
        CHECK(formatAuxNumber(25.5) == "25.5");
        CHECK(formatAuxNumber(-1.5e-7) == "-1.5e-07");
    } else {
        std::printf("note: 本机没有逗号小数点的区域设置，跳过区域设置检查\n");
    }
    std::setlocale(LC_NUMERIC, "C");
}

void testSimSensorRead()
{
    SimAuxSensor s(7);
    AuxSnapshot snap;
    std::string err;

    // 未打开
    CHECK(!s.read(&snap, &err));
    CHECK(contains(err, "未打开"));

    // 配置不合法时打不开
    std::vector<AuxChannelConfig> bad = defaultChannels();
    bad[0].name = "x y";
    CHECK(!s.open(bad, &err));
    CHECK(contains(err, "第 1 个"));
    CHECK(!s.isOpen());

    CHECK(s.open(defaultChannels(), &err));
    CHECK(s.isOpen());
    CHECK(s.channels().size() == 5);

    s.setSimTime(0.0);
    s.setNoiseEnabled(false);
    CHECK(s.read(&snap, &err));
    CHECK(snap.readings.size() == 5);
    CHECK(snap.hostTimeMs == 0);
    CHECK(snap.allOk());
    // 关掉噪声、t = 0 时正弦漂移为 0，读数等于名义值
    const AuxReading *t = snap.find("cell_temp");
    CHECK(t != nullptr);
    if (t) {
        CHECK(std::fabs(t->value - 25.0) < 1e-12);
        CHECK(t->unit == "°C");
        CHECK(t->quantity == AuxQuantity::Temperature);
        CHECK(t->status == AuxStatus::Ok);
        CHECK(t->detail.empty());
    }
    const AuxReading *p = snap.find("cell_pressure");
    CHECK(p != nullptr && std::fabs(p->value - 101.325) < 1e-12);
    CHECK(snap.find("nope") == nullptr);
    // 顺序与配置一致
    CHECK(snap.readings[0].name == "cell_temp");
    CHECK(snap.readings[4].name == "wind_dir");

    // 带噪声、长时间运行：读数都在合理范围内，风向在 [0, 360)
    s.setNoiseEnabled(true);
    bool allInRange = true;
    for (int i = 0; i < 2000; ++i) {
        s.setSimTime(static_cast<double>(i) * 3.0);
        if (!s.read(&snap, &err)) {
            allInRange = false;
            break;
        }
        if (!snap.allOk())
            allInRange = false;
        const AuxReading *wd = snap.find("wind_dir");
        if (!wd || wd->value < 0.0 || wd->value >= 360.0)
            allInRange = false;
    }
    CHECK(allInRange);

    // 同一种子、同一时间序列得到相同读数（可复现）
    SimAuxSensor a(42), b(42);
    CHECK(a.open(defaultChannels(), &err));
    CHECK(b.open(defaultChannels(), &err));
    AuxSnapshot sa, sb;
    bool same = true;
    for (int i = 0; i < 20; ++i) {
        a.setSimTime(i);
        b.setSimTime(i);
        a.read(&sa, &err);
        b.read(&sb, &err);
        for (std::size_t k = 0; k < sa.readings.size(); ++k) {
            if (sa.readings[k].value != sb.readings[k].value)
                same = false;
        }
    }
    CHECK(same);

    // 不设置仿真时间时每次 read 前进 1 秒
    SimAuxSensor c(1);
    CHECK(c.open(defaultChannels(), &err));
    c.read(&sa, &err);
    c.read(&sb, &err);
    CHECK(sb.hostTimeMs - sa.hostTimeMs == 1000);

    s.close();
    CHECK(!s.isOpen());
    CHECK(s.channels().empty());
    CHECK(!s.read(&snap, &err));
}

void testSimSensorFaults()
{
    SimAuxSensor s(3);
    std::string err;
    CHECK(s.open(defaultChannels(), &err));
    s.setSimTime(10.0);

    // 超范围：状态 OutOfRange，说明里带通道名、读数、范围
    s.setForcedValue("cell_temp", 95.0);
    AuxSnapshot snap;
    CHECK(s.read(&snap, &err));
    const AuxReading *t = snap.find("cell_temp");
    CHECK(t && t->status == AuxStatus::OutOfRange);
    CHECK(t && t->value == 95.0);
    CHECK(t && contains(t->detail, "cell_temp"));
    CHECK(t && contains(t->detail, "95"));
    CHECK(t && contains(t->detail, "[-20, 80]"));
    CHECK(!snap.allOk());
    s.clearForcedValue("cell_temp");
    CHECK(s.read(&snap, &err));
    CHECK(snap.allOk());

    // 单通道读不到：该通道 Error、值为 NaN，其他通道照常，read 仍返回 true
    s.setChannelFault("flow", true);
    CHECK(s.read(&snap, &err));
    const AuxReading *f = snap.find("flow");
    CHECK(f && f->status == AuxStatus::Error);
    CHECK(f && std::isnan(f->value));
    CHECK(f && contains(f->detail, "读取失败"));
    const AuxReading *rh = snap.find("rh");
    CHECK(rh && rh->status == AuxStatus::Ok);
    s.setChannelFault("flow", false);
    CHECK(s.read(&snap, &err));
    CHECK(snap.allOk());

    // 设备掉线：read 返回 false，out 不变
    AuxSnapshot before = snap;
    s.setFaultDeviceLost(true);
    err.clear();
    CHECK(!s.read(&snap, &err));
    CHECK(contains(err, "无响应"));
    CHECK(snap.readings.size() == before.readings.size());
    CHECK(snap.hostTimeMs == before.hostTimeMs);
    // 掉线时重新打开也失败
    s.close();
    CHECK(!s.open(defaultChannels(), &err));
    s.setFaultDeviceLost(false);
    CHECK(s.open(defaultChannels(), &err));
}

void testMetadata()
{
    AuxSnapshot snap;
    AuxReading a;
    a.name = "cell_temp";
    a.unit = "°C";
    a.value = 25.5;
    a.status = AuxStatus::Ok;
    AuxReading b;
    b.name = "flow";
    b.unit = "L/min";
    b.value = std::nan("");
    b.status = AuxStatus::Error;
    AuxReading c;
    c.name = "p";
    c.unit = "kPa";
    c.value = 130.0;
    c.status = AuxStatus::OutOfRange;
    snap.readings = {a, b, c};

    const auto md = auxMetadata(snap);
    CHECK(md.size() == 9);
    if (md.size() == 9) {
        CHECK(md[0].first == "aux.cell_temp" && md[0].second == "25.5");
        CHECK(md[1].first == "aux.cell_temp.unit" && md[1].second == "°C");
        CHECK(md[2].first == "aux.cell_temp.status" && md[2].second == "正常");
        CHECK(md[3].first == "aux.flow" && md[3].second.empty());
        CHECK(md[5].first == "aux.flow.status" && md[5].second == "读取失败");
        CHECK(md[6].first == "aux.p" && md[6].second == "130");
        CHECK(md[8].second == "超范围");
    }
    CHECK(auxMetadata(AuxSnapshot()).empty());
}

void testLaserControl()
{
    SimLaserControl laser;
    std::string err;
    CHECK(!laser.setVoltage(1.0, &err));
    CHECK(contains(err, "未打开"));
    CHECK(!laser.setEmission(true, &err));

    CHECK(laser.open(&err));
    CHECK(laser.minVoltage() == -10.0 && laser.maxVoltage() == 10.0);
    CHECK(laser.setVoltage(2.5, &err));
    CHECK(laser.voltage() == 2.5);
    CHECK(laser.setVoltage(-10.0, &err));   // 边界
    CHECK(laser.setVoltage(10.0, &err));

    // 超范围、非有限值：拒绝，输出保持原值
    CHECK(!laser.setVoltage(10.5, &err));
    CHECK(contains(err, "超出输出范围"));
    CHECK(laser.voltage() == 10.0);
    CHECK(!laser.setVoltage(std::nan(""), &err));
    CHECK(laser.voltage() == 10.0);

    CHECK(laser.setEmission(true, &err));
    CHECK(laser.emission());
    // 关闭时自动关断激光
    laser.close();
    CHECK(!laser.emission());
    CHECK(!laser.isOpen());

    // 掉线
    CHECK(laser.open(&err));
    laser.setFaultDeviceLost(true);
    CHECK(!laser.setVoltage(1.0, &err));
    CHECK(contains(err, "无响应"));
    CHECK(laser.voltage() == 10.0);
    CHECK(!laser.setEmission(false, &err));
    laser.close();
    CHECK(!laser.open(&err));

    // 输出范围无效时打不开
    SimLaserControl badRange(5.0, 5.0);
    CHECK(!badRange.open(&err));
    CHECK(contains(err, "范围无效"));
}

void testScanConfig()
{
    LaserScanConfig cfg;
    CHECK(validate(cfg).empty());

    LaserScanConfig c = cfg;
    c.steps = 1;
    CHECK(contains(validate(c), "点数"));
    c.steps = kMaxScanSteps + 1;
    CHECK(contains(validate(c), "点数"));
    c = cfg;
    c.stopVoltage = c.startVoltage;
    CHECK(contains(validate(c), "不能相同"));
    c = cfg;
    c.startVoltage = std::nan("");
    CHECK(contains(validate(c), "有限数"));
    c = cfg;
    c.dwell_ms = 0.0;
    CHECK(contains(validate(c), "停留"));
    c.dwell_ms = 60001.0;
    CHECK(contains(validate(c), "停留"));
    c = cfg;
    c.wavenumberPerVolt = 0.0;
    CHECK(contains(validate(c), "斜率"));

    // 点位：端点精确、等间隔、越界夹到端点
    c = cfg;
    c.startVoltage = -1.0;
    c.stopVoltage = 1.0;
    c.steps = 5;
    CHECK(scanVoltage(c, 0) == -1.0);
    CHECK(std::fabs(scanVoltage(c, 1) + 0.5) < 1e-15);
    CHECK(std::fabs(scanVoltage(c, 2)) < 1e-15);
    CHECK(scanVoltage(c, 4) == 1.0);
    CHECK(scanVoltage(c, -3) == -1.0);
    CHECK(scanVoltage(c, 99) == 1.0);

    // 大点数时末点仍精确等于终点
    c.startVoltage = 0.1;
    c.stopVoltage = 0.7;
    c.steps = kMaxScanSteps;
    CHECK(scanVoltage(c, kMaxScanSteps - 1) == 0.7);

    // 反向扫描
    c.startVoltage = 2.0;
    c.stopVoltage = -2.0;
    c.steps = 3;
    CHECK(scanVoltage(c, 1) == 0.0);

    // 波数换算互逆
    c.wavenumberAt0V = 6251.0;
    c.wavenumberPerVolt = 0.25;
    CHECK(voltageToWavenumber(c, 2.0) == 6251.5);
    CHECK(std::fabs(wavenumberToVoltage(c, 6251.5) - 2.0) < 1e-9);
    CHECK(std::fabs(wavenumberToVoltage(c, voltageToWavenumber(c, -3.3)) + 3.3) < 1e-9);
    c.wavenumberPerVolt = 0.0;
    CHECK(std::isnan(wavenumberToVoltage(c, 6251.5)));
}

void testScanner()
{
    SimLaserControl laser(-5.0, 5.0);
    LaserScanner scanner(&laser);
    std::string err;

    LaserScanConfig cfg;
    cfg.startVoltage = 0.0;
    cfg.stopVoltage = 1.0;
    cfg.steps = 3;
    cfg.wavenumberAt0V = 6000.0;
    cfg.wavenumberPerVolt = 2.0;

    // 激光未打开
    CHECK(!scanner.start(cfg, &err));
    CHECK(contains(err, "未打开"));
    CHECK(!scanner.running());
    CHECK(scanner.index() == -1);
    CHECK(std::isnan(scanner.currentVoltage()));

    CHECK(laser.open(&err));

    // 超出设备输出范围：拒绝，不改变输出
    CHECK(laser.setVoltage(0.3, &err));
    LaserScanConfig wide = cfg;
    wide.stopVoltage = 6.0;
    CHECK(!scanner.start(wide, &err));
    CHECK(contains(err, "超出设备输出范围"));
    CHECK(laser.voltage() == 0.3);
    // 配置本身不合法
    LaserScanConfig bad = cfg;
    bad.steps = 0;
    CHECK(!scanner.start(bad, &err));
    CHECK(contains(err, "点数"));

    // 正常扫描两个周期：0, 0.5, 1, 0, 0.5, 1, 0
    CHECK(scanner.start(cfg, &err));
    CHECK(scanner.running());
    CHECK(scanner.index() == 0);
    CHECK(scanner.cycle() == 0);
    CHECK(laser.voltage() == 0.0);
    CHECK(scanner.currentWavenumber() == 6000.0);
    std::vector<int> idx;
    std::vector<uint64_t> cyc;
    for (int i = 0; i < 6; ++i) {
        CHECK(scanner.next(&err));
        idx.push_back(scanner.index());
        cyc.push_back(scanner.cycle());
    }
    CHECK((idx == std::vector<int>{1, 2, 0, 1, 2, 0}));
    CHECK((cyc == std::vector<uint64_t>{0, 0, 1, 1, 1, 2}));
    const std::vector<double> &h = laser.history();
    CHECK(h.size() == 8);   // 0.3（手动）+ 起点 + 6 步
    if (h.size() == 8) {
        CHECK(h[1] == 0.0 && h[2] == 0.5 && h[3] == 1.0 && h[4] == 0.0 && h[7] == 0.0);
    }
    CHECK(scanner.currentVoltage() == 0.0);
    CHECK(scanner.next(&err));
    CHECK(scanner.currentWavenumber() == 6001.0);

    // 输出失败：扫描停止，错误说明第几点
    laser.setFaultDeviceLost(true);
    CHECK(!scanner.next(&err));
    CHECK(contains(err, "扫描已停止"));
    CHECK(contains(err, "无响应"));
    CHECK(!scanner.running());
    CHECK(scanner.index() == -1);
    CHECK(!scanner.next(&err));
    CHECK(contains(err, "未运行"));

    // 恢复后可以重新开始，周期计数清零
    laser.setFaultDeviceLost(false);
    CHECK(scanner.start(cfg, &err));
    CHECK(scanner.cycle() == 0 && scanner.index() == 0);
    scanner.stop();
    CHECK(!scanner.running());

    // 没有设备
    LaserScanner none(nullptr);
    CHECK(!none.start(cfg, &err));
    CHECK(contains(err, "没有激光控制设备"));
}

void testHistoryBounded()
{
    SimLaserControl laser;
    std::string err;
    CHECK(laser.open(&err));
    bool ok = true;
    for (std::size_t i = 0; i < SimLaserControl::kMaxHistory + 10; ++i) {
        if (!laser.setVoltage(static_cast<double>(i % 10), &err))
            ok = false;
    }
    CHECK(ok);
    CHECK(laser.history().size() <= SimLaserControl::kMaxHistory);
    CHECK(!laser.history().empty());
    CHECK(laser.history().back() == static_cast<double>((SimLaserControl::kMaxHistory + 9) % 10));
}

} // namespace

int main()
{
    testChannelValidation();
    testUnitsAndNames();
    testClassify();
    testFormatNumber();
    testSimSensorRead();
    testSimSensorFaults();
    testMetadata();
    testLaserControl();
    testScanConfig();
    testScanner();
    testHistoryBounded();

    std::printf("aux_tests: %d checks, %d failed\n", g_checks, g_failed);
    return g_failed == 0 ? 0 : 1;
}
