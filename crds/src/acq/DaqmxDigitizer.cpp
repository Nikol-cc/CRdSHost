#include "DaqmxDigitizer.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <sstream>

namespace crds {

namespace {

int64_t nowEpochMs()
{
    using namespace std::chrono;
    return duration_cast<milliseconds>(system_clock::now().time_since_epoch()).count();
}

std::string toLower(std::string s)
{
    for (char &c : s)
        if (c >= 'A' && c <= 'Z')
            c = static_cast<char>(c - 'A' + 'a');
    return s;
}

std::string hexSerial(uint32_t v)
{
    char buf[16];
    std::snprintf(buf, sizeof buf, "%X", static_cast<unsigned>(v));
    return buf;
}

// 用户输入的序列号：带 0x 前缀只按十六进制匹配；不带前缀时十六进制（NI MAX 显示的形式）或十进制都算匹配，
// 若因此同时匹配多张卡，由 open() 报“有歧义”而不是任选一张
bool serialMatches(const std::string &input, uint32_t serial)
{
    std::string s = toLower(input);
    s.erase(std::remove(s.begin(), s.end(), ' '), s.end());
    const bool explicitHex = s.rfind("0x", 0) == 0;
    if (explicitHex)
        s = s.substr(2);
    if (s.empty())
        return false;
    std::string hex = toLower(hexSerial(serial));
    // 允许前导零：0x01020304 与 1020304 等价
    std::string sNoZero = s;
    sNoZero.erase(0, std::min(sNoZero.find_first_not_of('0'), sNoZero.size() - 1));
    if (sNoZero == hex)
        return true;
    return !explicitHex && s == std::to_string(serial);
}

} // namespace

DaqmxDigitizer::DaqmxDigitizer(const daqmx::Api *api, DaqmxOptions opt) : m_api(api), m_opt(std::move(opt)) {}

DaqmxDigitizer::~DaqmxDigitizer()
{
    close();
}

std::string DaqmxDigitizer::model() const
{
    if (m_product.empty())
        return "NI-DAQmx 采集卡（未打开）";
    return "NI " + m_product + "（" + m_device + "，S/N " + hexSerial(m_serial) + "，NI-DAQmx）";
}

double DaqmxDigitizer::maxSampleRate() const
{
    return m_opt.acquireTtl ? m_opt.maxAggregateRate / 2.0 : m_opt.maxSingleChannelRate;
}

bool DaqmxDigitizer::check(daqmx::int32 code, const char *what, std::string *err) const
{
    if (code >= 0)
        return true;  // 0 成功，正数为警告
    if (err)
        *err = std::string(what) + " 失败：" + daqmx::errorText(*m_api, code);
    return false;
}

std::vector<DaqmxDigitizer::DeviceInfo> DaqmxDigitizer::listDevices(const daqmx::Api &api, std::string *err)
{
    std::vector<DeviceInfo> out;
    char names[4096] = {};
    const daqmx::int32 rc = api.GetSysDevNames(names, sizeof names);
    if (rc < 0) {
        if (err)
            *err = "枚举 NI 设备失败：" + daqmx::errorText(api, rc);
        return out;
    }
    for (const std::string &n : daqmx::splitDeviceNames(names)) {
        DeviceInfo d;
        d.name = n;
        char product[256] = {};
        if (api.GetDevProductType(n.c_str(), product, sizeof product) >= 0)
            d.product = product;
        daqmx::uInt32 sn = 0;
        if (api.GetDevSerialNum(n.c_str(), &sn) >= 0)
            d.serial = sn;
        out.push_back(d);
    }
    return out;
}

bool DaqmxDigitizer::open(const std::string &serial, std::string *err)
{
    if (m_opened)
        return true;
    if (!m_api || !m_api->complete()) {
        if (err)
            *err = "NI-DAQmx 驱动未加载";
        return false;
    }
    std::string e;
    const auto devs = listDevices(*m_api, &e);
    if (!e.empty()) {
        if (err)
            *err = e;
        return false;
    }
    if (devs.empty()) {
        if (err)
            *err = "未找到任何 NI-DAQmx 设备";
        return false;
    }
    const DeviceInfo *pick = nullptr;
    if (serial.empty()) {
        pick = &devs.front();
    } else {
        std::vector<const DeviceInfo *> hits;
        for (const DeviceInfo &d : devs)
            if (serialMatches(serial, d.serial))
                hits.push_back(&d);
        if (hits.size() > 1) {
            std::ostringstream os;
            os << "序列号 " << serial << " 有歧义（同时匹配";
            for (const DeviceInfo *d : hits)
                os << " " << d->name << "(S/N " << hexSerial(d->serial) << ")";
            os << "），请按 NI MAX 显示的十六进制加 0x 前缀输入";
            if (err)
                *err = os.str();
            return false;
        }
        if (!hits.empty())
            pick = hits.front();
    }
    if (!pick) {
        std::ostringstream os;
        os << "没有序列号为 " << serial << " 的设备；当前设备：";
        for (const DeviceInfo &d : devs)
            os << d.name << "(" << d.product << ", S/N " << hexSerial(d.serial) << ") ";
        if (err)
            *err = os.str();
        return false;
    }
    m_device = pick->name;
    m_product = pick->product;
    m_serial = pick->serial;
    m_opened = true;
    return true;
}

void DaqmxDigitizer::close()
{
    stop();
    clearTask();
    m_opened = false;
    m_configured = false;
}

void DaqmxDigitizer::clearTask()
{
    if (m_task && m_api) {
        m_api->StopTask(m_task);
        m_api->ClearTask(m_task);
    }
    m_task = nullptr;
}

bool DaqmxDigitizer::createTask(const AcqConfig &cfg, std::string *err)
{
    clearTask();
    daqmx::TaskHandle t = nullptr;
    if (!check(m_api->CreateTask("", &t), "创建采集任务", err))
        return false;
    m_task = t;
    auto fail = [&] {
        clearTask();
        return false;
    };
    const std::string sig = m_device + "/" + m_opt.signalChannel;
    if (!check(m_api->CreateAIVoltageChan(t, sig.c_str(), "", m_opt.terminalConfig, -m_opt.rangeV, m_opt.rangeV,
                                          daqmx::Val_Volts, nullptr),
               "创建信号通道", err))
        return fail();
    if (m_opt.acquireTtl) {
        const std::string ttl = m_device + "/" + m_opt.ttlChannel;
        if (!check(m_api->CreateAIVoltageChan(t, ttl.c_str(), "", m_opt.terminalConfig, -m_opt.rangeV, m_opt.rangeV,
                                              daqmx::Val_Volts, nullptr),
                   "创建 TTL 通道", err))
            return fail();
    }
    if (!check(m_api->CfgSampClkTiming(t, "", cfg.sampleRate, daqmx::Val_Rising, daqmx::Val_FiniteSamps,
                                       static_cast<daqmx::uInt64>(cfg.recordLength)),
               "配置采样时钟", err))
        return fail();
    const std::string trig = "/" + m_device + "/" + m_opt.triggerSource;
    const daqmx::int32 edge = cfg.edge == TriggerEdge::Rising ? daqmx::Val_Rising : daqmx::Val_Falling;
    if (!check(m_api->CfgDigEdgeStartTrig(t, trig.c_str(), edge), "配置 TTL 触发", err))
        return fail();
    // 每个触发沿采一条记录，采完自动等下一个触发
    if (!check(m_api->SetStartTrigRetriggerable(t, 1), "设置可重触发", err))
        return fail();
    double actual = 0.0;
    if (!check(m_api->GetSampClkRate(t, &actual), "读回实际采样率", err))
        return fail();
    m_actualRate = actual > 0.0 ? actual : cfg.sampleRate;
    return true;
}

bool DaqmxDigitizer::configure(const AcqConfig &cfg, std::string *err)
{
    if (m_running.load()) {
        if (err)
            *err = "采集中不能修改采集参数";
        return false;
    }
    if (!m_opened) {
        if (err)
            *err = "采集卡未打开";
        return false;
    }
    const std::string v = validate(cfg);
    if (!v.empty()) {
        if (err)
            *err = v;
        return false;
    }
    if (cfg.sampleRate > maxSampleRate() * (1.0 + 1e-9)) {
        std::ostringstream os;
        os << "采样率 " << cfg.sampleRate / 1e6 << " MS/s 超过 " << m_product << " 上限 " << maxSampleRate() / 1e6
           << " MS/s" << (m_opt.acquireTtl ? "（同时采 TTL 波形时两路平分）" : "");
        if (err)
            *err = os.str();
        return false;
    }
    if (!createTask(cfg, err))
        return false;
    m_cfg = cfg;
    m_configured = true;
    return true;
}

std::vector<SelfTestItem> DaqmxDigitizer::selfTest(const AcqConfig &cfg)
{
    std::vector<SelfTestItem> items(3);
    items[0].name = "采样时钟";
    items[1].name = "通道连通性";
    items[2].name = "TTL 触发";

    if (m_running.load()) {
        for (auto &it : items)
            it.detail = "采集中，停止后再自检";
        return items;
    }
    std::string err;
    if (!m_opened && !open("", &err)) {
        for (auto &it : items)
            it.detail = err;
        return items;
    }
    const daqmx::int32 st = m_api->SelfTestDevice(m_device.c_str());
    if (st < 0) {
        items[1].detail = "设备自检失败：" + daqmx::errorText(*m_api, st);
        items[0].detail = items[2].detail = "设备自检未通过，跳过";
        return items;
    }

    // 1. 采样时钟：能配置，且读回的实际采样率与设定值偏差 ≤ 1%
    if (!configure(cfg, &err)) {
        items[0].detail = err;
        items[1].detail = items[2].detail = "采集参数无效，跳过";
        return items;
    }
    const double dev = std::fabs(m_actualRate - cfg.sampleRate) / cfg.sampleRate;
    {
        std::ostringstream os;
        os.precision(6);
        os << "设定 " << cfg.sampleRate << " S/s，实际 " << m_actualRate << " S/s";
        items[0].pass = dev <= 0.01;
        items[0].detail = os.str() + (items[0].pass ? "" : "，偏差超过 1%");
    }

    // 2/3. 限时等一次 TTL 触发，采到一条波形后判断通道
    const int nch = m_opt.acquireTtl ? 2 : 1;
    std::vector<double> buf(static_cast<size_t>(nch) * static_cast<size_t>(cfg.recordLength));
    daqmx::int32 got = 0;
    daqmx::int32 rc = m_api->StartTask(m_task);
    if (rc >= 0)
        rc = m_api->ReadAnalogF64(m_task, cfg.recordLength, m_opt.readTimeoutS, daqmx::Val_GroupByScanNumber, buf.data(),
                                  static_cast<daqmx::uInt32>(buf.size()), &got, nullptr);
    m_api->StopTask(m_task);
    if (rc < 0 || got < cfg.recordLength) {
        items[2].detail = rc == daqmx::Err_SamplesNotYetAvailable
                              ? "等待 " + std::to_string(m_opt.readTimeoutS) + " s 未收到 " + m_opt.triggerSource +
                                    " 上的 TTL 触发"
                              : daqmx::errorText(*m_api, rc);
        items[1].detail = "未采到波形，无法判断";
        return items;
    }
    items[2].pass = true;
    items[2].detail = "收到 TTL 触发（" + m_opt.triggerSource + "）";

    double mn = buf[0], mx = buf[0];
    for (int i = 0; i < cfg.recordLength; ++i) {
        const double v = buf[static_cast<size_t>(i) * static_cast<size_t>(nch)];  // 交错存放，取信号通道
        mn = std::min(mn, v);
        mx = std::max(mx, v);
    }
    const double span = mx - mn;
    const double fullScale = 2.0 * m_opt.rangeV;
    std::ostringstream os;
    os.precision(4);
    os << "峰峰值 " << span * 1e3 << " mV";
    if (span < 1e-3) {
        items[1].detail = os.str() + "，信号几乎为零，检查探测器连接（通道断路？）";
    } else if (mx >= m_opt.rangeV * 0.999 || mn <= -m_opt.rangeV * 0.999) {
        items[1].detail = os.str() + "，超出量程 ±" + std::to_string(m_opt.rangeV) + " V";
    } else {
        items[1].pass = true;
        items[1].detail = os.str() + "（满量程 " + std::to_string(fullScale) + " V）";
    }
    return items;
}

bool DaqmxDigitizer::start()
{
    if (m_running.load())
        return true;
    if (!m_configured || !m_task)
        return false;
    // 上次采集线程因出错自行退出时，先回收线程再重新启动
    if (m_thread.joinable())
        m_thread.join();
    std::string err;
    if (!check(m_api->StartTask(m_task), "启动采集", &err)) {
        if (m_onFault)
            m_onFault(FaultCode::DeviceLost, err);
        return false;
    }
    m_stop = false;
    m_running = true;
    m_thread = std::thread(&DaqmxDigitizer::run, this);
    return true;
}

void DaqmxDigitizer::stop()
{
    m_stop = true;
    if (m_thread.joinable())
        m_thread.join();
    if (m_task && m_api)
        m_api->StopTask(m_task);
    m_running = false;
}

void DaqmxDigitizer::run()
{
    const int n = m_cfg.recordLength;
    const int nch = m_opt.acquireTtl ? 2 : 1;
    // 交错存放读取：超时也可能读走一部分样本（记录仍在采集中），必须累计，凑满一条记录再发出，
    // 不能丢弃也不能跨触发拼接（每次只请求本条记录剩余的点数，读不到下一个触发的数据）
    std::vector<double> buf(static_cast<size_t>(nch) * static_cast<size_t>(n));
    Record r;
    int filled = 0;
    const double dt = 1.0 / m_actualRate;
    int idleTimeouts = 0;
    bool triggerLostReported = false;
    // 读超时取短一些，保证 stop() 能及时返回；“一条都没开始”的连续超时累计判触发丢失
    const double timeout = std::min(m_opt.readTimeoutS, 0.2);
    const int need = std::max(1, static_cast<int>(std::ceil(m_opt.readTimeoutS / timeout))) *
                     std::max(1, m_opt.triggerLostAfterTimeouts);

    while (!m_stop.load()) {
        if (filled == 0) {
            r = Record();
            r.signal.resize(static_cast<size_t>(n));
            if (m_opt.acquireTtl)
                r.ttl.resize(static_cast<size_t>(n));
        }
        const int want = n - filled;
        daqmx::int32 got = 0;
        const daqmx::int32 rc = m_api->ReadAnalogF64(m_task, want, timeout, daqmx::Val_GroupByScanNumber, buf.data(),
                                                     static_cast<daqmx::uInt32>(static_cast<size_t>(want) * nch),
                                                     &got, nullptr);
        const bool timedOut = rc == daqmx::Err_SamplesNotYetAvailable;
        if (rc < 0 && !timedOut) {
            const bool lost = daqmx::isDeviceLostError(rc);
            if (m_onFault)
                m_onFault(FaultCode::DeviceLost,
                          (lost ? "采集卡掉线：" : "采集出错，已停止：") + daqmx::errorText(*m_api, rc));
            break;  // 停在这里，由引擎走“暂停、排空、落盘”流程（规格书 3.10-4）
        }
        got = std::max(0, std::min(got, want));
        if (filled == 0 && got > 0)
            r.hostTimeMs = nowEpochMs();
        for (int i = 0; i < got; ++i) {
            const size_t k = static_cast<size_t>(i) * static_cast<size_t>(nch);
            r.signal[static_cast<size_t>(filled + i)] = static_cast<float>(buf[k]);
            if (m_opt.acquireTtl)
                r.ttl[static_cast<size_t>(filled + i)] = static_cast<float>(buf[k + 1]);
        }
        filled += got;

        if (timedOut && filled == 0) {
            if (++idleTimeouts >= need && !triggerLostReported) {
                triggerLostReported = true;
                if (m_onFault)
                    m_onFault(FaultCode::TriggerLost, "连续 " +
                                                          std::to_string(m_opt.triggerLostAfterTimeouts *
                                                                         m_opt.readTimeoutS) +
                                                          " s 未收到 " + m_opt.triggerSource + " 上的 TTL 触发");
            }
            continue;
        }
        idleTimeouts = 0;
        triggerLostReported = false;
        if (filled < n)
            continue;  // 记录仍在采集，下一轮接着读剩余点数

        filled = 0;
        r.seq = m_seq++;
        r.dt = dt;
        r.preTrigger = 0;  // 开始触发在 TTL 沿，无预触发
        if (m_onRecord)
            m_onRecord(std::move(r));
    }
    m_running = false;
}

} // namespace crds
