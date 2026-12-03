// 报警判定测试（S2.8b-1）：浓度超限（连续点数、回差、上下限）、光路失锁（连续不合格、超时、恢复）、
// 采集中断（无数据超时、采集卡故障、恢复）、确认消音、手动复位、配置校验、时钟回拨、事件队列上限
#include "engine/Alarms.h"

#include <clocale>
#include <cmath>
#include <cstdio>
#include <limits>
#include <string>
#include <vector>

using namespace crds;
using namespace crds::alarm;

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

Config concConfig()
{
    Config c;
    c.concHighEnabled = true;
    c.concHigh_ppm = 100.0;
    c.concLowEnabled = true;
    c.concLow_ppm = 10.0;
    c.concHysteresis_ppm = 5.0;
    c.concConsecutive = 3;
    c.lockEnabled = false;
    c.acqEnabled = false;
    return c;
}

void testValidate()
{
    std::printf("[配置校验]\n");
    Config c;
    check(validate(c).empty(), "缺省配置合法");
    Config bad = concConfig();
    bad.concHigh_ppm = 10.0;
    bad.concLow_ppm = 10.0;
    check(!validate(bad).empty(), "上限等于下限不合法");
    bad = concConfig();
    bad.concHysteresis_ppm = 45.0;  // 100 − 10 = 90，不大于 2 × 45
    check(contains(validate(bad), "回差"), "上下限之差不大于 2 倍回差不合法");
    bad = concConfig();
    bad.concHysteresis_ppm = -1;
    check(!validate(bad).empty(), "负回差不合法");
    bad = concConfig();
    bad.concHigh_ppm = std::numeric_limits<double>::quiet_NaN();
    check(contains(validate(bad), "上限"), "NaN 上限不合法，错误信息指出上限");
    bad = concConfig();
    bad.concHighEnabled = false;
    bad.concHigh_ppm = std::numeric_limits<double>::quiet_NaN();
    check(validate(bad).empty(), "未启用的上限不校验");
    bad = concConfig();
    bad.concConsecutive = 0;
    check(!validate(bad).empty(), "连续点数为 0 不合法");
    bad = c;
    bad.lockBadFits = 0;
    check(!validate(bad).empty(), "连续不合格次数为 0 不合法");
    bad = c;
    bad.acqNoDataMs = 50;
    check(contains(validate(bad), "采集中断"), "无数据超时过短不合法");
    bad = c;
    bad.snrThreshold = -1;
    check(!validate(bad).empty(), "负 SNR 门限不合法");

    Monitor m;
    std::string err;
    Config ok = concConfig();
    check(m.setConfig(ok, 0, &err), "合法配置可以设置");
    bad = concConfig();
    bad.concConsecutive = 0;
    check(!m.setConfig(bad, 0, &err) && !err.empty(), "不合法配置返回 false 并给出原因");
    check(m.config().concConsecutive == 3, "不合法配置不生效");
}

void testConcentration()
{
    std::printf("[浓度超限]\n");
    Monitor m;
    m.setConfig(concConfig(), 0);
    m.setRunning(true, 0);

    m.onConcentration(150, 1);
    m.onConcentration(150, 2);
    check(!m.active(Kind::Concentration), "连续 2 个点超上限还不报警");
    m.onConcentration(50, 3);
    m.onConcentration(150, 4);
    m.onConcentration(150, 5);
    check(!m.active(Kind::Concentration), "中间有一个正常点，计数重新开始");
    m.onConcentration(123.5, 6);
    check(m.active(Kind::Concentration), "连续 3 个点超上限报警");
    std::vector<Event> ev = m.takeEvents();
    check(ev.size() == 1 && ev[0].raised && ev[0].kind == Kind::Concentration, "产生一条报警事件");
    check(ev.size() == 1 && ev[0].timeMs == 6 && ev[0].value == 123.5, "事件时间和浓度值正确");
    check(ev.size() == 1 && contains(ev[0].message, "超上限") && contains(ev[0].message, "123.5")
              && contains(ev[0].message, "100"),
          "报警信息写明超上限、当前值和限值");
    check(m.soundOn(), "未确认时响铃");

    m.onConcentration(200, 7);
    check(m.takeEvents().empty(), "报警中继续超限不重复报警");

    // 回差：98 在上限以内但不到 上限 − 回差 = 95，不算恢复
    for (int i = 0; i < 5; ++i)
        m.onConcentration(98, 10 + i);
    check(m.active(Kind::Concentration), "回到限值内但在回差带里不恢复");
    m.onConcentration(90, 20);
    m.onConcentration(90, 21);
    check(m.active(Kind::Concentration), "回到回差以内 2 个点还不恢复");
    m.onConcentration(90, 22);
    check(!m.active(Kind::Concentration), "回到回差以内连续 3 个点恢复");
    ev = m.takeEvents();
    check(ev.size() == 1 && !ev[0].raised && contains(ev[0].message, "恢复"), "产生一条恢复事件");
    check(!m.soundOn(), "恢复后不响铃");

    // 下限
    m.onConcentration(5, 30);
    m.onConcentration(5, 31);
    m.onConcentration(std::numeric_limits<double>::quiet_NaN(), 32);  // 非有限值忽略，不打断计数
    m.onConcentration(4.25, 33);
    check(m.active(Kind::Concentration), "连续 3 个点低于下限报警（NaN 不打断计数）");
    ev = m.takeEvents();
    check(ev.size() == 1 && contains(ev[0].message, "低于下限") && contains(ev[0].message, "4.25"),
          "报警信息写明低于下限");
    // 下限回差：12 < 10 + 5，不算恢复
    for (int i = 0; i < 4; ++i)
        m.onConcentration(12, 40 + i);
    check(m.active(Kind::Concentration), "下限回差带里不恢复");
    for (int i = 0; i < 3; ++i)
        m.onConcentration(20, 50 + i);
    check(!m.active(Kind::Concentration), "回到下限 + 回差以上恢复");

    // 只开上限
    Config c = concConfig();
    c.concLowEnabled = false;
    c.concConsecutive = 1;
    c.concHysteresis_ppm = 0.0;
    Monitor m2;
    m2.setConfig(c, 0);
    m2.onConcentration(-1000, 1);
    check(!m2.active(Kind::Concentration), "只开上限时很低的浓度不报警");
    m2.onConcentration(100.0001, 2);
    check(m2.active(Kind::Concentration), "连续点数为 1 时一个点超限即报警");
    m2.onConcentration(100.0, 3);
    check(!m2.active(Kind::Concentration), "回差为 0 时等于上限即恢复");

    // 都不开：不判定
    Monitor m3;
    Config off;
    off.acqEnabled = false;
    off.lockEnabled = false;
    m3.setConfig(off, 0);
    for (int i = 0; i < 10; ++i)
        m3.onConcentration(1e9, i);
    check(!m3.anyActive() && m3.takeEvents().empty(), "浓度上下限都不开时不报警");
}

Config lockConfig()
{
    Config c;
    c.lockEnabled = true;
    c.snrThreshold = 50.0;
    c.lockBadFits = 4;
    c.lockRecoverFits = 2;
    c.lockNoGoodFitMs = 1000;
    c.acqEnabled = true;
    c.acqNoDataMs = 500;
    return c;
}

void testOpticalLock()
{
    std::printf("[光路失锁]\n");
    Monitor m;
    m.setConfig(lockConfig(), 0);
    m.setRunning(true, 0);

    m.onFit(true, 10.0, 10);
    m.onFit(false, 100.0, 20);
    m.onFit(true, std::numeric_limits<double>::quiet_NaN(), 30);
    check(!m.active(Kind::OpticalLock), "连续 3 次不合格还不报警");
    m.onFit(true, 80.0, 40);
    m.onFit(true, 10.0, 50);
    m.onFit(true, 10.0, 60);
    m.onFit(true, 10.0, 70);
    check(!m.active(Kind::OpticalLock), "中间一次合格拟合打断计数");
    m.onFit(false, 12.5, 80);
    check(m.active(Kind::OpticalLock), "连续 4 次不合格（低 SNR 或未通过 R²）报警");
    std::vector<Event> ev = m.takeEvents();
    check(ev.size() == 1 && ev[0].kind == Kind::OpticalLock && ev[0].raised, "产生一条光路失锁事件");
    check(ev.size() == 1 && contains(ev[0].message, "12.5") && contains(ev[0].message, "R²"),
          "失锁信息写明最近一次 SNR 和 R² 未通过");
    check(!m.active(Kind::Acquisition), "有数据时不报采集中断");

    m.onFit(true, 60.0, 90);
    check(m.active(Kind::OpticalLock), "1 次合格还不恢复");
    m.onFit(true, 60.0, 100);
    check(!m.active(Kind::OpticalLock), "连续 2 次合格恢复");
    ev = m.takeEvents();
    check(ev.size() == 1 && !ev[0].raised, "产生一条恢复事件");

    // 超时：数据一直在到（onRecord），但没有合格拟合
    Monitor t;
    Config c = lockConfig();
    c.lockBadFits = 100000;  // 关掉按次数的判定，只看超时
    t.setConfig(c, 0);
    t.setRunning(true, 1000);
    for (int ms = 1100; ms <= 2000; ms += 100) {
        t.onRecord(ms);
        t.tick(ms);
    }
    check(!t.active(Kind::OpticalLock), "无合格拟合 1000 ms 以内不报警");
    t.onRecord(2100);
    t.tick(2100);
    check(t.active(Kind::OpticalLock), "数据在到但超过 1000 ms 没有合格拟合，报光路失锁");
    ev = t.takeEvents();
    check(ev.size() == 1 && contains(ev[0].message, "1 s"), "超时信息写明时长");

    // 回归（Codex P2）：超时报警前的连续合格拟合不能用于恢复确认
    Monitor g;
    Config gc = lockConfig();
    gc.lockBadFits = 100000;
    gc.lockRecoverFits = 3;
    g.setConfig(gc, 0);
    g.setRunning(true, 0);
    g.onFit(true, 60.0, 10);
    g.onFit(true, 60.0, 20);
    g.onFit(true, 60.0, 30);
    for (int ms = 100; ms <= 1100; ms += 100) {
        g.onRecord(ms);
        g.tick(ms);
    }
    check(g.active(Kind::OpticalLock), "先有 3 次合格拟合、随后超时无合格拟合：报光路失锁");
    g.takeEvents();
    g.onFit(true, 60.0, 1150);
    check(g.active(Kind::OpticalLock), "超时失锁后 1 次合格不恢复（报警前的合格拟合不计入）");
    g.onFit(true, 60.0, 1160);
    check(g.active(Kind::OpticalLock), "超时失锁后 2 次合格不恢复");
    g.onFit(true, 60.0, 1170);
    check(!g.active(Kind::OpticalLock), "超时失锁后连续 3 次合格恢复");
    ev = g.takeEvents();
    check(ev.size() == 1 && !ev[0].raised, "超时失锁恢复产生一条恢复事件");

    // 没有数据时归采集中断，不报光路失锁
    Monitor n;
    n.setConfig(lockConfig(), 0);
    n.setRunning(true, 0);
    n.tick(2000);
    check(n.active(Kind::Acquisition), "没有数据报采集中断");
    check(!n.active(Kind::OpticalLock), "没有数据不重复报光路失锁");

    // 关闭光路失锁：已有报警立即恢复，之后不再报
    Monitor d;
    d.setConfig(lockConfig(), 0);
    d.setRunning(true, 0);
    for (int i = 0; i < 4; ++i)
        d.onFit(false, 0, i);
    check(d.active(Kind::OpticalLock), "失锁报警");
    d.takeEvents();
    Config off = lockConfig();
    off.lockEnabled = false;
    d.setConfig(off, 77);
    check(!d.active(Kind::OpticalLock), "关闭后立即恢复");
    ev = d.takeEvents();
    check(ev.size() == 1 && !ev[0].raised && ev[0].timeMs == 77, "关闭产生一条恢复事件，时间为设置时刻");
    for (int i = 0; i < 10; ++i)
        d.onFit(false, 0, 100 + i);
    check(!d.active(Kind::OpticalLock), "关闭后不再报警");
}

void testAcquisition()
{
    std::printf("[采集中断]\n");
    Monitor m;
    m.setConfig(lockConfig(), 0);
    m.tick(100000);
    check(!m.anyActive(), "未开始采集时不做超时判定");

    m.setRunning(true, 100000);
    m.onRecord(100300);
    m.tick(100800);
    check(!m.active(Kind::Acquisition), "500 ms 以内不报警");
    m.tick(100801);
    check(m.active(Kind::Acquisition), "超过 500 ms 没有数据报采集中断");
    std::vector<Event> ev = m.takeEvents();
    check(ev.size() == 1 && contains(ev[0].message, "0.5 s"), "信息写明超时时长");
    m.tick(105000);
    check(m.takeEvents().empty(), "中断期间不重复报警");
    m.onRecord(105100);
    check(!m.active(Kind::Acquisition), "重新收到数据后恢复");
    ev = m.takeEvents();
    check(ev.size() == 1 && !ev[0].raised, "产生一条恢复事件");

    // 采集卡故障：立即报警，停止采集后报警保持
    m.onFault(FaultCode::DeviceLost, "Dev1 不可访问", 106000);
    check(m.active(Kind::Acquisition), "采集卡掉线立即报警");
    ev = m.takeEvents();
    check(ev.size() == 1 && contains(ev[0].message, "掉线") && contains(ev[0].message, "Dev1 不可访问"),
          "信息写明掉线和驱动给的详情");
    m.setRunning(false, 106001);
    check(m.active(Kind::Acquisition), "停止采集后报警保持，留给操作员看");
    m.onRecord(106002);
    check(m.active(Kind::Acquisition), "未运行时收到数据不算恢复");
    m.tick(200000);
    check(m.takeEvents().empty(), "停止后不做超时判定");
    m.setRunning(true, 200000);
    m.onRecord(200010);
    check(!m.active(Kind::Acquisition), "重新开始采集并收到数据后恢复");
    m.takeEvents();

    // 与中断无关的故障不报
    m.onFault(FaultCode::QueueOverflow, "", 200100);
    m.onFault(FaultCode::LowSnr, "", 200101);
    check(!m.active(Kind::Acquisition), "队列丢数、低 SNR 不算采集中断");
    m.onFault(FaultCode::TriggerLost, "", 200200);
    check(m.active(Kind::Acquisition), "触发丢失算采集中断");
    ev = m.takeEvents();
    check(ev.size() == 1 && contains(ev[0].message, "触发丢失"), "信息写明触发丢失");

    // 关闭采集中断报警时故障不报
    Monitor off;
    Config c = lockConfig();
    c.acqEnabled = false;
    off.setConfig(c, 0);
    off.setRunning(true, 0);
    off.onFault(FaultCode::ChannelOpen, "", 1);
    off.tick(100000);
    check(!off.active(Kind::Acquisition), "关闭后故障和超时都不报");
}

void testAckResetClock()
{
    std::printf("[确认、复位、时钟回拨、事件上限]\n");
    Monitor m;
    Config c = concConfig();
    c.concConsecutive = 1;
    c.acqEnabled = true;
    c.acqNoDataMs = 1000;
    m.setConfig(c, 0);
    m.setRunning(true, 0);
    m.onConcentration(500, 1);
    m.onFault(FaultCode::ChannelOpen, "", 2);
    check(m.active(Kind::Concentration) && m.active(Kind::Acquisition), "两类报警同时存在");
    m.acknowledge(Kind::Concentration);
    check(m.acknowledged(Kind::Concentration) && m.soundOn(), "确认一类后另一类仍响铃");
    m.acknowledgeAll();
    check(!m.soundOn() && m.anyActive(), "全部确认后消音，报警仍保持");
    m.acknowledge(Kind::OpticalLock);
    check(!m.acknowledged(Kind::OpticalLock), "未报警的类别确认无效");

    // 恢复后再报警需要重新确认
    m.onConcentration(50, 3);
    check(!m.active(Kind::Concentration), "浓度恢复");
    m.onConcentration(500, 4);
    check(m.active(Kind::Concentration) && !m.acknowledged(Kind::Concentration) && m.soundOn(),
          "再次报警需要重新确认");
    m.takeEvents();

    m.reset(10);
    check(!m.anyActive() && !m.soundOn(), "手动复位清除全部报警");
    std::vector<Event> ev = m.takeEvents();
    check(ev.size() == 2, "复位为每类正在报警的产生一条恢复事件");
    bool allClear = true;
    for (const Event &e : ev)
        allClear = allClear && !e.raised && contains(e.message, "复位") && e.timeMs == 10;
    check(allClear, "恢复事件写明手动复位");
    m.tick(500);
    check(!m.active(Kind::Acquisition), "复位重新计时");

    // 时钟回拨
    Monitor b;
    b.setConfig(lockConfig(), 0);
    b.setRunning(true, 1000000);
    b.onFit(true, 100, 1000100);
    b.tick(5000);  // 系统时间往回调了很多
    check(!b.anyActive(), "时钟回拨不误报");
    b.onFit(true, 100, 5100);
    b.tick(5500);
    check(!b.anyActive(), "回拨后按新时间计时，400 ms 不报");
    b.tick(5601);
    check(b.active(Kind::Acquisition), "回拨后按新时间计时，超过 500 ms 报警");

    // 事件队列上限：反复报警 / 恢复而不取事件
    Monitor q;
    Config qc = concConfig();
    qc.concConsecutive = 1;
    qc.concHysteresis_ppm = 0;
    q.setConfig(qc, 0);
    for (int i = 0; i < 300; ++i)
        q.onConcentration(i % 2 ? 50.0 : 500.0, i);
    const std::vector<Event> qe = q.takeEvents();
    check(qe.size() == Monitor::kMaxPendingEvents, "未取走的事件最多保留 256 条");
    check(q.droppedEvents() == 300 - Monitor::kMaxPendingEvents, "超出部分丢最旧的并计数");
    check(!qe.empty() && qe.back().timeMs == 299, "保留的是最新的事件");
}

void testFormatNumber()
{
    std::printf("[数值格式与区域设置无关]\n");
    check(formatNumber(123.5) == "123.5", "123.5");
    check(formatNumber(0.5, 4) == "0.5", "0.5");
    check(formatNumber(std::numeric_limits<double>::quiet_NaN()) == "NaN", "NaN");
    check(formatNumber(-std::numeric_limits<double>::infinity()) == "-Inf", "-Inf");
    // 小数点为逗号的区域设置（系统没有时跳过）
    const char *names[] = {"de_DE.UTF-8", "de_DE.utf8", "fr_FR.UTF-8", "German_Germany.1252", "de-DE"};
    bool switched = false;
    for (const char *n : names)
        if (std::setlocale(LC_NUMERIC, n)) {
            switched = true;
            break;
        }
    if (switched) {
        check(formatNumber(123.5) == "123.5", "逗号小数点的区域设置下仍输出“.”");
        std::setlocale(LC_NUMERIC, "C");
    } else {
        std::printf("  （系统没有逗号小数点的区域设置，跳过该项）\n");
    }
}

} // namespace

int main()
{
    testValidate();
    testConcentration();
    testOpticalLock();
    testAcquisition();
    testAckResetClock();
    testFormatNumber();
    std::printf("%d 项检查，%d 项失败\n", g_checks, g_failed);
    return g_failed == 0 ? 0 : 1;
}
