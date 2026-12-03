// NI-DAQmx C 接口的运行时加载（样机采集卡 PCIe-6363，方案 004 第 0、2 节）
// 只声明用到的函数和常量，原型按 NI-DAQmx C Reference 自写，不引用 NI 头文件；
// 运行时用 dlopen / LoadLibrary 加载 NI 驱动库，没装 NI-DAQmx 的电脑也能编译、运行（只能用仿真卡）。
// 纯 C++17，不依赖 Qt。
#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace crds::daqmx {

using TaskHandle = void *;
using uInt8 = std::uint8_t;
using int32 = std::int32_t;
using uInt32 = std::uint32_t;
using uInt64 = std::uint64_t;
using bool32 = std::uint32_t;
using float64 = double;

// 常量取值与 NIDAQmx.h 一致
constexpr int32 Val_Rising = 10280;
constexpr int32 Val_Falling = 10171;
constexpr int32 Val_FiniteSamps = 10178;
constexpr int32 Val_ContSamps = 10123;
constexpr int32 Val_Volts = 10348;
constexpr int32 Val_Cfg_Default = -1;
constexpr int32 Val_RSE = 10083;
constexpr int32 Val_NRSE = 10078;
constexpr int32 Val_Diff = 10106;
constexpr int32 Val_ChanPerLine = 0;
constexpr int32 Val_ChanForAllLines = 1;
constexpr bool32 Val_GroupByChannel = 0;
constexpr bool32 Val_GroupByScanNumber = 1;  // 交错存放：s0c0 s0c1 s1c0 …，部分读取时布局也明确

// 用到的错误码（负数为错误，正数为警告），取值与 NIDAQmx.h 一致
constexpr int32 Err_SamplesNotYetAvailable = -200284;  // 读超时：等不到触发 / 数据
constexpr int32 Err_SamplesNoLongerAvailable = -200279; // 板载缓冲溢出，数据被覆盖
constexpr int32 Err_DeviceNotAvailable = -201003;       // 设备无法访问（掉线、被拔出）
constexpr int32 Err_LibraryNotPresent = -200090;        // DAQmxErrorLibraryNotPresent：DAQmx 运行库不存在
constexpr int32 Err_FunctionNotInLibrary = -200091;     // DAQmxErrorFunctionNotInLibrary：驱动版本过旧
constexpr int32 Err_InvalidDeviceID = -200220;          // DAQmxErrorInvalidDeviceID：设备名不存在
constexpr int32 Err_DevAbsentOrUnavailable = -200324;   // DAQmxErrorDevAbsentOrUnavailable
constexpr int32 Err_ResourceReserved = -50103;          // DAQmxErrorPALResourceReserved：设备被别的程序占用

// 函数表：真实现指向 NI 驱动库里的函数，测试里指向假实现
struct Api {
    int32 (*CreateTask)(const char *taskName, TaskHandle *task) = nullptr;
    int32 (*ClearTask)(TaskHandle task) = nullptr;
    int32 (*StartTask)(TaskHandle task) = nullptr;
    int32 (*StopTask)(TaskHandle task) = nullptr;
    int32 (*CreateAIVoltageChan)(TaskHandle task, const char *physicalChannel, const char *nameToAssign,
                                 int32 terminalConfig, float64 minVal, float64 maxVal, int32 units,
                                 const char *customScaleName) = nullptr;
    int32 (*CfgSampClkTiming)(TaskHandle task, const char *source, float64 rate, int32 activeEdge, int32 sampleMode,
                              uInt64 sampsPerChan) = nullptr;
    int32 (*CfgDigEdgeStartTrig)(TaskHandle task, const char *triggerSource, int32 triggerEdge) = nullptr;
    int32 (*SetStartTrigRetriggerable)(TaskHandle task, bool32 data) = nullptr;
    int32 (*GetSampClkRate)(TaskHandle task, float64 *data) = nullptr;
    int32 (*ReadAnalogF64)(TaskHandle task, int32 numSampsPerChan, float64 timeout, bool32 fillMode,
                           float64 *readArray, uInt32 arraySizeInSamps, int32 *sampsPerChanRead,
                           bool32 *reserved) = nullptr;
    int32 (*GetExtendedErrorInfo)(char *errorString, uInt32 bufferSize) = nullptr;
    int32 (*GetSysDevNames)(char *data, uInt32 bufferSize) = nullptr;
    int32 (*GetDevProductType)(const char *device, char *data, uInt32 bufferSize) = nullptr;
    int32 (*GetDevSerialNum)(const char *device, uInt32 *data) = nullptr;
    int32 (*SelfTestDevice)(const char *device) = nullptr;
    int32 (*ResetDevice)(const char *device) = nullptr;

    // 以下为激光控制（AO 扫描电压、DO 出光开关，S2.9b）用的可选函数：驱动库里没有时只影响激光控制，不影响采集卡
    int32 (*CreateAOVoltageChan)(TaskHandle task, const char *physicalChannel, const char *nameToAssign,
                                 float64 minVal, float64 maxVal, int32 units, const char *customScaleName) = nullptr;
    int32 (*WriteAnalogScalarF64)(TaskHandle task, bool32 autoStart, float64 timeout, float64 value,
                                  bool32 *reserved) = nullptr;
    int32 (*CreateDOChan)(TaskHandle task, const char *lines, const char *nameToAssign, int32 lineGrouping) = nullptr;
    int32 (*WriteDigitalLines)(TaskHandle task, int32 numSampsPerChan, bool32 autoStart, float64 timeout,
                               bool32 dataLayout, const uInt8 *writeArray, int32 *sampsPerChanWritten,
                               bool32 *reserved) = nullptr;

    // 采集卡所需的函数指针都已解析（不含上面的可选函数）
    bool complete() const;
    // 激光控制所需的函数指针都已解析
    bool completeLaser() const;
};

// 已加载的驱动库。析构时卸载；Api 指针在其生命周期内有效。
class Library {
public:
    Library() = default;
    ~Library();
    Library(const Library &) = delete;
    Library &operator=(const Library &) = delete;

    // path 为空时按平台默认名依次尝试（Linux: libnidaqmx.so / libnidaqmx.so.1；Windows: nicaiu.dll）。
    // 失败返回 false，err 写明原因（库找不到、缺少哪个函数）。
    bool load(const std::string &path, std::string *err);
    void unload();
    bool loaded() const { return m_handle != nullptr; }
    const Api &api() const { return m_api; }
    // 实际加载的库文件（Windows 上为完整路径，便于发现程序目录里混入的旧 nicaiu.dll）
    std::string loadedPath() const { return m_path; }

    static std::vector<std::string> defaultCandidates();

private:
    void *m_handle = nullptr;
    Api m_api;
    std::string m_path;
};

// 取驱动的扩展错误说明；api 不完整时返回错误码文本。
// 常见错误码另附中文原因和处理办法（errorHint），驱动扩展说明为空时也能看懂
std::string errorText(const Api &api, int32 code);

// 常见 NI-DAQmx 错误码的中文原因和处理办法；不认识的错误码返回空字符串
std::string errorHint(int32 code);

// 是否属于“设备掉线 / 不可访问”一类错误（按 NI-DAQmx 错误码；现场遇到新的掉线码再补）
bool isDeviceLostError(int32 code);

// 解析 GetSysDevNames 返回的 "Dev1, Dev2" 列表
std::vector<std::string> splitDeviceNames(const std::string &list);

} // namespace crds::daqmx
