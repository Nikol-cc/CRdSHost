#include "AcqTypes.h"

#include <cmath>
#include <sstream>

namespace crds {

std::string validate(const AcqConfig &cfg)
{
    std::ostringstream os;
    if (!(cfg.sampleRate >= kMinSampleRate && cfg.sampleRate <= kMaxSampleRate))
        os << "采样率超出范围（1 kSa/s ~ 80 MSa/s）：" << cfg.sampleRate << " Sa/s";
    else if (cfg.recordLength < 16 || cfg.recordLength > kMaxRecordLength)
        os << "单次采集点数超出范围（16 ~ " << kMaxRecordLength << "）：" << cfg.recordLength;
    else if (cfg.preTrigger < 0 || cfg.preTrigger >= cfg.recordLength - 8)
        os << "触发前点数必须在 0 ~ 采集点数-8 之间：" << cfg.preTrigger;
    else if (cfg.averages < 1 || cfg.averages > kMaxAverages)
        os << "叠加平均次数超出范围（1 ~ 500）：" << cfg.averages;
    else if (!(cfg.eventRate > 0.0 && cfg.eventRate <= 1e5))
        os << "重复频率超出范围（0 ~ 100 kHz）：" << cfg.eventRate;
    else if (!std::isfinite(cfg.triggerLevel))
        os << "触发阈值无效";
    return os.str();
}

const char *faultName(FaultCode code)
{
    switch (code) {
    case FaultCode::None: return "正常";
    case FaultCode::ChannelOpen: return "通道断路/无信号";
    case FaultCode::TriggerLost: return "触发丢失";
    case FaultCode::SampleRateOutOfRange: return "采样速率超限";
    case FaultCode::ClockError: return "采样时钟异常";
    case FaultCode::QueueOverflow: return "数据队列溢出";
    case FaultCode::DeviceLost: return "采集硬件掉线";
    case FaultCode::LowSnr: return "信噪比过低";
    }
    return "未知故障";
}

} // namespace crds
