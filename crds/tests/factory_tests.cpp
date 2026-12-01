// 采集卡工厂测试（S2.3）：类型键互转、仿真卡创建、NI-DAQmx 按序列号选卡、驱动缺失、
// 驱动函数表的共享所有权（工厂先销毁也不悬空）。用假驱动函数表，无需真卡和 NI 驱动。
#include "acq/DigitizerFactory.h"
#include "acq/SimDigitizer.h"

#include <cstdio>
#include <cstring>
#include <memory>
#include <string>

using namespace crds;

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

bool contains(const std::string &s, const char *part)
{
    return s.find(part) != std::string::npos;
}

// ---- 假驱动：两张 6363，S/N 0x1A2B 与 0x3C4D ----
int g_openTasks = 0;
int g_stopCalls = 0;
int g_fakeTask = 0;

daqmx::int32 fCreateTask(const char *, daqmx::TaskHandle *t)
{
    ++g_openTasks;
    *t = &g_fakeTask;
    return 0;
}
daqmx::int32 fClearTask(daqmx::TaskHandle)
{
    --g_openTasks;
    return 0;
}
daqmx::int32 fStartTask(daqmx::TaskHandle) { return 0; }
daqmx::int32 fStopTask(daqmx::TaskHandle)
{
    ++g_stopCalls;
    return 0;
}
daqmx::int32 fCreateAIVoltageChan(daqmx::TaskHandle, const char *, const char *, daqmx::int32, daqmx::float64,
                                  daqmx::float64, daqmx::int32, const char *)
{
    return 0;
}
daqmx::int32 fCfgSampClkTiming(daqmx::TaskHandle, const char *, daqmx::float64, daqmx::int32, daqmx::int32,
                               daqmx::uInt64)
{
    return 0;
}
daqmx::int32 fCfgDigEdgeStartTrig(daqmx::TaskHandle, const char *, daqmx::int32) { return 0; }
daqmx::int32 fSetRetrig(daqmx::TaskHandle, daqmx::bool32) { return 0; }
daqmx::int32 fGetSampClkRate(daqmx::TaskHandle, daqmx::float64 *r)
{
    *r = 1e6;
    return 0;
}
daqmx::int32 fRead(daqmx::TaskHandle, daqmx::int32, daqmx::float64, daqmx::bool32, daqmx::float64 *, daqmx::uInt32,
                   daqmx::int32 *got, daqmx::bool32 *)
{
    *got = 0;
    return daqmx::Err_SamplesNotYetAvailable;
}
daqmx::int32 fErrInfo(char *buf, daqmx::uInt32 n)
{
    if (n > 0)
        buf[0] = '\0';
    return 0;
}
bool g_noDevices = false;
daqmx::int32 fDevNames(char *buf, daqmx::uInt32 n)
{
    std::snprintf(buf, n, "%s", g_noDevices ? "" : "Dev1, Dev2");
    return 0;
}
daqmx::int32 fProduct(const char *, char *buf, daqmx::uInt32 n)
{
    std::snprintf(buf, n, "%s", "PCIe-6363");
    return 0;
}
daqmx::int32 fSerial(const char *dev, daqmx::uInt32 *sn)
{
    *sn = std::strcmp(dev, "Dev1") == 0 ? 0x1A2Bu : 0x3C4Du;
    return 0;
}
daqmx::int32 fSelfTest(const char *) { return 0; }
daqmx::int32 fReset(const char *) { return 0; }

std::shared_ptr<daqmx::Api> makeFakeApi()
{
    auto a = std::make_shared<daqmx::Api>();
    a->CreateTask = fCreateTask;
    a->ClearTask = fClearTask;
    a->StartTask = fStartTask;
    a->StopTask = fStopTask;
    a->CreateAIVoltageChan = fCreateAIVoltageChan;
    a->CfgSampClkTiming = fCfgSampClkTiming;
    a->CfgDigEdgeStartTrig = fCfgDigEdgeStartTrig;
    a->SetStartTrigRetriggerable = fSetRetrig;
    a->GetSampClkRate = fGetSampClkRate;
    a->ReadAnalogF64 = fRead;
    a->GetExtendedErrorInfo = fErrInfo;
    a->GetSysDevNames = fDevNames;
    a->GetDevProductType = fProduct;
    a->GetDevSerialNum = fSerial;
    a->SelfTestDevice = fSelfTest;
    a->ResetDevice = fReset;
    return a;
}

void testKindKeys()
{
    std::printf("[类型键互转]\n");
    check(std::string(digitizerKindKey(DigitizerKind::Sim)) == "sim", "Sim → sim");
    check(std::string(digitizerKindKey(DigitizerKind::Daqmx)) == "daqmx", "Daqmx → daqmx");
    check(digitizerKindFromKey("sim") == DigitizerKind::Sim, "sim → Sim");
    check(digitizerKindFromKey("daqmx") == DigitizerKind::Daqmx, "daqmx → Daqmx");
    check(digitizerKindFromKey("") == DigitizerKind::Sim, "空字符串回落为仿真卡");
    check(digitizerKindFromKey("niscope") == DigitizerKind::Sim, "未知字符串回落为仿真卡");
}

void testSameChoice()
{
    std::printf("[选择比较]\n");
    DigitizerChoice a, b;
    a.serial = "x";  // 仿真卡忽略序列号
    check(sameDigitizerChoice(a, b), "仿真卡与仿真卡相同");
    b.kind = DigitizerKind::Daqmx;
    check(!sameDigitizerChoice(a, b), "类型不同");
    a.kind = DigitizerKind::Daqmx;
    a.serial.clear();
    check(sameDigitizerChoice(a, b), "NI 卡同配置相同");
    a.serial = "0x1A2B";
    check(!sameDigitizerChoice(a, b), "序列号不同");
    b.serial = "0x1A2B";
    b.daqmx.acquireTtl = true;
    check(!sameDigitizerChoice(a, b), "TTL 波形开关不同");
    a.daqmx.acquireTtl = true;
    a.daqmxLibrary = "/opt/ni/libnidaqmx.so";
    check(!sameDigitizerChoice(a, b), "驱动库路径不同");
}

void testSim()
{
    std::printf("[仿真卡]\n");
    DigitizerFactory f;
    std::string err;
    std::unique_ptr<IDigitizer> d = f.create(DigitizerChoice(), &err);
    check(d != nullptr, "创建成功");
    check(err.empty(), "无错误信息");
    check(d && dynamic_cast<SimDigitizer *>(d.get()) != nullptr, "类型为 SimDigitizer");
    check(d && contains(d->model(), "仿真"), "model() 为仿真卡");
}

void testDaqmxBySerial()
{
    std::printf("[NI-DAQmx 按序列号选卡]\n");
    DigitizerFactory f;
    f.setDaqmxApiForTest(makeFakeApi());

    std::string err;
    const auto devs = f.listDaqmxDevices("", &err);
    check(err.empty(), "枚举无错误");
    check(devs.size() == 2, "枚举到 2 张卡");
    check(devs.size() == 2 && devs[1].serial == 0x3C4Du && devs[1].product == "PCIe-6363", "第 2 张卡型号与序列号");

    DigitizerChoice c;
    c.kind = DigitizerKind::Daqmx;
    c.serial = "0x3C4D";
    std::unique_ptr<IDigitizer> d = f.create(c, &err);
    check(d != nullptr, "按 0x3C4D 打开");
    auto *nd = dynamic_cast<DaqmxDigitizer *>(d.get());
    check(nd && nd->deviceName() == "Dev2", "打开的是 Dev2");
    check(d && contains(d->model(), "PCIe-6363") && contains(d->model(), "3C4D"), "model() 含型号和序列号");

    c.serial.clear();
    err.clear();
    d = f.create(c, &err);
    nd = dynamic_cast<DaqmxDigitizer *>(d.get());
    check(nd && nd->deviceName() == "Dev1", "序列号为空时打开第一张卡");

    c.serial = "0x9999";
    err.clear();
    d = f.create(c, &err);
    check(d == nullptr, "不存在的序列号返回空");
    check(contains(err, "没有序列号为 0x9999"), "错误信息说明序列号不存在");

    c.serial = "0x1A2B";
    c.daqmx.acquireTtl = true;
    err.clear();
    d = f.create(c, &err);
    nd = dynamic_cast<DaqmxDigitizer *>(d.get());
    check(nd && nd->maxSampleRate() == 0.5e6, "NI 选项传入采集卡（同时采 TTL 时每路 0.5 MS/s）");

    g_noDevices = true;
    c.serial.clear();
    err.clear();
    d = f.create(c, &err);
    check(d == nullptr && contains(err, "未找到任何 NI-DAQmx 设备"), "没有设备时报错");
    g_noDevices = false;
}

void testDriverMissing()
{
    std::printf("[驱动未安装]\n");
    DigitizerFactory f;
    DigitizerChoice c;
    c.kind = DigitizerKind::Daqmx;
    c.daqmxLibrary = "/nonexistent/crds_no_such_nidaqmx_library";
    std::string err;
    std::unique_ptr<IDigitizer> d = f.create(c, &err);
    check(d == nullptr, "返回空");
    check(contains(err, "无法加载 NI-DAQmx 驱动库"), "错误信息说明驱动库加载失败");

    err.clear();
    const auto devs = f.listDaqmxDevices(c.daqmxLibrary, &err);
    check(devs.empty() && contains(err, "无法加载 NI-DAQmx 驱动库"), "枚举设备也报驱动库加载失败");

    // 失败不影响仿真卡
    err.clear();
    check(f.create(DigitizerChoice(), &err) != nullptr, "驱动缺失时仍可创建仿真卡");
}

void testApiOwnership()
{
    std::printf("[驱动函数表共享所有权]\n");
    std::weak_ptr<daqmx::Api> weak;
    std::unique_ptr<IDigitizer> d;
    g_openTasks = 0;
    {
        auto api = makeFakeApi();
        weak = api;
        auto f = std::make_unique<DigitizerFactory>();
        f->setDaqmxApiForTest(api);
        DigitizerChoice c;
        c.kind = DigitizerKind::Daqmx;
        std::string err;
        d = f->create(c, &err);
        check(d != nullptr, "创建成功");
        AcqConfig cfg;
        cfg.sampleRate = 1e6;
        check(d && d->configure(cfg, &err), "配置成功（建立采集任务）");
        check(g_openTasks == 1, "有 1 个采集任务");
        // 工厂和本地引用都释放后，采集卡仍持有函数表
    }
    check(!weak.expired(), "工厂销毁后函数表仍由采集卡持有");
    const int stopsBefore = g_stopCalls;
    d.reset();  // 析构时 close() 要通过函数表停止并清除任务
    check(g_openTasks == 0, "采集卡析构时清除了采集任务");
    check(g_stopCalls > stopsBefore, "析构时调用了 StopTask");
    check(weak.expired(), "采集卡析构后函数表随之释放");
}

} // namespace

int main()
{
    testKindKeys();
    testSameChoice();
    testSim();
    testDaqmxBySerial();
    testDriverMissing();
    testApiOwnership();
    std::printf("%d 项检查，%d 项失败\n", g_checks, g_failed);
    return g_failed == 0 ? 0 : 1;
}
