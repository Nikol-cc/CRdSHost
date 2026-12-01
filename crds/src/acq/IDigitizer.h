// 采集卡抽象接口（采集驱动适配层，规格书 3.1/3.2）
// 仿真卡、NI 数字化仪、以太网下位机都实现这个接口。
#pragma once

#include "AcqTypes.h"

#include <functional>
#include <string>
#include <utility>
#include <vector>

namespace crds {

struct SelfTestItem {
    std::string name;   // 检查项，例如"通道连通性"
    bool pass = false;
    std::string detail;
};

class IDigitizer {
public:
    // 回调在采集线程中调用，实现方不得阻塞太久
    using RecordCallback = std::function<void(Record &&)>;
    using FaultCallback = std::function<void(FaultCode, const std::string &)>;

    virtual ~IDigitizer() = default;

    virtual std::string model() const = 0;
    // serial 为空时打开默认设备；返回 false 时 err 写原因
    virtual bool open(const std::string &serial, std::string *err) = 0;
    virtual void close() = 0;
    // 上电自检：通道连通性、TTL 触发、采样时钟（规格书 3.2-1）
    virtual std::vector<SelfTestItem> selfTest(const AcqConfig &cfg) = 0;
    virtual bool configure(const AcqConfig &cfg, std::string *err) = 0;
    virtual bool start() = 0;
    virtual void stop() = 0;
    virtual bool running() const = 0;

    void setCallbacks(RecordCallback onRecord, FaultCallback onFault)
    {
        m_onRecord = std::move(onRecord);
        m_onFault = std::move(onFault);
    }

protected:
    RecordCallback m_onRecord;
    FaultCallback m_onFault;
};

} // namespace crds
