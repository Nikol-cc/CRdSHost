#include "DigitizerFactory.h"

#include "SimDigitizer.h"

#include <cctype>
#include <cstdio>
#include <utility>

namespace crds {

namespace {

// 先于 DaqmxDigitizer 构造、后于它析构，保证采集卡关闭时驱动库仍在
struct DaqmxApiHolder {
    std::shared_ptr<const daqmx::Api> heldApi;
};

class OwningDaqmxDigitizer : private DaqmxApiHolder, public DaqmxDigitizer {
public:
    OwningDaqmxDigitizer(std::shared_ptr<const daqmx::Api> api, DaqmxOptions opt)
        : DaqmxApiHolder{std::move(api)}, DaqmxDigitizer(heldApi.get(), std::move(opt))
    {
    }
};

// 序列号规范化：去首尾空格、0x 前缀、前导零，转大写
std::string normalizedSerial(const std::string &s)
{
    size_t b = 0;
    size_t e = s.size();
    while (b < e && std::isspace(static_cast<unsigned char>(s[b])))
        ++b;
    while (e > b && std::isspace(static_cast<unsigned char>(s[e - 1])))
        --e;
    if (e - b >= 2 && s[b] == '0' && (s[b + 1] == 'x' || s[b + 1] == 'X'))
        b += 2;
    while (e - b > 1 && s[b] == '0')
        ++b;
    std::string out;
    out.reserve(e - b);
    for (size_t i = b; i < e; ++i)
        out.push_back(static_cast<char>(std::toupper(static_cast<unsigned char>(s[i]))));
    return out;
}

} // namespace

const char *digitizerKindKey(DigitizerKind kind)
{
    switch (kind) {
    case DigitizerKind::Sim: return "sim";
    case DigitizerKind::Daqmx: return "daqmx";
    }
    return "sim";
}

DigitizerKind digitizerKindFromKey(const std::string &key)
{
    if (key == "daqmx")
        return DigitizerKind::Daqmx;
    return DigitizerKind::Sim;
}

bool sameDigitizerChoice(const DigitizerChoice &a, const DigitizerChoice &b)
{
    if (a.kind != b.kind)
        return false;
    if (a.kind == DigitizerKind::Sim)
        return true;  // 仿真卡没有序列号和通道配置
    const DaqmxOptions &x = a.daqmx;
    const DaqmxOptions &y = b.daqmx;
    return a.serial == b.serial && a.daqmxLibrary == b.daqmxLibrary && x.signalChannel == y.signalChannel &&
           x.acquireTtl == y.acquireTtl && x.ttlChannel == y.ttlChannel && x.triggerSource == y.triggerSource &&
           x.terminalConfig == y.terminalConfig && x.rangeV == y.rangeV && x.readTimeoutS == y.readTimeoutS &&
           x.triggerLostAfterTimeouts == y.triggerLostAfterTimeouts &&
           x.maxSingleChannelRate == y.maxSingleChannelRate && x.maxAggregateRate == y.maxAggregateRate;
}

std::string calibrationKey(const DigitizerChoice &choice)
{
    if (choice.kind == DigitizerKind::Sim)
        return "sim";
    const std::string sn = normalizedSerial(choice.serial);
    if (sn.empty())
        return std::string();  // 第一张卡：打开前不知道是哪张，身份不明（PR #30 第 3 轮审查 P2）
    return std::string(digitizerKindKey(choice.kind)) + ":" + sn;
}

std::string calibrationKeyOf(const IDigitizer *digitizer)
{
    if (!digitizer)
        return std::string();
    if (dynamic_cast<const SimDigitizer *>(digitizer))
        return "sim";
    if (const auto *ni = dynamic_cast<const DaqmxDigitizer *>(digitizer)) {
        const uint32_t sn = ni->serialNumber();
        if (sn == 0)
            return std::string();  // 读不到序列号：身份不明
        char buf[16];
        std::snprintf(buf, sizeof buf, "%X", static_cast<unsigned>(sn));
        return std::string(digitizerKindKey(DigitizerKind::Daqmx)) + ":" + buf;
    }
    return std::string();
}

bool tau0AppliesTo(double tau0_us, const std::string &calibratedKey, const std::string &currentKey)
{
    return tau0_us > 0.0 && !calibratedKey.empty() && calibratedKey == currentKey;
}

DigitizerFactory::DigitizerFactory() = default;
DigitizerFactory::~DigitizerFactory() = default;

void DigitizerFactory::setDaqmxApiForTest(std::shared_ptr<const daqmx::Api> api)
{
    m_testApi = std::move(api);
}

std::shared_ptr<const daqmx::Api> DigitizerFactory::daqmxApi(const std::string &library, std::string *err)
{
    if (m_testApi)
        return m_testApi;
    if (m_lib && m_lib->loaded() && m_libRequested == library)
        return std::shared_ptr<const daqmx::Api>(m_lib, &m_lib->api());

    // 换了库路径或上次没加载成功：重新加载。旧库由已创建的采集卡继续持有，不受影响。
    // 加载失败不缓存，装好驱动后再点一次即可
    auto lib = std::make_shared<daqmx::Library>();
    if (!lib->load(library, err))
        return nullptr;
    m_lib = std::move(lib);
    m_libRequested = library;
    return std::shared_ptr<const daqmx::Api>(m_lib, &m_lib->api());
}

std::string DigitizerFactory::loadedLibraryNote() const
{
    if (m_testApi || !m_lib || !m_lib->loaded())
        return std::string();
    return "\n（已加载的驱动库：" + m_lib->loadedPath() + "）";
}

std::vector<DaqmxDigitizer::DeviceInfo> DigitizerFactory::listDaqmxDevices(const std::string &library,
                                                                           std::string *err)
{
    const std::shared_ptr<const daqmx::Api> api = daqmxApi(library, err);
    if (!api)
        return {};
    if (!api->complete()) {
        if (err)
            *err = "NI-DAQmx 驱动未加载";
        return {};
    }
    std::string e;
    auto devs = DaqmxDigitizer::listDevices(*api, &e);
    if (!e.empty() && err)
        *err = e + loadedLibraryNote();  // 驱动库能加载但枚举失败时，写明加载的是哪个库，便于排查安装问题
    return devs;
}

std::unique_ptr<IDigitizer> DigitizerFactory::create(const DigitizerChoice &choice, std::string *err)
{
    switch (choice.kind) {
    case DigitizerKind::Sim: {
        // 仿真卡不加载、不调用 NI-DAQmx 驱动：驱动缺失或安装不完整都不影响仿真卡
        auto sim = std::make_unique<SimDigitizer>();
        sim->open(choice.serial, nullptr);
        return sim;
    }
    case DigitizerKind::Daqmx: {
        std::shared_ptr<const daqmx::Api> api = daqmxApi(choice.daqmxLibrary, err);
        if (!api)
            return nullptr;
        auto d = std::make_unique<OwningDaqmxDigitizer>(std::move(api), choice.daqmx);
        if (!d->open(choice.serial, err)) {
            if (err && !err->empty())
                *err += loadedLibraryNote();
            return nullptr;
        }
        return d;
    }
    }
    if (err)
        *err = "未知的采集卡类型";
    return nullptr;
}

} // namespace crds
