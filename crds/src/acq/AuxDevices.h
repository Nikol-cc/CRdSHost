// 外部辅助设备抽象（规格书 3.9、3.8-2；方案 004 第 4 节）
// - IAuxSensor：温度、压力、流速、气象等慢变量，按通道读一次快照，写进元数据
// - ILaserControl：激光扫描电压（AO）输出和激光开关（关断）
// - LaserScanner：在 ILaserControl 上按步推进波长扫描，不自己开线程
// 接口方式（6363 AI/AO、串口、网口）待需方确认，这里先给接口和仿真实现；
// NI-DAQmx 实现放在后续子任务（S2.9b）。纯 C++17，不依赖 Qt。
#pragma once

#include <cstdint>
#include <map>
#include <random>
#include <string>
#include <utility>
#include <vector>

namespace crds {

// ---------------------------------------------------------------- 辅助传感器

enum class AuxQuantity {
    Temperature,    // 温度 °C
    Pressure,       // 压力 kPa
    FlowRate,       // 流速 L/min
    Humidity,       // 相对湿度 %RH
    WindSpeed,      // 风速 m/s
    WindDirection,  // 风向 °
    Other,          // 其他（单位由配置给出）
};

const char *auxQuantityName(AuxQuantity q);   // 中文名，例如“温度”
const char *auxQuantityUnit(AuxQuantity q);   // 默认单位，例如“°C”；Other 为空

constexpr int kMaxAuxChannels = 64;
constexpr int kMaxAuxNameLength = 64;

// 一个辅助测量通道
struct AuxChannelConfig {
    std::string name;            // 元数据键，只能用 [A-Za-z0-9_]，以字母开头，例如 cell_temp
    AuxQuantity quantity = AuxQuantity::Other;
    std::string unit;            // 为空时用 auxQuantityUnit(quantity)
    std::string source;          // 物理来源，例如 "Dev1/ai2"、"COM3"；仿真卡可为空
    double gain = 1.0;           // 电压输入时的线性换算：值 = gain × 电压 + offset
    double offset = 0.0;
    double minValid = -1e9;      // 合理范围；读数超出时状态为 OutOfRange
    double maxValid = 1e9;
};

// 有效单位：unit 非空用 unit，否则用默认单位
std::string auxEffectiveUnit(const AuxChannelConfig &ch);

// 返回空字符串表示合法，否则返回中文错误说明（指出第几个通道、哪个字段）
std::string validate(const AuxChannelConfig &ch);
std::string validate(const std::vector<AuxChannelConfig> &channels);

enum class AuxStatus {
    Ok,           // 正常
    OutOfRange,   // 读到了，但超出合理范围
    Error,        // 这个通道没读到（值为 NaN）
};

const char *auxStatusName(AuxStatus s);   // 中文：“正常”“超范围”“读取失败”

struct AuxReading {
    std::string name;
    AuxQuantity quantity = AuxQuantity::Other;
    std::string unit;
    double value = 0.0;          // 状态为 Error 时为 NaN
    AuxStatus status = AuxStatus::Ok;
    std::string detail;          // 状态不是 Ok 时的中文说明
};

// 按配置判定读数状态（NaN / Inf → Error，超范围 → OutOfRange）
AuxStatus classifyAuxValue(const AuxChannelConfig &ch, double value);

// 一次读取得到的全部通道
struct AuxSnapshot {
    int64_t hostTimeMs = 0;      // 本机时间，ms since epoch（仿真实现填仿真时间 × 1000）
    std::vector<AuxReading> readings;

    const AuxReading *find(const std::string &name) const;
    bool allOk() const;
};

// 快照转成元数据键值对（规格书 3.8-2），用于 TDMS 属性、录制文件头、Excel：
//   aux.<name>         数值，与区域设置无关（%.10g），Error 时为空字符串
//   aux.<name>.unit    单位
//   aux.<name>.status  中文状态
// 顺序与快照一致
std::vector<std::pair<std::string, std::string>> auxMetadata(const AuxSnapshot &snap);

// 与区域设置无关地格式化 double（小数点固定为 '.'；NaN / Inf 返回空字符串）
std::string formatAuxNumber(double v);

class IAuxSensor {
public:
    virtual ~IAuxSensor() = default;

    virtual std::string model() const = 0;
    // 按通道配置打开；配置不合法或设备打不开返回 false，err 写原因
    virtual bool open(const std::vector<AuxChannelConfig> &channels, std::string *err) = 0;
    virtual void close() = 0;
    virtual bool isOpen() const = 0;
    virtual std::vector<AuxChannelConfig> channels() const = 0;
    // 读一次全部通道。设备层失败（未打开、掉线）返回 false 并写 err，out 不变；
    // 单个通道读不到不算设备层失败，该通道状态为 Error
    virtual bool read(AuxSnapshot *out, std::string *err) = 0;
};

// 仿真辅助传感器：每个量在默认值附近按正弦慢漂移 + 高斯噪声；可注入故障
class SimAuxSensor : public IAuxSensor {
public:
    explicit SimAuxSensor(uint32_t seed = 1);

    std::string model() const override;
    bool open(const std::vector<AuxChannelConfig> &channels, std::string *err) override;
    void close() override;
    bool isOpen() const override { return m_open; }
    std::vector<AuxChannelConfig> channels() const override { return m_channels; }
    bool read(AuxSnapshot *out, std::string *err) override;

    // 仿真时间（秒），决定漂移相位；不设置时每次 read 前进 1 秒
    void setSimTime(double t_s);
    void setNoiseEnabled(bool on) { m_noise = on; }
    // 故障注入
    void setFaultDeviceLost(bool on) { m_faultLost = on; }
    void setChannelFault(const std::string &name, bool on);
    // 固定某通道的读数（物理量，不经 gain/offset），用于测试超范围；clearForcedValue 取消
    void setForcedValue(const std::string &name, double value);
    void clearForcedValue(const std::string &name);

    // 某个量的仿真名义值（不含漂移和噪声），例如温度 25 °C、压力 101.325 kPa
    static double nominalValue(AuxQuantity q);

private:
    double simulate(const AuxChannelConfig &ch, std::size_t index);

    std::vector<AuxChannelConfig> m_channels;
    std::map<std::string, double> m_forced;
    std::map<std::string, bool> m_channelFault;
    std::mt19937 m_rng;
    std::normal_distribution<double> m_norm{0.0, 1.0};
    double m_t = 0.0;
    bool m_timeSet = false;
    bool m_open = false;
    bool m_noise = true;
    bool m_faultLost = false;
};

// ---------------------------------------------------------------- 激光控制

class ILaserControl {
public:
    virtual ~ILaserControl() = default;

    virtual std::string model() const = 0;
    virtual bool open(std::string *err) = 0;
    virtual void close() = 0;
    virtual bool isOpen() const = 0;
    // 硬件允许的输出电压范围（6363 AO 为 ±10 V）
    virtual double minVoltage() const = 0;
    virtual double maxVoltage() const = 0;
    // 立即输出扫描电压；未打开、超出硬件范围、非有限值或设备失败时返回 false，输出保持原值
    virtual bool setVoltage(double volts, std::string *err) = 0;
    virtual double voltage() const = 0;          // 最近一次成功输出的电压
    // 激光出光开关（规格书 3.9-2 激光关断）
    virtual bool setEmission(bool on, std::string *err) = 0;
    virtual bool emission() const = 0;
};

class SimLaserControl : public ILaserControl {
public:
    explicit SimLaserControl(double minVoltage = -10.0, double maxVoltage = 10.0);

    std::string model() const override;
    bool open(std::string *err) override;
    void close() override;
    bool isOpen() const override { return m_open; }
    double minVoltage() const override { return m_min; }
    double maxVoltage() const override { return m_max; }
    bool setVoltage(double volts, std::string *err) override;
    double voltage() const override { return m_voltage; }
    bool setEmission(bool on, std::string *err) override;
    bool emission() const override { return m_emission; }

    void setFaultDeviceLost(bool on) { m_faultLost = on; }
    // 成功输出过的电压序列（测试用），上限 kMaxHistory 条，超出丢最早的
    const std::vector<double> &history() const { return m_history; }
    static constexpr std::size_t kMaxHistory = 100000;

private:
    double m_min;
    double m_max;
    double m_voltage = 0.0;
    bool m_open = false;
    bool m_emission = false;
    bool m_faultLost = false;
    std::vector<double> m_history;
};

// 波长扫描（规格书 3.9-3）：电压从 startVoltage 等间隔走到 stopVoltage，共 steps 点，
// 走完一周期回到起点；电压与波数按线性标定换算：ν = wavenumberAt0V + wavenumberPerVolt × V
constexpr int kMaxScanSteps = 100000;

struct LaserScanConfig {
    double startVoltage = 0.0;
    double stopVoltage = 1.0;
    int steps = 51;                       // ≥ 2
    double dwell_ms = 10.0;               // 每点停留时间，由调用方的定时器使用；(0, 60000]
    double wavenumberAt0V = 6251.76;      // cm^-1
    double wavenumberPerVolt = 0.1;       // cm^-1 / V，不能为 0
};

// 只校验配置本身；与硬件范围的比较在 LaserScanner::start 里做
std::string validate(const LaserScanConfig &cfg);
// 第 index 点的电压，index 超出 [0, steps-1] 时夹到端点
double scanVoltage(const LaserScanConfig &cfg, int index);
double voltageToWavenumber(const LaserScanConfig &cfg, double volts);
double wavenumberToVoltage(const LaserScanConfig &cfg, double wavenumber);

class LaserScanner {
public:
    explicit LaserScanner(ILaserControl *laser);

    // 校验配置和硬件范围，输出第一个点；失败时不改变激光输出
    bool start(const LaserScanConfig &cfg, std::string *err);
    // 前进一点；一周期走完回到第 0 点，cycle 加 1。输出失败时停止扫描并返回 false
    bool next(std::string *err);
    void stop();
    bool running() const { return m_running; }

    int index() const { return m_index; }              // 当前点序号，未运行时为 -1
    uint64_t cycle() const { return m_cycle; }          // 已完成的周期数
    double currentVoltage() const;
    double currentWavenumber() const;
    const LaserScanConfig &config() const { return m_cfg; }

private:
    ILaserControl *m_laser;
    LaserScanConfig m_cfg;
    int m_index = -1;
    uint64_t m_cycle = 0;
    bool m_running = false;
};

} // namespace crds
