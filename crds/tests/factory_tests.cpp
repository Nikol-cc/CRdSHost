// 采集卡工厂测试（S2.3）：类型键互转、仿真卡创建、NI-DAQmx 按序列号选卡、驱动缺失、
// 驱动函数表的共享所有权（工厂先销毁也不悬空）、引擎换卡时的 τ0 与录制保护、τ0 与采集卡关联、
// 驱动安装不完整（-200090）时的错误说明与仿真卡不受影响。
// 用假驱动函数表，无需真卡和 NI 驱动。
#include "acq/DigitizerFactory.h"
#include "acq/SimDigitizer.h"
#include "acq/SimModel.h"
#include "engine/CrdsEngine.h"

#include <cmath>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <memory>
#include <string>
#include <system_error>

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
const char *g_devList = "Dev1, Dev2";  // 枚举到的设备，测试里可改成只有一张卡
daqmx::int32 g_devNamesRc = 0;          // 枚举返回码；负数模拟驱动报错（例如 -200090 驱动安装不完整）
int g_devNamesCalls = 0;                // 枚举被调用的次数：仿真卡路径不应调用驱动
daqmx::int32 fDevNames(char *buf, daqmx::uInt32 n)
{
    ++g_devNamesCalls;
    if (g_devNamesRc < 0) {
        if (n > 0)
            buf[0] = '\0';
        return g_devNamesRc;
    }
    std::snprintf(buf, n, "%s", g_noDevices ? "" : g_devList);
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

// 回归（PR #30 审查 P1）：仿真卡上的 τ0（仿真腔理论值）换到真卡后不能沿用，
// 未标定时不计算吸收系数和浓度
void testSwitchClearsTau0()
{
    std::printf("[换卡清除 τ0]\n");
    SimParams sp;
    sp.spikeProb = 0.0;
    sp.concDriftAmp_ppm = 0.0;
    sp.concWalk_ppm = 0.0;
    const double simTau0 = tau0Seconds(sp) * 1e6;

    CrdsEngine eng;
    FitRow last;
    int rows = 0;
    CrdsEngine::Callbacks cb;
    cb.row = [&](const FitRow &r) {
        last = r;
        ++rows;
    };
    eng.setCallbacks(cb);
    check(eng.setDigitizer(std::make_unique<SimDigitizer>()), "设置仿真卡");
    ProcParams pp;
    pp.phys.tau0_us = simTau0;
    eng.setParams(pp);
    check(eng.stats().tau0_us > 0.0, "仿真卡上 τ0 生效");

    AcqConfig cfg;
    cfg.sampleRate = 10e6;
    cfg.recordLength = 4000;
    cfg.preTrigger = 200;
    SimModel m(sp);
    Record r;
    m.generate(cfg, 0.0, sp.fixedWavenumber, r);
    eng.processForTest(r, 1);
    check(rows == 1 && last.alpha_cm != 0.0 && last.conc_ppm != 0.0, "换卡前：有 τ0 时计算吸收和浓度");

    DigitizerFactory f;
    f.setDaqmxApiForTest(makeFakeApi());
    DigitizerChoice c;
    c.kind = DigitizerKind::Daqmx;
    std::string err;
    std::unique_ptr<IDigitizer> ni = f.create(c, &err);
    check(ni != nullptr, "创建 NI 卡");
    check(eng.setDigitizer(std::move(ni), &err), "停止且未录制时可以换卡");
    check(eng.stats().tau0_us == 0.0, "换卡后缓存的 τ0 清零");
    check(eng.params().phys.tau0_us == 0.0, "换卡后参数里的 τ0 清零");

    pp.phys.tau0_us = 0.0;  // 参数页未标定，重新下发
    eng.setParams(pp);
    check(eng.stats().tau0_us == 0.0, "下发未标定参数后旧 τ0 不会复活");

    eng.processForTest(r, 1);
    check(rows == 2 && last.alpha_cm == 0.0 && last.conc_ppm == 0.0 && last.reflectivity == 0.0,
          "换卡后未标定：不计算吸收、浓度和反射率");

    pp.phys.tau0_us = 40.0;  // 新卡上的真实标定值照常生效
    eng.setParams(pp);
    check(std::fabs(eng.stats().tau0_us - 40.0) < 1e-9, "新卡下发标定值后生效");
}

// 回归（PR #30 审查 P2）：录制中拒绝换卡，录制文件的 digitizer 元数据不会与实际数据来源不符
void testSwitchRefusedWhileRecording()
{
    std::printf("[录制中拒绝换卡]\n");
    namespace fs = std::filesystem;
    const fs::path root = fs::temp_directory_path() / "crds_test_switch_rec";
    std::error_code ec;
    for (auto &e : fs::recursive_directory_iterator(root, ec))
        fs::permissions(e.path(), fs::perms::owner_write, fs::perm_options::add, ec);
    fs::remove_all(root, ec);

    CrdsEngine eng;
    auto sim = std::make_unique<SimDigitizer>();
    IDigitizer *simRaw = sim.get();
    check(eng.setDigitizer(std::move(sim)), "设置仿真卡");
    ProcParams pp;
    pp.phys.tau0_us = 33.0;
    eng.setParams(pp);
    std::string err;
    check(eng.startRecording(root.string(), "switch", &err), "开始录制");
    check(eng.recording(), "recording() 为真");

    DigitizerFactory f;
    f.setDaqmxApiForTest(makeFakeApi());
    DigitizerChoice c;
    c.kind = DigitizerKind::Daqmx;
    err.clear();
    std::unique_ptr<IDigitizer> ni = f.create(c, &err);
    check(ni != nullptr, "创建 NI 卡");
    err.clear();
    check(!eng.setDigitizer(std::move(ni), &err), "录制中换卡被拒绝");
    check(contains(err, "录制中不能更换采集卡"), "错误信息说明原因");
    check(eng.digitizer() == simRaw, "被拒绝时保留原采集卡");
    check(std::fabs(eng.stats().tau0_us - 33.0) < 1e-9, "被拒绝时 τ0 不变");

    eng.stopRecording();
    check(!eng.recording(), "停止录制");
    ni = f.create(c, &err);
    check(eng.setDigitizer(std::move(ni), &err), "停止录制后可以换卡");
    check(eng.digitizer() != simRaw, "已换成新卡");

    for (auto &e : fs::recursive_directory_iterator(root, ec))
        fs::permissions(e.path(), fs::perms::owner_write, fs::perm_options::add, ec);
    fs::remove_all(root, ec);
}

// 回归（PR #30 第 2 轮审查 P2）：空腔 τ0 与标定时的采集卡关联，
// 在 NI 卡 A 上标定的值不能用于 NI 卡 B，来源不明（旧版本保存）的值也不能用于真卡
void testCalibrationKey()
{
    std::printf("[τ0 与采集卡关联]\n");
    DigitizerChoice sim;
    DigitizerChoice a;
    a.kind = DigitizerKind::Daqmx;
    a.serial = "0x1A2B";
    DigitizerChoice a2 = a;
    a2.serial = " 1a2b ";
    DigitizerChoice a3 = a;
    a3.serial = "0x00001A2B";
    a3.daqmx.acquireTtl = true;
    DigitizerChoice b = a;
    b.serial = "0x3C4D";
    DigitizerChoice first = a;
    first.serial.clear();

    check(calibrationKey(sim) == "sim", "仿真卡标识");
    check(calibrationKey(a) == "daqmx:1A2B", "NI 卡标识含规范化的序列号");
    check(calibrationKey(a2) == calibrationKey(a) && calibrationKey(a3) == calibrationKey(a),
          "序列号写法（0x、大小写、前导零、空格）和 TTL 开关不影响标识");
    check(calibrationKey(b) != calibrationKey(a), "不同序列号标识不同");
    check(calibrationKey(first).empty(), "序列号为空（第一张卡）：按选择无法确定身份，标识为空");
    check(calibrationKey(sim) != calibrationKey(a), "仿真卡与 NI 卡标识不同");

    const std::string ka = calibrationKey(a);
    const std::string kb = calibrationKey(b);
    check(tau0AppliesTo(40.0, ka, ka), "同一张卡：τ0 可用");
    check(!tau0AppliesTo(40.0, ka, kb), "A 卡上标定的 τ0 不能用于 B 卡");
    check(!tau0AppliesTo(40.0, "", ka), "没有记录标定采集卡（旧版本保存）：不可用");
    check(!tau0AppliesTo(40.0, "sim", ka), "仿真卡上的值不能用于真卡");
    check(!tau0AppliesTo(0.0, ka, ka), "τ0 = 0（未标定）：不可用");
    check(!tau0AppliesTo(40.0, ka, ""), "当前采集卡标识为空：不可用");

    // 审查场景：A 卡标定 → 参数页改选 B 卡 → 换卡后按标识决定下发的 τ0（工作台 applyParams 的做法）
    CrdsEngine eng;
    DigitizerFactory f;
    f.setDaqmxApiForTest(makeFakeApi());
    std::string err;
    check(eng.setDigitizer(f.create(a, &err), &err), "打开 A 卡（0x1A2B）");
    ProcParams pp;
    pp.phys.tau0_us = 40.0;  // A 卡上的标定值，参数页记下标识 ka
    eng.setParams(pp);
    check(std::fabs(eng.stats().tau0_us - 40.0) < 1e-9, "A 卡上 τ0 生效");
    check(eng.setDigitizer(f.create(b, &err), &err), "换到 B 卡（0x3C4D）");
    pp.phys.tau0_us = tau0AppliesTo(40.0, ka, kb) ? 40.0 : 0.0;
    eng.setParams(pp);
    check(eng.stats().tau0_us == 0.0, "换到 B 卡后不沿用 A 卡的 τ0");
    check(eng.setDigitizer(f.create(a, &err), &err), "换回 A 卡");
    pp.phys.tau0_us = tau0AppliesTo(40.0, ka, ka) ? 40.0 : 0.0;
    eng.setParams(pp);
    check(std::fabs(eng.stats().tau0_us - 40.0) < 1e-9, "换回 A 卡后 A 卡的标定值可用");
}

// 回归（PR #30 第 3 轮审查 P2）：序列号留空时打开的是“当前枚举到的第一张卡”，
// 标定值必须按打开后的实际序列号绑定。A 卡（Dev1）上留空序列号标定后，设备换成 B 卡（Dev2）再启动，
// 选择相同但实际卡不同，τ0 不能沿用
void testCalibrationKeyOfOpenedDevice()
{
    std::printf("[τ0 按实际打开的采集卡绑定]\n");
    check(calibrationKeyOf(nullptr).empty(), "空指针：标识为空");
    SimDigitizer simDev;
    check(calibrationKeyOf(&simDev) == "sim", "仿真卡：sim");

    DigitizerFactory f;
    f.setDaqmxApiForTest(makeFakeApi());
    DigitizerChoice first;
    first.kind = DigitizerKind::Daqmx;  // 序列号留空 = 第一张卡
    DigitizerChoice a = first;
    a.serial = "0x1a2b";
    std::string err;

    // 显式序列号：按选择算的标识与打开后按实际卡算的一致
    std::unique_ptr<IDigitizer> da = f.create(a, &err);
    check(da && calibrationKeyOf(da.get()) == calibrationKey(a), "显式序列号：选择标识与实际卡标识一致");
    check(da && calibrationKeyOf(da.get()) == "daqmx:1A2B", "实际卡标识为 daqmx:1A2B");

    // 第一次运行：只接了 A 卡（Dev1）
    g_devList = "Dev1";
    std::unique_ptr<IDigitizer> d1 = f.create(first, &err);
    const std::string k1 = calibrationKeyOf(d1.get());
    check(d1 && k1 == "daqmx:1A2B", "留空序列号、只有 Dev1：实际卡为 A（daqmx:1A2B）");

    // 第二次运行：设备换成 B 卡（Dev2），参数页的选择不变
    g_devList = "Dev2";
    std::unique_ptr<IDigitizer> d2 = f.create(first, &err);
    const std::string k2 = calibrationKeyOf(d2.get());
    check(d2 && k2 == "daqmx:3C4D", "留空序列号、只有 Dev2：实际卡为 B（daqmx:3C4D）");
    check(k1 != k2, "选择相同、实际卡不同：标识不同");
    check(!tau0AppliesTo(40.0, k1, k2), "A 卡上标定的 τ0 不能用于 B 卡（审查场景）");
    check(tau0AppliesTo(40.0, k1, calibrationKeyOf(d1.get())), "同一张实际卡上可用");
    // 旧的按选择计算的标识（无序列号）不会匹配任何实际卡
    check(!tau0AppliesTo(40.0, calibrationKey(first), k1), "按选择算的空标识不能恢复 τ0");

    // 引擎端到端：A 卡上下发 τ0，换到 B 卡后工作台按实际卡标识决定下发值
    CrdsEngine eng;
    g_devList = "Dev1";
    check(eng.setDigitizer(f.create(first, &err), &err), "打开第一张卡（A）");
    const std::string calibrated = calibrationKeyOf(eng.digitizer());
    ProcParams pp;
    pp.phys.tau0_us = 40.0;
    eng.setParams(pp);
    check(std::fabs(eng.stats().tau0_us - 40.0) < 1e-9, "A 卡上 τ0 生效");
    g_devList = "Dev2";
    check(eng.setDigitizer(f.create(first, &err), &err), "设备换成 B 后再打开第一张卡");
    pp.phys.tau0_us = tau0AppliesTo(40.0, calibrated, calibrationKeyOf(eng.digitizer())) ? 40.0 : 0.0;
    eng.setParams(pp);
    check(eng.stats().tau0_us == 0.0, "实际换成 B 卡后不沿用 A 卡的 τ0");
    g_devList = "Dev1, Dev2";
}

// 回归（PR #30 负责人本机验收）：驱动库 nicaiu.dll 能加载、但 NI-DAQmx 组件缺失时，枚举返回 -200090，
// 扩展错误说明为空，弹窗只有“DAQmx 错误 -200090”，看不出原因。现在附中文说明和处理建议；
// 仿真卡不加载、不调用驱动，不受影响
void testBrokenDriverInstall()
{
    std::printf("[驱动安装不完整（-200090）]\n");
    check(!daqmx::errorHint(daqmx::Err_SharedLibraryNotFound).empty(), "-200090 有中文说明");
    check(!daqmx::errorHint(daqmx::Err_SharedLibraryVersionIncorrect).empty(), "-200091 有中文说明");
    check(daqmx::errorHint(daqmx::Err_SamplesNotYetAvailable).empty(), "读超时等运行期错误码不附安装说明");
    check(daqmx::errorHint(0).empty(), "成功码没有说明");

    auto api = makeFakeApi();
    const std::string plain = daqmx::errorText(*api, daqmx::Err_SharedLibraryNotFound);
    check(contains(plain, "DAQmx 错误 -200090"), "errorText 保留错误码");
    check(contains(plain, "安装不完整") && contains(plain, "重新安装 NI-DAQmx"),
          "扩展说明为空时仍给出原因和处理建议");
    check(contains(plain, "仿真卡"), "提示没有 NI 卡时改用仿真卡");

    DigitizerFactory f;
    f.setDaqmxApiForTest(api);
    g_devNamesRc = daqmx::Err_SharedLibraryNotFound;

    std::string err;
    const auto devs = f.listDaqmxDevices("", &err);
    check(devs.empty(), "枚举失败返回空列表");
    check(contains(err, "枚举 NI 设备失败") && contains(err, "-200090") && contains(err, "安装不完整"),
          "“查找设备”的错误信息含错误码、原因和处理建议");

    DigitizerChoice c;
    c.kind = DigitizerKind::Daqmx;
    err.clear();
    std::unique_ptr<IDigitizer> d = f.create(c, &err);
    check(d == nullptr, "NI 卡打开失败");
    check(contains(err, "-200090") && contains(err, "重新安装 NI-DAQmx"), "切换到 NI 卡失败时同样给出原因");

    // 仿真卡：同一个工厂、驱动坏着，创建、自检、采集都不调用驱动
    g_devNamesCalls = 0;
    err.clear();
    std::unique_ptr<IDigitizer> sim = f.create(DigitizerChoice(), &err);
    check(sim != nullptr && err.empty(), "驱动安装不完整时仍可创建仿真卡");
    AcqConfig cfg;
    cfg.sampleRate = 10e6;
    cfg.recordLength = 2000;
    cfg.preTrigger = 100;
    bool selfTestOk = false;
    if (sim) {
        selfTestOk = true;
        for (const SelfTestItem &it : sim->selfTest(cfg))
            selfTestOk = selfTestOk && it.pass;
    }
    check(selfTestOk, "仿真卡自检全部通过");
    check(sim && sim->configure(cfg, &err), "仿真卡可以配置采集参数");
    check(g_devNamesCalls == 0, "仿真卡路径没有调用 NI-DAQmx 驱动");

    g_devNamesRc = 0;
    err.clear();
    check(f.listDaqmxDevices("", &err).size() == 2 && err.empty(), "驱动恢复后枚举正常（失败不缓存）");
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
    testSwitchClearsTau0();
    testSwitchRefusedWhileRecording();
    testCalibrationKey();
    testCalibrationKeyOfOpenedDevice();
    testBrokenDriverInstall();
    std::printf("%d 项检查，%d 项失败\n", g_checks, g_failed);
    return g_failed == 0 ? 0 : 1;
}
