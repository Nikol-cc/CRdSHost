// 外部辅助设备抽象与仿真实现（规格书 3.9、3.8-2）
#include "AuxDevices.h"

#include <cmath>
#include <cstdio>
#include <limits>
#include <set>

namespace crds {

namespace {

constexpr double kTwoPi = 6.28318530717958647692;

bool isNameChar(char c)
{
    return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_';
}

bool isLetter(char c)
{
    return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z');
}

void setErr(std::string *err, const std::string &msg)
{
    if (err)
        *err = msg;
}

// 各量的仿真漂移幅度和噪声 σ
double driftAmplitude(AuxQuantity q)
{
    switch (q) {
    case AuxQuantity::Temperature: return 0.5;
    case AuxQuantity::Pressure: return 0.3;
    case AuxQuantity::FlowRate: return 0.02;
    case AuxQuantity::Humidity: return 3.0;
    case AuxQuantity::WindSpeed: return 1.0;
    case AuxQuantity::WindDirection: return 20.0;
    case AuxQuantity::Other: return 0.0;
    }
    return 0.0;
}

double noiseSigma(AuxQuantity q)
{
    switch (q) {
    case AuxQuantity::Temperature: return 0.01;
    case AuxQuantity::Pressure: return 0.005;
    case AuxQuantity::FlowRate: return 0.002;
    case AuxQuantity::Humidity: return 0.1;
    case AuxQuantity::WindSpeed: return 0.1;
    case AuxQuantity::WindDirection: return 1.0;
    case AuxQuantity::Other: return 0.0;
    }
    return 0.0;
}

} // namespace

const char *auxQuantityName(AuxQuantity q)
{
    switch (q) {
    case AuxQuantity::Temperature: return "温度";
    case AuxQuantity::Pressure: return "压力";
    case AuxQuantity::FlowRate: return "流速";
    case AuxQuantity::Humidity: return "湿度";
    case AuxQuantity::WindSpeed: return "风速";
    case AuxQuantity::WindDirection: return "风向";
    case AuxQuantity::Other: return "其他";
    }
    return "其他";
}

const char *auxQuantityUnit(AuxQuantity q)
{
    switch (q) {
    case AuxQuantity::Temperature: return "°C";
    case AuxQuantity::Pressure: return "kPa";
    case AuxQuantity::FlowRate: return "L/min";
    case AuxQuantity::Humidity: return "%RH";
    case AuxQuantity::WindSpeed: return "m/s";
    case AuxQuantity::WindDirection: return "°";
    case AuxQuantity::Other: return "";
    }
    return "";
}

const char *auxStatusName(AuxStatus s)
{
    switch (s) {
    case AuxStatus::Ok: return "正常";
    case AuxStatus::OutOfRange: return "超范围";
    case AuxStatus::Error: return "读取失败";
    }
    return "读取失败";
}

std::string auxEffectiveUnit(const AuxChannelConfig &ch)
{
    return ch.unit.empty() ? std::string(auxQuantityUnit(ch.quantity)) : ch.unit;
}

std::string validate(const AuxChannelConfig &ch)
{
    if (ch.name.empty())
        return "通道名为空";
    if (ch.name.size() > static_cast<std::size_t>(kMaxAuxNameLength))
        return "通道名 “" + ch.name + "” 超过 " + std::to_string(kMaxAuxNameLength) + " 个字符";
    if (!isLetter(ch.name[0]))
        return "通道名 “" + ch.name + "” 必须以英文字母开头";
    for (char c : ch.name) {
        if (!isNameChar(c))
            return "通道名 “" + ch.name + "” 只能包含英文字母、数字和下划线";
    }
    const std::string where = "通道 “" + ch.name + "”：";
    if (!std::isfinite(ch.gain) || ch.gain == 0.0)
        return where + "换算系数 gain 必须是非零有限数";
    if (!std::isfinite(ch.offset))
        return where + "偏移 offset 必须是有限数";
    if (!std::isfinite(ch.minValid) || !std::isfinite(ch.maxValid))
        return where + "合理范围必须是有限数";
    if (!(ch.minValid < ch.maxValid))
        return where + "合理范围下限必须小于上限";
    return std::string();
}

std::string validate(const std::vector<AuxChannelConfig> &channels)
{
    if (channels.size() > static_cast<std::size_t>(kMaxAuxChannels))
        return "辅助通道超过 " + std::to_string(kMaxAuxChannels) + " 个";
    std::set<std::string> names;
    for (std::size_t i = 0; i < channels.size(); ++i) {
        const std::string e = validate(channels[i]);
        if (!e.empty())
            return "第 " + std::to_string(i + 1) + " 个辅助通道：" + e;
        if (!names.insert(channels[i].name).second)
            return "第 " + std::to_string(i + 1) + " 个辅助通道：通道名 “" + channels[i].name + "” 重复";
    }
    return std::string();
}

AuxStatus classifyAuxValue(const AuxChannelConfig &ch, double value)
{
    if (!std::isfinite(value))
        return AuxStatus::Error;
    if (value < ch.minValid || value > ch.maxValid)
        return AuxStatus::OutOfRange;
    return AuxStatus::Ok;
}

const AuxReading *AuxSnapshot::find(const std::string &name) const
{
    for (const AuxReading &r : readings) {
        if (r.name == name)
            return &r;
    }
    return nullptr;
}

bool AuxSnapshot::allOk() const
{
    for (const AuxReading &r : readings) {
        if (r.status != AuxStatus::Ok)
            return false;
    }
    return true;
}

std::string formatAuxNumber(double v)
{
    if (!std::isfinite(v))
        return std::string();
    char buf[64];
    const int n = std::snprintf(buf, sizeof(buf), "%.10g", v);
    if (n <= 0 || n >= static_cast<int>(sizeof(buf)))
        return std::string();
    std::string s(buf, static_cast<std::size_t>(n));
    // 区域设置可能把小数点换成逗号等字符：数字、符号、指数以外的字符一律视为小数点
    for (char &c : s) {
        const bool keep = (c >= '0' && c <= '9') || c == '-' || c == '+' || c == 'e' || c == 'E';
        if (!keep)
            c = '.';
    }
    return s;
}

std::vector<std::pair<std::string, std::string>> auxMetadata(const AuxSnapshot &snap)
{
    std::vector<std::pair<std::string, std::string>> out;
    out.reserve(snap.readings.size() * 3);
    for (const AuxReading &r : snap.readings) {
        const std::string key = "aux." + r.name;
        out.emplace_back(key, r.status == AuxStatus::Error ? std::string() : formatAuxNumber(r.value));
        out.emplace_back(key + ".unit", r.unit);
        out.emplace_back(key + ".status", auxStatusName(r.status));
    }
    return out;
}

// ---------------------------------------------------------------- SimAuxSensor

SimAuxSensor::SimAuxSensor(uint32_t seed)
    : m_rng(seed)
{
}

std::string SimAuxSensor::model() const
{
    return "仿真辅助传感器";
}

double SimAuxSensor::nominalValue(AuxQuantity q)
{
    switch (q) {
    case AuxQuantity::Temperature: return 25.0;
    case AuxQuantity::Pressure: return 101.325;
    case AuxQuantity::FlowRate: return 1.0;
    case AuxQuantity::Humidity: return 45.0;
    case AuxQuantity::WindSpeed: return 2.0;
    case AuxQuantity::WindDirection: return 180.0;
    case AuxQuantity::Other: return 0.0;
    }
    return 0.0;
}

bool SimAuxSensor::open(const std::vector<AuxChannelConfig> &channels, std::string *err)
{
    const std::string e = validate(channels);
    if (!e.empty()) {
        setErr(err, e);
        return false;
    }
    if (m_faultLost) {
        setErr(err, "仿真辅助传感器：设备无响应（故障注入）");
        return false;
    }
    m_channels = channels;
    m_open = true;
    return true;
}

void SimAuxSensor::close()
{
    m_open = false;
    m_channels.clear();
}

void SimAuxSensor::setSimTime(double t_s)
{
    m_t = t_s;
    m_timeSet = true;
}

void SimAuxSensor::setChannelFault(const std::string &name, bool on)
{
    if (on)
        m_channelFault[name] = true;
    else
        m_channelFault.erase(name);
}

void SimAuxSensor::setForcedValue(const std::string &name, double value)
{
    m_forced[name] = value;
}

void SimAuxSensor::clearForcedValue(const std::string &name)
{
    m_forced.erase(name);
}

double SimAuxSensor::simulate(const AuxChannelConfig &ch, std::size_t index)
{
    // 各通道漂移周期错开，避免所有量同相
    const double period = 600.0 + 37.0 * static_cast<double>(index);
    double v = nominalValue(ch.quantity) + driftAmplitude(ch.quantity) * std::sin(kTwoPi * m_t / period);
    if (m_noise)
        v += noiseSigma(ch.quantity) * m_norm(m_rng);
    if (ch.quantity == AuxQuantity::WindDirection) {
        v = std::fmod(v, 360.0);
        if (v < 0.0)
            v += 360.0;
    }
    return v;
}

bool SimAuxSensor::read(AuxSnapshot *out, std::string *err)
{
    if (!m_open) {
        setErr(err, "辅助传感器未打开");
        return false;
    }
    if (m_faultLost) {
        setErr(err, "仿真辅助传感器：设备无响应（故障注入）");
        return false;
    }
    if (!m_timeSet)
        m_t += 1.0;

    AuxSnapshot snap;
    snap.hostTimeMs = static_cast<int64_t>(std::llround(m_t * 1000.0));
    snap.readings.reserve(m_channels.size());
    for (std::size_t i = 0; i < m_channels.size(); ++i) {
        const AuxChannelConfig &ch = m_channels[i];
        AuxReading r;
        r.name = ch.name;
        r.quantity = ch.quantity;
        r.unit = auxEffectiveUnit(ch);
        if (m_channelFault.count(ch.name)) {
            r.value = std::numeric_limits<double>::quiet_NaN();
        } else {
            const auto it = m_forced.find(ch.name);
            r.value = it != m_forced.end() ? it->second : simulate(ch, i);
        }
        r.status = classifyAuxValue(ch, r.value);
        if (r.status == AuxStatus::Error) {
            r.value = std::numeric_limits<double>::quiet_NaN();
            r.detail = std::string(auxQuantityName(ch.quantity)) + "通道 “" + ch.name + "” 读取失败";
        } else if (r.status == AuxStatus::OutOfRange) {
            r.detail = std::string(auxQuantityName(ch.quantity)) + "通道 “" + ch.name + "” 读数 "
                       + formatAuxNumber(r.value) + " " + r.unit + " 超出合理范围 ["
                       + formatAuxNumber(ch.minValid) + ", " + formatAuxNumber(ch.maxValid) + "]";
        }
        snap.readings.push_back(std::move(r));
    }
    *out = std::move(snap);
    return true;
}

// ---------------------------------------------------------------- SimLaserControl

SimLaserControl::SimLaserControl(double minVoltage, double maxVoltage)
    : m_min(minVoltage)
    , m_max(maxVoltage)
{
}

std::string SimLaserControl::model() const
{
    return "仿真激光控制";
}

bool SimLaserControl::open(std::string *err)
{
    if (m_faultLost) {
        setErr(err, "仿真激光控制：设备无响应（故障注入）");
        return false;
    }
    if (!std::isfinite(m_min) || !std::isfinite(m_max) || !(m_min < m_max)) {
        setErr(err, "仿真激光控制：输出电压范围无效");
        return false;
    }
    m_open = true;
    return true;
}

void SimLaserControl::close()
{
    // 关闭时先关断激光，避免无人值守时持续出光
    m_emission = false;
    m_open = false;
}

bool SimLaserControl::setVoltage(double volts, std::string *err)
{
    if (!m_open) {
        setErr(err, "激光控制未打开");
        return false;
    }
    if (!std::isfinite(volts)) {
        setErr(err, "扫描电压不是有限数");
        return false;
    }
    if (volts < m_min || volts > m_max) {
        setErr(err, "扫描电压 " + formatAuxNumber(volts) + " V 超出输出范围 [" + formatAuxNumber(m_min) + ", "
                        + formatAuxNumber(m_max) + "] V");
        return false;
    }
    if (m_faultLost) {
        setErr(err, "仿真激光控制：设备无响应（故障注入）");
        return false;
    }
    m_voltage = volts;
    if (m_history.size() >= kMaxHistory)
        m_history.erase(m_history.begin(), m_history.begin() + static_cast<std::ptrdiff_t>(kMaxHistory / 2));
    m_history.push_back(volts);
    return true;
}

bool SimLaserControl::setEmission(bool on, std::string *err)
{
    if (!m_open) {
        setErr(err, "激光控制未打开");
        return false;
    }
    if (m_faultLost) {
        setErr(err, "仿真激光控制：设备无响应（故障注入）");
        return false;
    }
    m_emission = on;
    return true;
}

// ---------------------------------------------------------------- 扫描

std::string validate(const LaserScanConfig &cfg)
{
    if (!std::isfinite(cfg.startVoltage) || !std::isfinite(cfg.stopVoltage))
        return "扫描起止电压必须是有限数";
    if (cfg.startVoltage == cfg.stopVoltage)
        return "扫描起止电压不能相同";
    if (cfg.steps < 2 || cfg.steps > kMaxScanSteps)
        return "扫描点数必须在 2 到 " + std::to_string(kMaxScanSteps) + " 之间";
    if (!std::isfinite(cfg.dwell_ms) || cfg.dwell_ms <= 0.0 || cfg.dwell_ms > 60000.0)
        return "每点停留时间必须在 0 到 60000 ms 之间（不含 0）";
    if (!std::isfinite(cfg.wavenumberAt0V))
        return "波数标定截距必须是有限数";
    if (!std::isfinite(cfg.wavenumberPerVolt) || cfg.wavenumberPerVolt == 0.0)
        return "波数标定斜率必须是非零有限数";
    return std::string();
}

double scanVoltage(const LaserScanConfig &cfg, int index)
{
    if (cfg.steps < 2)
        return cfg.startVoltage;
    if (index <= 0)
        return cfg.startVoltage;
    if (index >= cfg.steps - 1)
        return cfg.stopVoltage;   // 末点精确等于终点，不受累积舍入影响
    const double frac = static_cast<double>(index) / static_cast<double>(cfg.steps - 1);
    return cfg.startVoltage + (cfg.stopVoltage - cfg.startVoltage) * frac;
}

double voltageToWavenumber(const LaserScanConfig &cfg, double volts)
{
    return cfg.wavenumberAt0V + cfg.wavenumberPerVolt * volts;
}

double wavenumberToVoltage(const LaserScanConfig &cfg, double wavenumber)
{
    if (cfg.wavenumberPerVolt == 0.0)
        return std::numeric_limits<double>::quiet_NaN();
    return (wavenumber - cfg.wavenumberAt0V) / cfg.wavenumberPerVolt;
}

LaserScanner::LaserScanner(ILaserControl *laser)
    : m_laser(laser)
{
}

bool LaserScanner::start(const LaserScanConfig &cfg, std::string *err)
{
    if (!m_laser) {
        setErr(err, "没有激光控制设备");
        return false;
    }
    const std::string e = validate(cfg);
    if (!e.empty()) {
        setErr(err, e);
        return false;
    }
    if (!m_laser->isOpen()) {
        setErr(err, "激光控制未打开");
        return false;
    }
    const double lo = std::fmin(cfg.startVoltage, cfg.stopVoltage);
    const double hi = std::fmax(cfg.startVoltage, cfg.stopVoltage);
    if (lo < m_laser->minVoltage() || hi > m_laser->maxVoltage()) {
        setErr(err, "扫描电压范围 [" + formatAuxNumber(lo) + ", " + formatAuxNumber(hi) + "] V 超出设备输出范围 ["
                        + formatAuxNumber(m_laser->minVoltage()) + ", " + formatAuxNumber(m_laser->maxVoltage())
                        + "] V");
        return false;
    }
    std::string e2;
    if (!m_laser->setVoltage(scanVoltage(cfg, 0), &e2)) {
        setErr(err, "扫描起点输出失败：" + e2);
        return false;
    }
    m_cfg = cfg;
    m_index = 0;
    m_cycle = 0;
    m_running = true;
    return true;
}

bool LaserScanner::next(std::string *err)
{
    if (!m_running) {
        setErr(err, "扫描未运行");
        return false;
    }
    int nextIndex = m_index + 1;
    bool wrapped = false;
    if (nextIndex >= m_cfg.steps) {
        nextIndex = 0;
        wrapped = true;
    }
    std::string e;
    if (!m_laser->setVoltage(scanVoltage(m_cfg, nextIndex), &e)) {
        stop();
        setErr(err, "扫描第 " + std::to_string(nextIndex) + " 点输出失败，扫描已停止：" + e);
        return false;
    }
    m_index = nextIndex;
    if (wrapped)
        ++m_cycle;
    return true;
}

void LaserScanner::stop()
{
    m_running = false;
    m_index = -1;
}

double LaserScanner::currentVoltage() const
{
    if (!m_running)
        return std::numeric_limits<double>::quiet_NaN();
    return scanVoltage(m_cfg, m_index);
}

double LaserScanner::currentWavenumber() const
{
    if (!m_running)
        return std::numeric_limits<double>::quiet_NaN();
    return voltageToWavenumber(m_cfg, scanVoltage(m_cfg, m_index));
}

} // namespace crds
