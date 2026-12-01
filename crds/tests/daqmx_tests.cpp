// NI-DAQmx 采集卡（样机 PCIe-6363）测试：用假驱动函数表模拟设备，CI 上即可运行（方案 004 S2.1/S2.2）。
#include "../src/acq/DaqmxApi.h"
#include "../src/acq/DaqmxDigitizer.h"
#include "../src/algo/ExpFit.h"
#include "../src/engine/CrdsEngine.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdint>
#include <cstring>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

using namespace crds;
namespace dq = crds::daqmx;

namespace {

int g_failed = 0;
int g_checks = 0;

#define CHECK(cond, ...)                                                                      \
    do {                                                                                      \
        ++g_checks;                                                                           \
        if (!(cond)) {                                                                        \
            ++g_failed;                                                                       \
            std::printf("  FAIL %s:%d: %s | ", __FILE__, __LINE__, #cond);                    \
            std::printf(__VA_ARGS__);                                                         \
            std::printf("\n");                                                                \
        }                                                                                     \
    } while (0)

void run(const char *name, const std::function<void()> &f)
{
    const int before = g_failed;
    f();
    std::printf("[%s] %s\n", g_failed == before ? " OK " : "FAIL", name);
}

// 轮询等待条件成立（最长 5 s）；避免依赖固定 sleep，Windows 计时粒度约 15 ms
bool waitFor(const std::function<bool()> &cond, int ms = 5000)
{
    const auto end = std::chrono::steady_clock::now() + std::chrono::milliseconds(ms);
    while (!cond()) {
        if (std::chrono::steady_clock::now() > end)
            return false;
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
    return true;
}

// ---------------- 假驱动 ----------------
struct Fake {
    std::mutex mu;
    std::string devNames = "Dev1, Dev2";
    std::string product1 = "PCIe-6363", product2 = "PCIe-6363";
    dq::uInt32 serial1 = 0x1A2B3C4D, serial2 = 0x01020304;
    dq::int32 selfTestRc = 0;

    // 记录调用
    std::vector<std::string> channels;
    double reqRate = 0, actualRate = 0;
    dq::uInt64 samps = 0;
    std::string trigSource;
    dq::int32 trigEdge = 0;
    bool retrig = false;
    int created = 0, cleared = 0, started = 0;

    // 读行为
    enum Mode { Decay, Timeout, Lost, Flat } mode = Decay;
    double tau = 30e-6, amp = 2.0, base = 0.01;
    int lostAfterReads = -1;  // >=0：读到第 n 次后报掉线
    std::atomic<int> reads{0};
    double rateQuantum = 0;   // >0：实际采样率按 20 MHz / 整数 量化（模拟驱动就近取值）
    int chunk = 0;            // >0：每次最多返回 chunk 点并报超时（模拟记录采集时间长于读超时）
    int pos = 0;              // 当前记录已送出的点数（部分读取时续上波形）
    int requestedMax = 0;     // 驱动收到过的最大请求点数
};
Fake *g = nullptr;
dq::int32 g_lastError = 0;

dq::int32 fCreateTask(const char *, dq::TaskHandle *t)
{
    ++g->created;
    *t = reinterpret_cast<dq::TaskHandle>(static_cast<intptr_t>(0x1000 + g->created));
    g->channels.clear();
    return 0;
}
dq::int32 fClearTask(dq::TaskHandle) { ++g->cleared; return 0; }
dq::int32 fStartTask(dq::TaskHandle) { ++g->started; return 0; }
dq::int32 fStopTask(dq::TaskHandle) { return 0; }
dq::int32 fCreateAIVoltageChan(dq::TaskHandle, const char *ch, const char *, dq::int32, dq::float64, dq::float64,
                               dq::int32 units, const char *)
{
    if (units != dq::Val_Volts)
        return -1;
    g->channels.emplace_back(ch);
    return 0;
}
dq::int32 fCfgSampClkTiming(dq::TaskHandle, const char *, dq::float64 rate, dq::int32, dq::int32 mode, dq::uInt64 n)
{
    if (mode != dq::Val_FiniteSamps)
        return -1;
    g->reqRate = rate;
    g->samps = n;
    g->pos = 0;
    if (g->rateQuantum > 0) {
        const double div = std::round(g->rateQuantum / rate);
        g->actualRate = g->rateQuantum / std::max(1.0, div);
    } else {
        g->actualRate = rate;
    }
    return 0;
}
dq::int32 fCfgDigEdgeStartTrig(dq::TaskHandle, const char *src, dq::int32 edge)
{
    g->trigSource = src;
    g->trigEdge = edge;
    return 0;
}
dq::int32 fSetRetrig(dq::TaskHandle, dq::bool32 v) { g->retrig = v != 0; return 0; }
dq::int32 fGetSampClkRate(dq::TaskHandle, dq::float64 *v) { *v = g->actualRate; return 0; }
dq::int32 fRead(dq::TaskHandle, dq::int32 n, dq::float64 timeout, dq::bool32 fill, dq::float64 *buf,
                dq::uInt32 size, dq::int32 *got, dq::bool32 *)
{
    const int k = g->reads.fetch_add(1);
    *got = 0;
    g->requestedMax = std::max(g->requestedMax, static_cast<int>(n));
    if (fill != dq::Val_GroupByScanNumber)
        return -1;  // 实现约定按扫描交错读取
    if (g->lostAfterReads >= 0 && k >= g->lostAfterReads)
        return g_lastError = dq::Err_DeviceNotAvailable;
    if (g->mode == Fake::Lost)
        return g_lastError = dq::Err_DeviceNotAvailable;
    if (g->mode == Fake::Timeout) {
        std::this_thread::sleep_for(std::chrono::milliseconds(static_cast<int>(timeout * 1000 / 20)));
        return g_lastError = dq::Err_SamplesNotYetAvailable;
    }
    const int nch = static_cast<int>(size) / n;
    const int recLen = static_cast<int>(g->samps);
    const double dt = 1.0 / g->actualRate;
    int m = n;
    if (g->chunk > 0)
        m = std::min(m, g->chunk);
    m = std::min(m, recLen - g->pos);  // 一次读取不会越过本条记录
    for (int i = 0; i < m; ++i) {
        const int j = g->pos + i;
        buf[i * nch] = g->mode == Fake::Flat ? 0.0 : g->amp * std::exp(-j * dt / g->tau) + g->base;
        if (nch > 1)
            buf[i * nch + 1] = j < 20 ? 3.3 : 0.0;  // TTL 波形
    }
    g->pos += m;
    if (g->pos >= recLen)
        g->pos = 0;
    *got = m;
    std::this_thread::yield();
    if (m < n)
        return g_lastError = dq::Err_SamplesNotYetAvailable;  // 部分读取：超时但已消耗样本
    return 0;
}
dq::int32 fErrInfo(char *buf, dq::uInt32 size)
{
    std::snprintf(buf, size, "假驱动错误 %d", g_lastError);
    return 0;
}
dq::int32 fSysDevNames(char *buf, dq::uInt32 size)
{
    std::snprintf(buf, size, "%s", g->devNames.c_str());
    return 0;
}
dq::int32 fProduct(const char *dev, char *buf, dq::uInt32 size)
{
    std::snprintf(buf, size, "%s", std::strcmp(dev, "Dev1") == 0 ? g->product1.c_str() : g->product2.c_str());
    return 0;
}
dq::int32 fSerial(const char *dev, dq::uInt32 *v)
{
    *v = std::strcmp(dev, "Dev1") == 0 ? g->serial1 : g->serial2;
    return 0;
}
dq::int32 fSelfTest(const char *) { return g->selfTestRc; }
dq::int32 fReset(const char *) { return 0; }

dq::Api fakeApi()
{
    dq::Api a;
    a.CreateTask = fCreateTask;
    a.ClearTask = fClearTask;
    a.StartTask = fStartTask;
    a.StopTask = fStopTask;
    a.CreateAIVoltageChan = fCreateAIVoltageChan;
    a.CfgSampClkTiming = fCfgSampClkTiming;
    a.CfgDigEdgeStartTrig = fCfgDigEdgeStartTrig;
    a.SetStartTrigRetriggerable = fSetRetrig;
    a.GetSampClkRate = fGetSampClkRate;
    a.ReadAnalogF64 = fRead;
    a.GetExtendedErrorInfo = fErrInfo;
    a.GetSysDevNames = fSysDevNames;
    a.GetDevProductType = fProduct;
    a.GetDevSerialNum = fSerial;
    a.SelfTestDevice = fSelfTest;
    a.ResetDevice = fReset;
    return a;
}

AcqConfig cfg6363()
{
    AcqConfig c;
    c.sampleRate = 2e6;     // 6363 单通道上限
    c.recordLength = 400;   // 200 µs ≈ 6.7 τ
    c.preTrigger = 0;
    c.averages = 1;
    c.edge = TriggerEdge::Falling;
    return c;
}

} // namespace

int main()
{
    std::printf("CRDS NI-DAQmx tests\n");
    const dq::Api api = fakeApi();

    run("驱动库加载失败时给出原因，不崩溃", [] {
        dq::Library lib;
        std::string err;
        CHECK(!lib.load("/nonexistent/libnidaqmx.so", &err), "不应加载成功");
        CHECK(err.find("libnidaqmx") != std::string::npos, "err=%s", err.c_str());
        CHECK(!lib.loaded(), "loaded 应为 false");
        CHECK(!dq::Api().complete(), "空函数表应不完整");
    });

    run("设备名列表解析", [] {
        const auto v = dq::splitDeviceNames(" Dev1, Dev2 ,PXI1Slot3,");
        CHECK(v.size() == 3 && v[0] == "Dev1" && v[1] == "Dev2" && v[2] == "PXI1Slot3", "n=%zu", v.size());
        CHECK(dq::splitDeviceNames("").empty(), "空串");
    });

    run("按序列号选卡（十六进制 / 0x / 十进制 / 默认第一张 / 不存在）", [&] {
        Fake f;
        g = &f;
        {
            DaqmxDigitizer d(&api);
            std::string err;
            CHECK(d.open("", &err) && d.deviceName() == "Dev1", "默认：%s", err.c_str());
        }
        {
            DaqmxDigitizer d(&api);
            std::string err;
            CHECK(d.open("1020304", &err) && d.deviceName() == "Dev2", "十六进制：%s", err.c_str());
        }
        {
            DaqmxDigitizer d(&api);
            std::string err;
            CHECK(d.open("0x1a2b3c4d", &err) && d.deviceName() == "Dev1", "0x：%s", err.c_str());
        }
        {
            DaqmxDigitizer d(&api);
            std::string err;
            CHECK(d.open(std::to_string(0x01020304u), &err) && d.deviceName() == "Dev2", "十进制：%s", err.c_str());
            CHECK(d.model().find("PCIe-6363") != std::string::npos, "model=%s", d.model().c_str());
        }
        {
            DaqmxDigitizer d(&api);
            std::string err;
            CHECK(!d.open("DEADBEEF", &err), "不存在的序列号应失败");
            CHECK(err.find("Dev1") != std::string::npos, "错误信息应列出现有设备：%s", err.c_str());
        }
        f.devNames = "";
        {
            DaqmxDigitizer d(&api);
            std::string err;
            CHECK(!d.open("", &err), "无设备应失败");
        }
    });

    run("序列号：0x 只按十六进制；无前缀同时匹配两张卡时报歧义", [&] {
        Fake f;
        g = &f;
        f.serial1 = 16;  // 0x10
        f.serial2 = 10;  // 0xA
        {
            DaqmxDigitizer d(&api);
            std::string err;
            CHECK(d.open("0x10", &err) && d.deviceName() == "Dev1", "0x10 应选 Dev1：%s", err.c_str());
        }
        {
            DaqmxDigitizer d(&api);
            std::string err;
            CHECK(d.open("0xa", &err) && d.deviceName() == "Dev2", "0xa 应选 Dev2：%s", err.c_str());
        }
        {
            DaqmxDigitizer d(&api);
            std::string err;
            CHECK(!d.open("10", &err), "10 同时匹配 0x10 与十进制 10，应报歧义");
            CHECK(err.find("歧义") != std::string::npos, "err=%s", err.c_str());
        }
        {
            DaqmxDigitizer d(&api);
            std::string err;
            CHECK(d.open("16", &err) && d.deviceName() == "Dev1", "16 只匹配十进制 Dev1：%s", err.c_str());
        }
        {
            DaqmxDigitizer d(&api);
            std::string err;
            CHECK(!d.open("0x16", &err), "0x16 不存在，不能回退到十进制");
        }
    });

    run("部分读取：超时带回的样本累计成整条记录，不丢、不拼接、不误报触发丢失", [&] {
        Fake f;
        g = &f;
        f.chunk = 150;  // 400 点的记录分 3 次读到，前两次报超时
        DaqmxOptions o;
        o.acquireTtl = true;
        o.readTimeoutS = 0.05;
        o.triggerLostAfterTimeouts = 1;
        DaqmxDigitizer d(&api, o);
        std::string err;
        AcqConfig c = cfg6363();
        c.sampleRate = 0.5e6;
        CHECK(d.open("", &err) && d.configure(c, &err), "%s", err.c_str());
        std::mutex mu;
        std::vector<Record> recs;
        std::vector<FaultCode> faults;
        d.setCallbacks([&](Record &&r) {
            std::lock_guard<std::mutex> lk(mu);
            recs.push_back(std::move(r));
        }, [&](FaultCode fc, const std::string &) {
            std::lock_guard<std::mutex> lk(mu);
            faults.push_back(fc);
        });
        CHECK(d.start(), "start");
        waitFor([&] { std::lock_guard<std::mutex> lk(mu); return recs.size() >= 5; });
        d.stop();
        std::lock_guard<std::mutex> lk(mu);
        CHECK(recs.size() >= 5, "records=%zu", recs.size());
        CHECK(faults.empty(), "不应报故障，faults=%zu", faults.size());
        CHECK(f.requestedMax <= 400, "请求点数不应超过一条记录：%d", f.requestedMax);
        bool shapeOk = true;
        const double dt = 1.0 / 0.5e6;
        for (const Record &r : recs) {
            if (r.signal.size() != 400 || r.ttl.size() != 400) {
                shapeOk = false;
                break;
            }
            for (int i = 0; i < 400; ++i) {
                const double want = f.amp * std::exp(-i * dt / f.tau) + f.base;
                if (std::fabs(r.signal[static_cast<size_t>(i)] - want) > 1e-5 ||
                    (r.ttl[static_cast<size_t>(i)] > 1.0f) != (i < 20))
                    shapeOk = false;
            }
        }
        CHECK(shapeOk, "每条记录都应是从触发沿开始的完整衰荡");
    });

    run("配置：通道、触发源与边沿、可重触发、有限点数、采样率上限", [&] {
        Fake f;
        g = &f;
        DaqmxDigitizer d(&api);
        std::string err;
        CHECK(d.open("", &err), "%s", err.c_str());
        AcqConfig c = cfg6363();
        CHECK(d.configure(c, &err), "%s", err.c_str());
        CHECK(f.channels.size() == 1 && f.channels[0] == "Dev1/ai0", "channels=%zu", f.channels.size());
        CHECK(f.trigSource == "/Dev1/PFI0", "trig=%s", f.trigSource.c_str());
        CHECK(f.trigEdge == dq::Val_Falling, "edge=%d", f.trigEdge);
        CHECK(f.retrig, "应设为可重触发");
        CHECK(f.samps == 400, "samps=%llu", static_cast<unsigned long long>(f.samps));

        c.edge = TriggerEdge::Rising;
        CHECK(d.configure(c, &err) && f.trigEdge == dq::Val_Rising, "上升沿");

        c.sampleRate = 2.5e6;
        CHECK(!d.configure(c, &err), "超过 2 MS/s 应拒绝");
        CHECK(err.find("2") != std::string::npos, "err=%s", err.c_str());

        DaqmxOptions o;
        o.acquireTtl = true;
        DaqmxDigitizer d2(&api, o);
        CHECK(d2.open("", &err), "%s", err.c_str());
        c.sampleRate = 1e6;
        CHECK(!d2.configure(c, &err), "同时采 TTL 时每路 >0.5 MS/s 应拒绝");
        c.sampleRate = 0.5e6;
        CHECK(d2.configure(c, &err), "%s", err.c_str());
        CHECK(f.channels.size() == 2 && f.channels[1] == "Dev1/ai1", "TTL 通道");
    });

    run("读回实际采样率并用于 dt", [&] {
        Fake f;
        g = &f;
        f.rateQuantum = 20e6;  // 驱动只能取 20 MHz 的整数分频
        DaqmxDigitizer d(&api);
        std::string err;
        CHECK(d.open("", &err), "%s", err.c_str());
        AcqConfig c = cfg6363();
        c.sampleRate = 1.9e6;  // 实际会取 20M/11 ≈ 1.818 MS/s
        CHECK(d.configure(c, &err), "%s", err.c_str());
        CHECK(std::fabs(d.actualSampleRate() - 20e6 / 11) < 1, "actual=%f", d.actualSampleRate());
        std::mutex mu;
        std::vector<Record> recs;
        d.setCallbacks([&](Record &&r) {
            std::lock_guard<std::mutex> lk(mu);
            if (recs.size() < 3)
                recs.push_back(std::move(r));
        }, nullptr);
        CHECK(d.start(), "start");
        waitFor([&] { std::lock_guard<std::mutex> lk(mu); return !recs.empty(); });
        d.stop();
        CHECK(!recs.empty() && std::fabs(recs[0].dt - 11.0 / 20e6) < 1e-15, "dt=%g", recs.empty() ? 0 : recs[0].dt);
    });

    run("连续采集：记录完整、序号递增、拟合 τ 正确", [&] {
        Fake f;
        g = &f;
        DaqmxDigitizer d(&api);
        std::string err;
        CHECK(d.open("", &err) && d.configure(cfg6363(), &err), "%s", err.c_str());
        std::mutex mu;
        std::vector<Record> recs;
        d.setCallbacks([&](Record &&r) {
            std::lock_guard<std::mutex> lk(mu);
            recs.push_back(std::move(r));
        }, nullptr);
        CHECK(d.start() && d.running(), "start");
        waitFor([&] { std::lock_guard<std::mutex> lk(mu); return recs.size() >= 20; });
        d.stop();
        CHECK(!d.running(), "stop 后不在运行");
        std::lock_guard<std::mutex> lk(mu);
        CHECK(recs.size() >= 20, "records=%zu", recs.size());
        bool seqOk = true;
        for (size_t i = 1; i < recs.size(); ++i)
            seqOk = seqOk && recs[i].seq == recs[i - 1].seq + 1;
        CHECK(seqOk, "序号不连续");
        CHECK(recs[0].signal.size() == 400 && recs[0].ttl.empty() && recs[0].preTrigger == 0, "记录格式");
        const FitResult fr = fitExponential(recs[0].signal.data(), 400, recs[0].dt);
        CHECK(fr.ok && std::fabs(fr.tau / f.tau - 1) < 1e-4, "tau=%.4f us", fr.tau * 1e6);
    });

    run("同时采 TTL 波形：ttl 数组按通道分组取出", [&] {
        Fake f;
        g = &f;
        DaqmxOptions o;
        o.acquireTtl = true;
        DaqmxDigitizer d(&api, o);
        std::string err;
        AcqConfig c = cfg6363();
        c.sampleRate = 0.5e6;
        CHECK(d.open("", &err) && d.configure(c, &err), "%s", err.c_str());
        std::mutex mu;
        std::vector<Record> recs;
        d.setCallbacks([&](Record &&r) {
            std::lock_guard<std::mutex> lk(mu);
            recs.push_back(std::move(r));
        }, nullptr);
        CHECK(d.start(), "start");
        waitFor([&] { std::lock_guard<std::mutex> lk(mu); return !recs.empty(); });
        d.stop();
        std::lock_guard<std::mutex> lk(mu);
        CHECK(!recs.empty() && recs[0].ttl.size() == 400, "ttl size");
        CHECK(!recs.empty() && recs[0].ttl[0] > 3.0f && recs[0].ttl[100] < 0.1f, "ttl 内容");
        CHECK(!recs.empty() && recs[0].signal[0] > 1.9f, "signal 内容");
    });

    run("触发丢失：连续超时报一次 TriggerLost，不停止", [&] {
        Fake f;
        g = &f;
        f.mode = Fake::Timeout;
        DaqmxOptions o;
        o.readTimeoutS = 0.05;
        o.triggerLostAfterTimeouts = 2;
        DaqmxDigitizer d(&api, o);
        std::string err;
        CHECK(d.open("", &err) && d.configure(cfg6363(), &err), "%s", err.c_str());
        std::mutex mu;
        std::vector<FaultCode> faults;
        d.setCallbacks([](Record &&) {}, [&](FaultCode c, const std::string &) {
            std::lock_guard<std::mutex> lk(mu);
            faults.push_back(c);
        });
        CHECK(d.start(), "start");
        waitFor([&] { std::lock_guard<std::mutex> lk(mu); return !faults.empty(); });
        std::this_thread::sleep_for(std::chrono::milliseconds(200));  // 再等一会，确认不重复报
        CHECK(d.running(), "触发丢失时继续等待");
        d.stop();
        std::lock_guard<std::mutex> lk(mu);
        CHECK(faults.size() == 1 && faults[0] == FaultCode::TriggerLost, "faults=%zu", faults.size());
    });

    run("掉线：报 DeviceLost 并停止采集线程", [&] {
        Fake f;
        g = &f;
        f.lostAfterReads = 5;
        DaqmxDigitizer d(&api);
        std::string err;
        CHECK(d.open("", &err) && d.configure(cfg6363(), &err), "%s", err.c_str());
        std::mutex mu;
        std::vector<std::pair<FaultCode, std::string>> faults;
        std::atomic<int> nrec{0};
        d.setCallbacks([&](Record &&) { ++nrec; }, [&](FaultCode c, const std::string &m) {
            std::lock_guard<std::mutex> lk(mu);
            faults.emplace_back(c, m);
        });
        CHECK(d.start(), "start");
        waitFor([&] { return !d.running(); });
        CHECK(!d.running(), "掉线后采集线程应退出");
        d.stop();
        std::lock_guard<std::mutex> lk(mu);
        CHECK(nrec.load() == 5, "掉线前记录数=%d", nrec.load());
        CHECK(faults.size() == 1 && faults[0].first == FaultCode::DeviceLost, "faults=%zu", faults.size());
        CHECK(!faults.empty() && faults[0].second.find("-201003") != std::string::npos, "msg=%s",
              faults.empty() ? "" : faults[0].second.c_str());
    });

    run("自检：正常 / 触发丢失 / 通道断路 / 设备自检失败 / 采样率超限", [&] {
        Fake f;
        g = &f;
        {
            DaqmxDigitizer d(&api);
            const auto it = d.selfTest(cfg6363());
            CHECK(it.size() == 3 && it[0].pass && it[1].pass && it[2].pass, "正常：%s / %s / %s",
                  it[0].detail.c_str(), it[1].detail.c_str(), it[2].detail.c_str());
        }
        f.mode = Fake::Timeout;
        {
            DaqmxOptions o;
            o.readTimeoutS = 0.05;
            DaqmxDigitizer d(&api, o);
            const auto it = d.selfTest(cfg6363());
            CHECK(it[0].pass && !it[2].pass && !it[1].pass, "触发丢失：%s", it[2].detail.c_str());
            CHECK(it[2].detail.find("PFI0") != std::string::npos, "%s", it[2].detail.c_str());
        }
        f.mode = Fake::Flat;
        {
            DaqmxDigitizer d(&api);
            const auto it = d.selfTest(cfg6363());
            CHECK(it[2].pass && !it[1].pass, "断路：%s", it[1].detail.c_str());
        }
        f.mode = Fake::Decay;
        f.selfTestRc = dq::Err_DeviceNotAvailable;
        {
            DaqmxDigitizer d(&api);
            const auto it = d.selfTest(cfg6363());
            CHECK(!it[0].pass && !it[1].pass && !it[2].pass, "设备自检失败应全部不通过");
        }
        f.selfTestRc = 0;
        {
            DaqmxDigitizer d(&api);
            AcqConfig c = cfg6363();
            c.sampleRate = 5e6;
            const auto it = d.selfTest(c);
            CHECK(!it[0].pass, "采样率超限：%s", it[0].detail.c_str());
        }
    });

    run("端到端：DAQmx 采集卡接入引擎，拟合得到 τ", [&] {
        Fake f;
        g = &f;
        CrdsEngine eng;
        auto dig = std::make_unique<DaqmxDigitizer>(&api);
        std::string err;
        CHECK(dig->open("", &err), "%s", err.c_str());
        eng.setDigitizer(std::move(dig));
        ProcParams pp;
        pp.phys.tau0_us = 33.356;
        eng.setParams(pp);
        std::mutex mu;
        std::vector<double> taus;
        CrdsEngine::Callbacks cb;
        cb.row = [&](const FitRow &r) {
            std::lock_guard<std::mutex> lk(mu);
            if (r.valid)
                taus.push_back(r.tau_us);
        };
        eng.setCallbacks(cb);
        AcqConfig c = cfg6363();
        c.averages = 4;
        CHECK(eng.start(c, &err), "start：%s", err.c_str());
        waitFor([&] { std::lock_guard<std::mutex> lk(mu); return taus.size() >= 10; }, 10000);
        eng.stop();
        std::lock_guard<std::mutex> lk(mu);
        CHECK(taus.size() >= 10, "有效拟合=%zu", taus.size());
        CHECK(!taus.empty() && std::fabs(taus[0] / 30.0 - 1) < 0.01, "tau=%.3f us（真值 30）",
              taus.empty() ? 0 : taus[0]);
    });

    std::printf("\n%d 项检查，%d 项失败\n", g_checks, g_failed);
    return g_failed == 0 ? 0 : 1;
}
