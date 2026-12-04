// 报警接入测试（S2.8b-2a）：引擎接收计数 → 采集中断判定、拟合 → 光路失锁、
// 固定波长 / 扫描模式的浓度来源、τ0 未标定时不判浓度、故障转发与弹窗去重、状态文字、配置校验、
// 同一批取出的拟合与故障按产生顺序送达
#include "engine/AlarmFeed.h"
#include "engine/EventOrder.h"

#include <cstdio>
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

Config acqOnly()
{
    Config c;
    c.lockEnabled = false;
    c.acqEnabled = true;
    c.acqNoDataMs = 3000;
    return c;
}

Config concOnly(int consecutive = 2)
{
    Config c;
    c.concHighEnabled = true;
    c.concHigh_ppm = 100.0;
    c.concLowEnabled = true;
    c.concLow_ppm = 10.0;
    c.concConsecutive = consecutive;
    c.lockEnabled = false;
    c.acqEnabled = false;
    return c;
}

FitSample fit(bool valid, double snr, double conc, double concK, bool fixed = true)
{
    FitSample s;
    s.valid = valid;
    s.snr = snr;
    s.fixedWavelength = fixed;
    s.conc_ppm = conc;
    s.concKalman_ppm = concK;
    return s;
}

void testReceivedCount()
{
    std::printf("[接收计数 → 采集中断]\n");
    Feed f;
    check(f.setConfig(acqOnly(), ConcSource::Kalman, 0), "设置配置");
    f.setRunning(true, 0);
    check(f.running(), "运行状态转给 Monitor");

    // 计数持续增长：不报警
    for (int i = 1; i <= 10; ++i) {
        f.onReceivedCount(static_cast<uint64_t>(i) * 100, i * 500);
        f.tick(i * 500);
    }
    check(!f.monitor().active(Kind::Acquisition), "接收计数在增长时不报采集中断");

    // 计数不再变化：超过 3 s 报警
    for (int t = 5500; t <= 8000; t += 500) {
        f.onReceivedCount(1000, t);
        f.tick(t);
    }
    check(!f.monitor().active(Kind::Acquisition), "计数不变 3 s 以内不报警");
    f.onReceivedCount(1000, 8500);
    f.tick(8500);
    check(f.monitor().active(Kind::Acquisition), "计数不变超过 3 s 报采集中断");
    std::vector<Event> ev = f.takeEvents();
    check(ev.size() == 1 && ev[0].raised && contains(ev[0].message, "3 s"), "产生一条采集中断事件");

    f.onReceivedCount(1001, 9000);
    check(!f.monitor().active(Kind::Acquisition), "计数重新增长后恢复");
    ev = f.takeEvents();
    check(ev.size() == 1 && !ev[0].raised, "产生一条恢复事件");

    // 停止后再开始：引擎统计从 0 重新计数
    f.setRunning(false, 9500);
    f.onReceivedCount(1001, 9600);
    f.setRunning(true, 10000);
    f.onReceivedCount(0, 10500);  // 新一次采集还没收到数据
    f.tick(13000);
    check(!f.monitor().active(Kind::Acquisition), "新采集开始后 3 s 以内不报警");
    f.onReceivedCount(0, 13500);
    f.tick(13500);
    check(f.monitor().active(Kind::Acquisition), "新采集一直没有数据（计数为 0）报采集中断");
    f.takeEvents();
    f.onReceivedCount(5, 14000);
    check(!f.monitor().active(Kind::Acquisition), "新采集收到数据后恢复");
    f.takeEvents();

    // 统计来自上一次采集（比当前基准小但大于 0）也算收到数据：例如开始采集前后统计的先后次序
    Feed g;
    g.setConfig(acqOnly(), ConcSource::Kalman, 0);
    g.setRunning(true, 0);
    g.onReceivedCount(500, 1000);
    g.onReceivedCount(20, 2000);  // 引擎重新计数
    g.tick(4500);
    check(!g.monitor().active(Kind::Acquisition), "计数变小但大于 0 视为收到数据");
    g.onReceivedCount(0, 5000);   // 回到 0 不算数据
    g.tick(5100);
    check(g.monitor().active(Kind::Acquisition), "计数回到 0 不算收到数据");
}

void testChannelOpenHeld()
{
    std::printf("[通道断路：计数增长不算恢复]\n");
    Feed f;
    check(f.setConfig(acqOnly(), ConcSource::Kalman, 0), "设置配置");
    f.setRunning(true, 0);
    f.onReceivedCount(100, 500);
    f.onFault(FaultCode::ChannelOpen, "无衰荡信号", 1000);
    check(f.monitor().active(Kind::Acquisition) && f.noSignal(), "断路立即报采集中断并进入无信号状态");
    std::vector<Event> ev = f.takeEvents();
    check(ev.size() == 1 && ev[0].raised, "一条报警事件");
    f.monitor().acknowledge(Kind::Acquisition);

    // 断路期间采集卡仍在送平直波形：计数持续增长，引擎每 5 s 再报一次无信号
    for (int t = 1500; t <= 20000; t += 500) {
        f.onReceivedCount(static_cast<uint64_t>(t), t);
        if (t % 5000 == 0)
            f.onFault(FaultCode::ChannelOpen, "无衰荡信号", t);
        f.tick(t);
    }
    check(f.monitor().active(Kind::Acquisition), "断路期间计数增长不清除报警");
    check(f.takeEvents().empty(), "断路期间不反复产生“报警→恢复”事件");
    check(f.monitor().acknowledged(Kind::Acquisition) && !f.monitor().soundOn(), "确认消音保持有效");

    // 信号回来：有拟合结果后退出无信号状态并恢复
    f.onFit(fit(true, 100, 0, 0), false, 20500);
    check(!f.noSignal() && !f.monitor().active(Kind::Acquisition), "再有拟合结果后恢复");
    ev = f.takeEvents();
    check(ev.size() == 1 && !ev[0].raised, "一条恢复事件");
    f.onReceivedCount(30000, 21000);
    f.tick(23000);
    check(!f.monitor().active(Kind::Acquisition), "恢复后计数增长重新算收到数据");

    // 重新开始采集退出无信号状态
    f.onFault(FaultCode::ChannelOpen, "", 24000);
    check(f.noSignal(), "再次断路");
    f.setRunning(false, 24500);
    f.setRunning(true, 25000);
    check(!f.noSignal(), "重新开始采集退出无信号状态");
    f.takeEvents();

    // 复位报警：报警清除，但信号仍没有时计数增长仍不算数据，超时后再报采集中断
    f.onFault(FaultCode::ChannelOpen, "", 25500);
    f.monitor().reset(26000);
    check(f.noSignal() && !f.monitor().active(Kind::Acquisition), "复位清除报警，无信号状态保留");
    f.takeEvents();
    f.onReceivedCount(10, 26500);
    f.onReceivedCount(20, 28000);
    f.tick(28000);
    check(!f.monitor().active(Kind::Acquisition), "复位后无数据超时以内不报警");
    f.onReceivedCount(30, 29500);
    f.tick(29500);
    check(f.monitor().active(Kind::Acquisition), "复位后信号仍没有，超时再报采集中断");
    f.onFit(fit(true, 100, 0, 0), false, 30000);
    check(!f.noSignal() && !f.monitor().active(Kind::Acquisition), "信号回来后恢复");

    // 其他故障不进入无信号状态；采集中断报警关闭或未运行时也不进入
    Feed g;
    g.setConfig(acqOnly(), ConcSource::Kalman, 0);
    g.setRunning(true, 0);
    g.onFault(FaultCode::TriggerLost, "", 100);
    check(!g.noSignal(), "触发丢失不进入无信号状态");
    g.onReceivedCount(5, 200);
    check(!g.monitor().active(Kind::Acquisition), "触发恢复后计数增长清除报警");
    Config off = acqOnly();
    off.acqEnabled = false;
    g.setConfig(off, ConcSource::Kalman, 300);
    g.onFault(FaultCode::ChannelOpen, "", 400);
    check(!g.noSignal(), "采集中断报警关闭时不进入无信号状态");
    g.setConfig(acqOnly(), ConcSource::Kalman, 500);
    g.onFault(FaultCode::ChannelOpen, "", 600);
    check(g.noSignal(), "重新开启后断路进入无信号状态");
    g.setConfig(off, ConcSource::Kalman, 700);
    check(!g.noSignal(), "关闭采集中断报警时退出无信号状态");
}

// 模拟 CrdsEngineQt::drain：一批拟合结果和故障（各带“放进缓冲时已有的拟合条数”）按产生顺序交给 Feed
struct BatchFault {
    FaultCode code;
    size_t rowsBefore;
};

void deliverBatch(Feed &f, const std::vector<FitSample> &rows, const std::vector<BatchFault> &faults, int64_t nowMs)
{
    emitInOrder(
        rows.size(), faults.size(), [&faults](size_t i) { return faults[i].rowsBefore; },
        [&](size_t b, size_t e) {
            for (size_t k = b; k < e; ++k)
                f.onFit(rows[k], false, nowMs);
        },
        [&](size_t i) { f.onFault(faults[i].code, "无衰荡信号", nowMs); });
}

void testEmitInOrder()
{
    std::printf("[同一批拟合与故障按产生顺序送达]\n");
    std::string seq;
    auto run = [&seq](size_t rowCount, const std::vector<size_t> &before) {
        seq.clear();
        emitInOrder(
            rowCount, before.size(), [&before](size_t i) { return before[i]; },
            [&seq](size_t b, size_t e) { seq += "R" + std::to_string(b) + "-" + std::to_string(e) + " "; },
            [&seq](size_t i) { seq += "E" + std::to_string(i) + " "; });
        return seq;
    };
    check(run(5, {}) == "R0-5 ", "没有故障：整批一次发送");
    check(run(0, {0, 0}) == "E0 E1 ", "没有拟合：只发故障");
    check(run(5, {0, 2, 2, 7}) == "E0 R0-2 E1 E2 R2-5 E3 ", "按位置分段交错；位置超出条数时按条数处理");
    check(run(4, {3, 1}) == "R0-3 E0 E1 R3-4 ", "位置比前一个小时视为相同，不重发");
    check(run(3, {3}) == "R0-3 E0 ", "故障在最后：不发空段");

    // Codex 审查 #73：断路前的旧拟合和断路故障在同一批取出，旧拟合不能解除无信号状态
    Feed f;
    check(f.setConfig(acqOnly(), ConcSource::Kalman, 0), "设置配置");
    f.setRunning(true, 0);
    f.onReceivedCount(100, 500);
    deliverBatch(f, {fit(true, 100, 0, 0), fit(true, 100, 0, 0)}, {{FaultCode::ChannelOpen, 2}}, 1000);
    check(f.noSignal() && f.monitor().active(Kind::Acquisition), "同一批里先拟合后断路：保持无信号状态和采集中断报警");
    std::vector<Event> ev = f.takeEvents();
    check(ev.size() == 1 && ev[0].raised, "只有一条报警事件，没有被旧拟合恢复");
    for (int t = 1500; t <= 6000; t += 500) {
        f.onReceivedCount(static_cast<uint64_t>(t), t);
        f.tick(t);
    }
    check(f.monitor().active(Kind::Acquisition) && f.takeEvents().empty(), "之后平直波形的计数增长不清除报警");

    // 同一批里先断路、后有新拟合：信号确实回来了，恢复
    deliverBatch(f, {fit(true, 100, 0, 0)}, {{FaultCode::ChannelOpen, 0}}, 6500);
    check(!f.noSignal() && !f.monitor().active(Kind::Acquisition), "同一批里断路之后的新拟合判定恢复");
    ev = f.takeEvents();
    check(ev.size() == 1 && !ev[0].raised, "一条恢复事件");
}

void testFitQuality()
{
    std::printf("[拟合 → 光路失锁]\n");
    Feed f;
    Config c;
    c.lockEnabled = true;
    c.snrThreshold = 50.0;
    c.lockBadFits = 3;
    c.lockRecoverFits = 2;
    c.acqEnabled = true;
    f.setConfig(c, ConcSource::Kalman, 0);
    f.setRunning(true, 0);
    f.onFit(fit(true, 10, 0, 0), false, 10);
    f.onFit(fit(false, 100, 0, 0), false, 20);
    check(!f.monitor().active(Kind::OpticalLock), "2 次不合格还不报警");
    f.onFit(fit(true, 20, 0, 0, false), false, 30);
    check(f.monitor().active(Kind::OpticalLock), "连续 3 次不合格（含扫描模式的拟合）报光路失锁");
    f.onFit(fit(true, 80, 0, 0), false, 40);
    f.onFit(fit(true, 80, 0, 0), false, 50);
    check(!f.monitor().active(Kind::OpticalLock), "连续 2 次合格恢复");
    f.tick(3000);
    check(!f.monitor().active(Kind::Acquisition), "拟合也算收到数据，不报采集中断");
}

void testConcentrationFixed()
{
    std::printf("[固定波长的浓度]\n");
    // 卡尔曼浓度（缺省）
    Feed k;
    k.setConfig(concOnly(), ConcSource::Kalman, 0);
    k.setRunning(true, 0);
    k.onFit(fit(true, 100, 500, 50), true, 1);
    k.onFit(fit(true, 100, 500, 50), true, 2);
    check(!k.monitor().active(Kind::Concentration), "卡尔曼来源：未平滑浓度超限但平滑后正常，不报警");
    k.onFit(fit(true, 100, 50, 150), true, 3);
    k.onFit(fit(true, 100, 50, 150.5), true, 4);
    check(k.monitor().active(Kind::Concentration), "卡尔曼来源：平滑后浓度连续超上限报警");
    std::vector<Event> ev = k.takeEvents();
    check(ev.size() == 1 && ev[0].value == 150.5, "事件里是卡尔曼浓度");

    // 未平滑浓度
    Feed r;
    r.setConfig(concOnly(), ConcSource::Raw, 0);
    check(r.concSource() == ConcSource::Raw, "浓度来源可设置");
    r.setRunning(true, 0);
    r.onFit(fit(true, 100, 5, 50), true, 1);
    r.onFit(fit(true, 100, 4, 50), true, 2);
    check(r.monitor().active(Kind::Concentration), "未平滑来源：未平滑浓度连续低于下限报警");
    ev = r.takeEvents();
    check(ev.size() == 1 && ev[0].value == 4 && contains(ev[0].message, "低于下限"), "事件里是未平滑浓度");

    // 未通过 R² 的拟合不参与浓度判定（也不打断计数）
    Feed v;
    v.setConfig(concOnly(), ConcSource::Raw, 0);
    v.setRunning(true, 0);
    v.onFit(fit(true, 100, 500, 0), true, 1);
    v.onFit(fit(false, 100, 50, 0), true, 2);
    v.onFit(fit(false, 100, 900, 0), true, 3);
    check(!v.monitor().active(Kind::Concentration), "未通过 R² 的拟合不算超限点");
    v.onFit(fit(true, 100, 500, 0), true, 4);
    check(v.monitor().active(Kind::Concentration), "未通过 R² 的拟合不打断连续计数");

    // τ0 未标定 / 空腔标定中：浓度为 0，不判定
    Feed u;
    u.setConfig(concOnly(1), ConcSource::Raw, 0);
    u.setRunning(true, 0);
    for (int i = 0; i < 5; ++i)
        u.onFit(fit(true, 100, 0, 0), false, i);
    check(!u.monitor().active(Kind::Concentration), "浓度不可用时（τ0 未标定）0 ppm 不报低于下限");

    // 扫描模式的单次拟合不做浓度判定
    Feed s;
    s.setConfig(concOnly(1), ConcSource::Raw, 0);
    s.setRunning(true, 0);
    s.onFit(fit(true, 100, 900, 900, false), true, 1);
    check(!s.monitor().active(Kind::Concentration), "扫描模式的单次拟合浓度不判超限");
}

void testConcentrationSpectrum()
{
    std::printf("[扫描模式的周期浓度]\n");
    Feed k;
    k.setConfig(concOnly(), ConcSource::Kalman, 0);
    k.setRunning(true, 0);
    k.onSpectrum(500, 50, true, 1);
    k.onSpectrum(500, 50, true, 2);
    check(!k.monitor().active(Kind::Concentration), "卡尔曼来源用平滑后的周期浓度");
    k.onSpectrum(50, 200, true, 3);
    k.onSpectrum(50, 200, true, 4);
    check(k.monitor().active(Kind::Concentration), "平滑后的周期浓度连续超限报警");

    Feed r;
    r.setConfig(concOnly(), ConcSource::Raw, 0);
    r.setRunning(true, 0);
    r.onSpectrum(500, 50, true, 1);
    r.onSpectrum(500, 50, true, 2);
    check(r.monitor().active(Kind::Concentration), "未平滑来源用本周期浓度");

    Feed u;
    u.setConfig(concOnly(1), ConcSource::Raw, 0);
    u.setRunning(true, 0);
    u.onSpectrum(0, 0, false, 1);
    check(!u.monitor().active(Kind::Concentration), "浓度不可用时周期浓度不判定");
}

void testFaults()
{
    std::printf("[故障转发与弹窗去重]\n");
    Feed f;
    Config c;  // 缺省：光路失锁、采集中断开启
    f.setConfig(c, ConcSource::Kalman, 0);
    f.setRunning(true, 0);
    check(f.coversFault(FaultCode::DeviceLost) && f.coversFault(FaultCode::TriggerLost)
              && f.coversFault(FaultCode::ChannelOpen),
          "采集中断报警开启时，掉线 / 触发丢失 / 断路由报警提示");
    check(f.coversFault(FaultCode::LowSnr), "光路失锁报警开启时，低 SNR 由报警提示");
    check(!f.coversFault(FaultCode::QueueOverflow) && !f.coversFault(FaultCode::SampleRateOutOfRange)
              && !f.coversFault(FaultCode::ClockError),
          "其他故障仍由原来的弹窗提示");
    f.onFault(FaultCode::DeviceLost, "Dev1", 5);
    check(f.monitor().active(Kind::Acquisition), "掉线转给 Monitor，立即报采集中断");
    std::vector<Event> ev = f.takeEvents();
    check(ev.size() == 1 && contains(ev[0].message, "Dev1"), "事件带驱动详情");

    Config off;
    off.acqEnabled = false;
    off.lockEnabled = false;
    f.setConfig(off, ConcSource::Kalman, 10);
    check(!f.coversFault(FaultCode::DeviceLost) && !f.coversFault(FaultCode::LowSnr),
          "报警关闭时故障仍按原来的方式弹窗");
    check(!f.monitor().active(Kind::Acquisition), "关闭采集中断报警时已有报警恢复");
}

void testStatusText()
{
    std::printf("[状态文字]\n");
    Feed f;
    Config c = concOnly(1);
    c.acqEnabled = true;
    f.setConfig(c, ConcSource::Raw, 0);
    f.setRunning(true, 0);
    check(f.statusText() == "无报警", "没有报警时显示“无报警”");
    f.onFit(fit(true, 100, 500, 0), true, 1);
    check(f.statusText() == "报警：浓度超限", "一类报警");
    f.onFault(FaultCode::ChannelOpen, "", 2);
    check(f.statusText() == "报警：浓度超限、采集中断", "两类报警按类别顺序列出");
    f.monitor().acknowledge(Kind::Concentration);
    check(f.statusText() == "报警：浓度超限（已确认）、采集中断", "已确认的类别标注“已确认”");
    f.monitor().reset(3);
    check(f.statusText() == "无报警", "复位后回到“无报警”");
}

void testConfig()
{
    std::printf("[配置校验]\n");
    Feed f;
    std::string err;
    check(f.setConfig(concOnly(), ConcSource::Raw, 0, &err), "合法配置可以设置");
    Config bad = concOnly();
    bad.concHigh_ppm = 5.0;  // 上限小于下限
    err.clear();
    check(!f.setConfig(bad, ConcSource::Kalman, 0, &err) && contains(err, "上限"), "不合法配置被拒绝并给出原因");
    check(f.concSource() == ConcSource::Raw && f.monitor().config().concHigh_ppm == 100.0,
          "不合法配置时浓度来源和阈值都不变");
    err.clear();
    check(!f.setConfig(concOnly(), static_cast<ConcSource>(7), 0, &err) && contains(err, "来源"),
          "无效的浓度来源被拒绝");
    check(f.concSource() == ConcSource::Raw, "无效的浓度来源不生效");
}

} // namespace

int main()
{
    testReceivedCount();
    testChannelOpenHeld();
    testEmitInOrder();
    testFitQuality();
    testConcentrationFixed();
    testConcentrationSpectrum();
    testFaults();
    testStatusText();
    testConfig();
    std::printf("%d 项检查，%d 项失败\n", g_checks, g_failed);
    return g_failed == 0 ? 0 : 1;
}
