#include "DaqmxApi.h"

#include <cstring>
#include <sstream>

#if defined(_WIN32)
#  define WIN32_LEAN_AND_MEAN
#  include <windows.h>
#else
#  include <dlfcn.h>
#endif

namespace crds::daqmx {

namespace {

void *openLib(const std::string &path, std::string *why)
{
#if defined(_WIN32)
    HMODULE h = LoadLibraryA(path.c_str());
    if (!h && why) {
        std::ostringstream os;
        os << "LoadLibrary 失败，错误码 " << GetLastError();
        *why = os.str();
    }
    return reinterpret_cast<void *>(h);
#else
    void *h = dlopen(path.c_str(), RTLD_NOW | RTLD_LOCAL);
    if (!h && why) {
        const char *e = dlerror();
        *why = e ? e : "dlopen 失败";
    }
    return h;
#endif
}

void closeLib(void *h)
{
    if (!h)
        return;
#if defined(_WIN32)
    FreeLibrary(reinterpret_cast<HMODULE>(h));
#else
    dlclose(h);
#endif
}

void *findSym(void *h, const char *name)
{
#if defined(_WIN32)
    FARPROC f = GetProcAddress(reinterpret_cast<HMODULE>(h), name);
    void *p = nullptr;
    static_assert(sizeof f == sizeof p, "函数指针与数据指针大小不同");
    std::memcpy(&p, &f, sizeof p);
    return p;
#else
    return dlsym(h, name);
#endif
}

// 实际加载的库文件路径（Windows 上按搜索顺序可能加载到程序目录里的旧 nicaiu.dll，报错时要能看出来）
std::string modulePath(void *h, const std::string &requested)
{
#if defined(_WIN32)
    // 宽字符取路径再转 UTF-8：界面按 UTF-8 显示，含中文的目录也不会乱码
    wchar_t wbuf[MAX_PATH] = {};
    const DWORD n = GetModuleFileNameW(reinterpret_cast<HMODULE>(h), wbuf, MAX_PATH);
    if (n > 0 && n < MAX_PATH) {
        const int len = WideCharToMultiByte(CP_UTF8, 0, wbuf, static_cast<int>(n), nullptr, 0, nullptr, nullptr);
        if (len > 0) {
            std::string out(static_cast<size_t>(len), '\0');
            WideCharToMultiByte(CP_UTF8, 0, wbuf, static_cast<int>(n), &out[0], len, nullptr, nullptr);
            return out;
        }
    }
#else
    (void)h;
#endif
    return requested;
}

template <typename F>
bool resolve(void *h, const char *name, F &fn, std::vector<std::string> &missing)
{
    void *p = findSym(h, name);
    if (!p) {
        missing.emplace_back(name);
        return false;
    }
    // 用 memcpy 而不是 reinterpret_cast，避免 -Wpedantic 对象指针转函数指针的警告
    static_assert(sizeof(F) == sizeof(void *), "函数指针与数据指针大小不同");
    std::memcpy(&fn, &p, sizeof p);
    return true;
}

} // namespace

bool Api::complete() const
{
    return CreateTask && ClearTask && StartTask && StopTask && CreateAIVoltageChan && CfgSampClkTiming &&
           CfgDigEdgeStartTrig && SetStartTrigRetriggerable && GetSampClkRate && ReadAnalogF64 &&
           GetExtendedErrorInfo && GetSysDevNames && GetDevProductType && GetDevSerialNum && SelfTestDevice &&
           ResetDevice;
}

bool Api::completeLaser() const
{
    return CreateTask && ClearTask && GetExtendedErrorInfo && CreateAOVoltageChan && WriteAnalogScalarF64
           && CreateDOChan && WriteDigitalLines;
}

Library::~Library()
{
    unload();
}

std::vector<std::string> Library::defaultCandidates()
{
#if defined(_WIN32)
    return {"nicaiu.dll"};
#else
    return {"libnidaqmx.so", "libnidaqmx.so.1"};
#endif
}

bool Library::load(const std::string &path, std::string *err)
{
    unload();
    const std::vector<std::string> candidates = path.empty() ? defaultCandidates() : std::vector<std::string>{path};
    std::string reasons;
    for (const std::string &c : candidates) {
        std::string why;
        void *h = openLib(c, &why);
        if (!h) {
            reasons += "\n  " + c + "：" + why;
            continue;
        }
        Api a;
        std::vector<std::string> missing;
        resolve(h, "DAQmxCreateTask", a.CreateTask, missing);
        resolve(h, "DAQmxClearTask", a.ClearTask, missing);
        resolve(h, "DAQmxStartTask", a.StartTask, missing);
        resolve(h, "DAQmxStopTask", a.StopTask, missing);
        resolve(h, "DAQmxCreateAIVoltageChan", a.CreateAIVoltageChan, missing);
        resolve(h, "DAQmxCfgSampClkTiming", a.CfgSampClkTiming, missing);
        resolve(h, "DAQmxCfgDigEdgeStartTrig", a.CfgDigEdgeStartTrig, missing);
        resolve(h, "DAQmxSetStartTrigRetriggerable", a.SetStartTrigRetriggerable, missing);
        resolve(h, "DAQmxGetSampClkRate", a.GetSampClkRate, missing);
        resolve(h, "DAQmxReadAnalogF64", a.ReadAnalogF64, missing);
        resolve(h, "DAQmxGetExtendedErrorInfo", a.GetExtendedErrorInfo, missing);
        resolve(h, "DAQmxGetSysDevNames", a.GetSysDevNames, missing);
        resolve(h, "DAQmxGetDevProductType", a.GetDevProductType, missing);
        resolve(h, "DAQmxGetDevSerialNum", a.GetDevSerialNum, missing);
        resolve(h, "DAQmxSelfTestDevice", a.SelfTestDevice, missing);
        resolve(h, "DAQmxResetDevice", a.ResetDevice, missing);
        // 激光控制用的可选函数：缺少时不影响采集卡加载，DaqmxLaserControl::open 会报错
        std::vector<std::string> optionalMissing;
        resolve(h, "DAQmxCreateAOVoltageChan", a.CreateAOVoltageChan, optionalMissing);
        resolve(h, "DAQmxWriteAnalogScalarF64", a.WriteAnalogScalarF64, optionalMissing);
        resolve(h, "DAQmxCreateDOChan", a.CreateDOChan, optionalMissing);
        resolve(h, "DAQmxWriteDigitalLines", a.WriteDigitalLines, optionalMissing);
        if (!missing.empty()) {
            closeLib(h);
            std::string list;
            for (const auto &m : missing)
                list += (list.empty() ? "" : ", ") + m;
            reasons += "\n  " + c + "：缺少函数 " + list;
            continue;
        }
        m_handle = h;
        m_api = a;
        m_path = modulePath(h, c);
        return true;
    }
    if (err)
        *err = "无法加载 NI-DAQmx 驱动库（请确认已安装 NI-DAQmx：Windows 版或 Linux 版）：" + reasons;
    return false;
}

void Library::unload()
{
    closeLib(m_handle);
    m_handle = nullptr;
    m_api = Api();
    m_path.clear();
}

std::string errorHint(int32 code)
{
    switch (code) {
    case Err_LibraryNotPresent:
        return "NI-DAQmx 驱动未安装或安装不完整：能加载驱动库，但其中的 DAQmx 运行库不存在，"
               "常见于只装了其他 NI 软件附带的 nicaiu.dll。请安装完整的 NI-DAQmx 驱动，并在 NI MAX 中确认能看到采集卡；"
               "本机没有 NI 采集卡时，把“采集卡”类型选为“仿真卡”即可";
    case Err_FunctionNotInLibrary:
        return "NI-DAQmx 驱动版本过旧，缺少所需的函数，请升级 NI-DAQmx";
    case Err_InvalidDeviceID:
        return "设备名不存在，请在 NI MAX 中确认设备名和序列号";
    case Err_DeviceNotAvailable:
    case Err_DevAbsentOrUnavailable:
        return "采集卡无法访问：可能已拔出、掉电或在系统中被禁用，请在 NI MAX 中检查设备状态";
    case Err_ResourceReserved:
        return "采集卡被占用：可能有其他程序（例如 NI MAX 测试面板、另一个上位机）正在使用这张卡，请关闭后重试";
    default:
        return std::string();
    }
}

std::string errorText(const Api &api, int32 code)
{
    std::ostringstream os;
    os << "DAQmx 错误 " << code;
    const std::string hint = errorHint(code);
    if (!hint.empty())
        os << "（" << hint << "）";
    if (api.GetExtendedErrorInfo) {
        char buf[2048] = {};
        api.GetExtendedErrorInfo(buf, sizeof buf);
        if (buf[0])
            os << "：" << buf;
    }
    return os.str();
}

bool isDeviceLostError(int32 code)
{
    return code == Err_DeviceNotAvailable;
}

std::vector<std::string> splitDeviceNames(const std::string &list)
{
    std::vector<std::string> out;
    std::string cur;
    auto flush = [&] {
        const auto b = cur.find_first_not_of(" \t");
        const auto e = cur.find_last_not_of(" \t");
        if (b != std::string::npos)
            out.push_back(cur.substr(b, e - b + 1));
        cur.clear();
    };
    for (char c : list) {
        if (c == ',')
            flush();
        else
            cur += c;
    }
    flush();
    return out;
}

} // namespace crds::daqmx
