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
        m_path = c;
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
    case Err_SharedLibraryNotFound:
        return "说明：NI-DAQmx 驱动安装不完整——驱动库（Windows 为 nicaiu.dll）能加载，但它依赖的 NI-DAQmx "
               "组件找不到（常见于只装了 NI MAX 或其他 NI 软件带的运行时、DAQmx 组件被删除、安装中断）。\n"
               "处理：用 NI Package Manager 修复或重新安装 NI-DAQmx，装好后先在 NI MAX 里确认能看到设备；"
               "没有 NI 采集卡时请把类型选为“仿真卡”";
    case Err_SharedLibraryVersionIncorrect:
        return "说明：NI-DAQmx 组件版本不一致（可能装过多个版本或升级中断）。\n"
               "处理：用 NI Package Manager 修复或重新安装 NI-DAQmx";
    default:
        return std::string();
    }
}

std::string errorText(const Api &api, int32 code)
{
    std::ostringstream os;
    os << "DAQmx 错误 " << code;
    if (api.GetExtendedErrorInfo) {
        char buf[2048] = {};
        api.GetExtendedErrorInfo(buf, sizeof buf);
        buf[sizeof buf - 1] = '\0';
        if (buf[0])
            os << "：" << buf;
    }
    const std::string hint = errorHint(code);
    if (!hint.empty())
        os << "\n" << hint;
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
