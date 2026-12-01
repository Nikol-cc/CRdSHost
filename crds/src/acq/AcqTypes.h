// 采集层公共类型（纯 C++17，不依赖 Qt）
#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace crds {

enum class TriggerEdge { Rising, Falling };

constexpr double kMinSampleRate = 1e3;   // 1 kSa/s
constexpr double kMaxSampleRate = 80e6;  // 80 MSa/s
constexpr int kMaxAverages = 500;
constexpr int kMaxRecordLength = 4 * 1024 * 1024;

// 采集参数（规格书 3.2-3）
struct AcqConfig {
    double sampleRate = 10e6;   // Sa/s
    int recordLength = 4000;    // 单次采集点数
    int preTrigger = 200;       // 触发前点数
    int averages = 10;          // 叠加平均次数 1~500
    TriggerEdge edge = TriggerEdge::Rising;
    double triggerLevel = 1.5;  // V
    double eventRate = 500.0;   // 衰荡事件重复频率 Hz（仿真用；真卡由外部触发决定）
};

// 返回空字符串表示参数合法，否则返回中文错误说明
std::string validate(const AcqConfig &cfg);

// 一次触发采到的原始数据
struct Record {
    uint64_t seq = 0;
    int64_t hostTimeMs = 0;     // 本机时间，ms since epoch
    double dt = 1e-7;           // 采样间隔 s
    int preTrigger = 0;         // 触发点在数组中的下标
    double wavenumber = 0.0;    // 当前激光波数 cm^-1
    int scanIndex = -1;         // 扫描点序号；-1 表示固定波长
    uint64_t scanCycle = 0;     // 扫描周期序号
    uint64_t configVersion = 0; // 采集/仿真参数版本：参数每改一次加 1，用来切分新旧数据
    std::vector<float> signal;  // 光电信号 V
    std::vector<float> ttl;     // 触发通道 V
};

enum class FaultCode {
    None = 0,
    ChannelOpen,          // 通道断路 / 无信号
    TriggerLost,          // 触发丢失
    SampleRateOutOfRange, // 采样率超限
    ClockError,           // 采样时钟异常
    QueueOverflow,        // 处理不过来，队列丢数
    DeviceLost,           // 硬件掉线
    LowSnr,               // 信噪比低于阈值（光路需调节）
};

const char *faultName(FaultCode code);

} // namespace crds
