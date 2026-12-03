#include "DaqmxLaserControl.h"

#include <cmath>
#include <limits>
#include <utility>

namespace crds {

namespace {

void setErr(std::string *err, const std::string &msg)
{
    if (err)
        *err = msg;
}

} // namespace

DaqmxLaserControl::DaqmxLaserControl(const daqmx::Api *api, DaqmxLaserOptions opt)
    : m_api(api)
    , m_opt(std::move(opt))
    , m_voltage(std::numeric_limits<double>::quiet_NaN())
{
}

DaqmxLaserControl::~DaqmxLaserControl()
{
    close();
}

std::string DaqmxLaserControl::model() const
{
    return "NI-DAQmx 激光控制 " + aoPhysicalChannel();
}

std::string DaqmxLaserControl::aoPhysicalChannel() const
{
    return m_opt.device + "/" + m_opt.aoChannel;
}

std::string DaqmxLaserControl::doPhysicalLine() const
{
    if (m_opt.emissionLine.empty())
        return std::string();
    return m_opt.device + "/" + m_opt.emissionLine;
}

bool DaqmxLaserControl::validateOptions(const DaqmxLaserOptions &opt, std::string *err)
{
    if (opt.device.empty()) {
        setErr(err, "激光控制：设备名为空");
        return false;
    }
    if (opt.aoChannel.empty()) {
        setErr(err, "激光控制：AO 通道为空");
        return false;
    }
    if (!std::isfinite(opt.minVoltage) || !std::isfinite(opt.maxVoltage) || !(opt.minVoltage < opt.maxVoltage)) {
        setErr(err, "激光控制：输出电压范围无效，下限必须小于上限");
        return false;
    }
    if (opt.minVoltage < -kDaqmxAoLimitV || opt.maxVoltage > kDaqmxAoLimitV) {
        setErr(err, "激光控制：输出电压范围 [" + formatAuxNumber(opt.minVoltage) + ", " + formatAuxNumber(opt.maxVoltage)
                        + "] V 超出 6363 AO 的 ±10 V");
        return false;
    }
    if (!std::isfinite(opt.writeTimeoutS) || opt.writeTimeoutS <= 0.0) {
        setErr(err, "激光控制：写入超时必须大于 0");
        return false;
    }
    return true;
}

bool DaqmxLaserControl::check(daqmx::int32 code, const std::string &what, std::string *err) const
{
    if (code >= 0)
        return true;  // 正数为警告，不影响输出
    setErr(err, what + "失败：" + daqmx::errorText(*m_api, code));
    return false;
}

void DaqmxLaserControl::clearTasks()
{
    if (m_api && m_api->ClearTask) {
        if (m_doTask)
            m_api->ClearTask(m_doTask);
        if (m_aoTask)
            m_api->ClearTask(m_aoTask);
    }
    m_doTask = nullptr;
    m_aoTask = nullptr;
}

bool DaqmxLaserControl::open(std::string *err)
{
    close();
    if (!m_api || !m_api->completeLaser()) {
        setErr(err, "NI-DAQmx 驱动未加载，或缺少激光控制所需的函数（AO / DO 输出），请安装或升级 NI-DAQmx");
        return false;
    }
    if (!validateOptions(m_opt, err))
        return false;

    const std::string ao = aoPhysicalChannel();
    if (!check(m_api->CreateTask("", &m_aoTask), "创建激光扫描 AO 任务", err)) {
        m_aoTask = nullptr;
        return false;
    }
    if (!check(m_api->CreateAOVoltageChan(m_aoTask, ao.c_str(), "", m_opt.minVoltage, m_opt.maxVoltage,
                                          daqmx::Val_Volts, nullptr),
               "配置激光扫描电压通道 " + ao, err)) {
        clearTasks();
        return false;
    }

    if (!m_opt.emissionLine.empty()) {
        const std::string line = doPhysicalLine();
        if (!check(m_api->CreateTask("", &m_doTask), "创建出光控制 DO 任务", err)) {
            m_doTask = nullptr;
            clearTasks();
            return false;
        }
        if (!check(m_api->CreateDOChan(m_doTask, line.c_str(), "", daqmx::Val_ChanForAllLines),
                   "配置出光控制线 " + line, err)) {
            clearTasks();
            return false;
        }
        // 打开时先输出“关断”，不让激光处于不确定的出光状态
        if (!writeEmission(false, err)) {
            clearTasks();
            return false;
        }
    }
    m_open = true;
    m_emission = false;
    m_voltage = std::numeric_limits<double>::quiet_NaN();
    return true;
}

void DaqmxLaserControl::close()
{
    if (m_doTask)
        writeEmission(false, nullptr);  // 关闭前关断出光；失败也继续清任务
    clearTasks();
    m_open = false;
    m_emission = false;
}

bool DaqmxLaserControl::setVoltage(double volts, std::string *err)
{
    if (!m_open) {
        setErr(err, "激光控制未打开");
        return false;
    }
    if (!std::isfinite(volts)) {
        setErr(err, "扫描电压不是有限数");
        return false;
    }
    if (volts < m_opt.minVoltage || volts > m_opt.maxVoltage) {
        setErr(err, "扫描电压 " + formatAuxNumber(volts) + " V 超出输出范围 [" + formatAuxNumber(m_opt.minVoltage) + ", "
                        + formatAuxNumber(m_opt.maxVoltage) + "] V");
        return false;
    }
    if (!check(m_api->WriteAnalogScalarF64(m_aoTask, 1, m_opt.writeTimeoutS, volts, nullptr),
               "输出扫描电压 " + formatAuxNumber(volts) + " V", err))
        return false;
    m_voltage = volts;
    return true;
}

bool DaqmxLaserControl::writeEmission(bool on, std::string *err)
{
    const daqmx::uInt8 level = static_cast<daqmx::uInt8>((on == m_opt.emissionActiveHigh) ? 1 : 0);
    daqmx::int32 written = 0;
    if (!check(m_api->WriteDigitalLines(m_doTask, 1, 1, m_opt.writeTimeoutS, daqmx::Val_GroupByChannel, &level,
                                        &written, nullptr),
               on ? "打开激光出光" : "关断激光出光", err))
        return false;
    if (written != 1) {
        setErr(err, std::string(on ? "打开激光出光" : "关断激光出光") + "失败：驱动未写入数据");
        return false;
    }
    return true;
}

bool DaqmxLaserControl::setEmission(bool on, std::string *err)
{
    if (!m_open) {
        setErr(err, "激光控制未打开");
        return false;
    }
    if (!m_doTask) {
        setErr(err, "未配置出光控制线，不能由本卡控制激光出光");
        return false;
    }
    if (!writeEmission(on, err))
        return false;
    m_emission = on;
    return true;
}

} // namespace crds
