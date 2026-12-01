#include "SimDigitizer.h"

#include <algorithm>
#include <chrono>
#include <cmath>

namespace crds {

namespace {

int64_t nowMs()
{
    using namespace std::chrono;
    return duration_cast<milliseconds>(system_clock::now().time_since_epoch()).count();
}

float medianOf(std::vector<float> v)
{
    if (v.empty())
        return 0.0f;
    auto mid = v.begin() + static_cast<std::ptrdiff_t>(v.size() / 2);
    std::nth_element(v.begin(), mid, v.end());
    return *mid;
}

} // namespace

SimDigitizer::SimDigitizer() = default;

SimDigitizer::~SimDigitizer()
{
    stop();
}

bool SimDigitizer::open(const std::string &, std::string *)
{
    std::lock_guard<std::mutex> lk(m_mutex);
    m_opened = true;
    return true;
}

void SimDigitizer::close()
{
    stop();
    std::lock_guard<std::mutex> lk(m_mutex);
    m_opened = false;
}

uint64_t SimDigitizer::setSimParams(const SimParams &p)
{
    std::lock_guard<std::mutex> lk(m_mutex);
    m_params = p;
    m_paramsDirty = true;
    return ++m_paramsVersion;
}

SimParams SimDigitizer::simParams() const
{
    std::lock_guard<std::mutex> lk(m_mutex);
    return m_params;
}

bool SimDigitizer::configure(const AcqConfig &cfg, std::string *err)
{
    const std::string e = validate(cfg);
    if (!e.empty()) {
        if (err)
            *err = e;
        return false;
    }
    std::lock_guard<std::mutex> lk(m_mutex);
    m_cfg = cfg;
    return true;
}

std::vector<SelfTestItem> SimDigitizer::selfTest(const AcqConfig &cfg)
{
    std::vector<SelfTestItem> items;
    const std::string cfgErr = validate(cfg);

    SelfTestItem clock{"采样时钟", cfgErr.empty(), cfgErr.empty() ? "采样率在 1 kSa/s ~ 80 MSa/s 范围内" : cfgErr};
    items.push_back(clock);
    if (!cfgErr.empty()) {
        items.push_back({"通道连通性", false, "采样参数无效，未检查"});
        items.push_back({"TTL 触发", false, "采样参数无效，未检查"});
        return items;
    }

    SimParams p = simParams();
    p.spikeProb = 0.0;
    SimModel model(p);
    Record r;
    const bool triggerOk = !p.faultTriggerLost && !p.faultDeviceLost;
    model.generate(cfg, 0.0, p.scan ? p.scanStart : p.fixedWavenumber, r);

    // 通道连通性：触发后信号峰值明显高于尾部噪声
    const size_t n = r.signal.size();
    const size_t tail0 = n - n / 10;
    std::vector<float> tail(r.signal.begin() + static_cast<std::ptrdiff_t>(tail0), r.signal.end());
    const float base = medianOf(tail);
    std::vector<float> dev(tail.size());
    for (size_t i = 0; i < tail.size(); ++i)
        dev[i] = std::fabs(tail[i] - base);
    const float sigma = 1.4826f * medianOf(dev) + 1e-9f;
    const float peak = *std::max_element(r.signal.begin() + cfg.preTrigger, r.signal.end());
    const bool chanOk = (peak - base) > 20.0f * sigma;
    items.push_back({"通道连通性", chanOk,
                     chanOk ? "信号峰值正常" : "未检测到有效信号，请检查探测器与通道连线"});

    // TTL：触发点附近按设定边沿跨越阈值
    bool ttlOk = false;
    if (triggerOk) {
        const int i0 = std::max(1, cfg.preTrigger - 2);
        const int i1 = std::min(static_cast<int>(n) - 1, cfg.preTrigger + 2);
        for (int i = i0; i <= i1 && !ttlOk; ++i) {
            const float a = r.ttl[static_cast<size_t>(i - 1)];
            const float b = r.ttl[static_cast<size_t>(i)];
            const double lv = cfg.triggerLevel;
            if (cfg.edge == TriggerEdge::Rising)
                ttlOk = a < lv && b >= lv;
            else
                ttlOk = a > lv && b <= lv;
        }
    }
    items.push_back({"TTL 触发", ttlOk, ttlOk ? "触发边沿正常" : "未检测到触发边沿，请检查 TTL 连线和阈值"});
    return items;
}

bool SimDigitizer::start()
{
    if (m_running.load())
        return true;
    if (m_thread.joinable())
        m_thread.join();
    m_stop = false;
    m_running = true;
    m_thread = std::thread(&SimDigitizer::run, this);
    return true;
}

void SimDigitizer::stop()
{
    m_stop = true;
    if (m_thread.joinable())
        m_thread.join();
    m_running = false;
}

void SimDigitizer::run()
{
    using clock = std::chrono::steady_clock;
    AcqConfig cfg;
    SimParams p;
    uint64_t version = 0;
    {
        std::lock_guard<std::mutex> lk(m_mutex);
        cfg = m_cfg;
        p = m_params;
        version = m_paramsVersion;
        m_paramsDirty = false;
    }
    SimModel model(p);

    const auto t0 = clock::now();
    uint64_t seq = 0;
    int scanIndex = 0;
    uint64_t scanCycle = 0;
    int eventsInStep = 0;
    auto lastTriggerFault = clock::now() - std::chrono::seconds(10);

    while (!m_stop.load()) {
        {
            std::lock_guard<std::mutex> lk(m_mutex);
            if (m_paramsDirty) {
                const bool scanChanged = p.scan != m_params.scan;
                p = m_params;
                version = m_paramsVersion;
                model.setParams(p);
                m_paramsDirty = false;
                if (scanChanged) {
                    scanIndex = 0;
                    eventsInStep = 0;
                }
            }
        }

        if (p.faultDeviceLost) {
            if (m_onFault)
                m_onFault(FaultCode::DeviceLost, "仿真：采集卡掉线，采集已停止");
            break;
        }

        const double elapsed = std::chrono::duration<double>(clock::now() - t0).count();
        const uint64_t target = static_cast<uint64_t>(elapsed * cfg.eventRate);

        if (p.faultTriggerLost) {
            // 没有触发就没有数据；每秒报一次
            if (clock::now() - lastTriggerFault > std::chrono::seconds(1)) {
                lastTriggerFault = clock::now();
                if (m_onFault)
                    m_onFault(FaultCode::TriggerLost, "1 秒内未收到 TTL 触发");
            }
            seq = target;  // 跳过这段时间
        }

        // 每轮最多生成 0.2 秒的量，跟不上时宁可落后也不卡死
        const uint64_t maxBatch = std::max<uint64_t>(1, static_cast<uint64_t>(cfg.eventRate * 0.2));
        uint64_t produced = 0;
        const int pts = scanPointCount(p);
        const int eventsPerStep = std::max(1, p.fitsPerStep) * cfg.averages;

        while (seq < target && produced < maxBatch && !m_stop.load()) {
            const double t_s = static_cast<double>(seq) / cfg.eventRate;
            const double nu = p.scan ? scanWavenumber(p, scanIndex) : p.fixedWavenumber;
            Record r;
            model.generate(cfg, t_s, nu, r);
            r.seq = seq;
            r.hostTimeMs = nowMs();
            r.scanIndex = p.scan ? scanIndex : -1;
            r.scanCycle = scanCycle;
            r.configVersion = version;
            m_trueTau = model.trueTau(nu, t_s);
            m_trueConc = model.trueConcentration(t_s);
            if (m_onRecord)
                m_onRecord(std::move(r));
            ++seq;
            ++produced;

            if (p.scan && ++eventsInStep >= eventsPerStep) {
                eventsInStep = 0;
                if (++scanIndex >= pts) {
                    scanIndex = 0;
                    ++scanCycle;
                }
            }
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    m_running = false;
}

} // namespace crds
