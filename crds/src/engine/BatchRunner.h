// 离线批量分析的界面支撑（S2.7b）：选文件夹时收集文件、文件列表去重、在后台线程里运行 runBatch。
// 纯 C++17，不依赖 Qt；界面（ui/BatchPage）用定时器轮询 progress() / takeResult()，
// 不在工作线程里碰任何界面对象。文件约定和处理流程见 docs/batch-analysis.md。
#pragma once

#include "BatchAnalysis.h"

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace crds {
namespace batch {

// 一次最多处理的文件数（选文件夹时超过就报错，避免误选整个磁盘）
constexpr size_t kMaxBatchFiles = 20000;

struct CollectResult {
    std::vector<std::string> files;  // UTF-8 路径，按路径排序
    size_t statsSkipped = 0;         // 跳过的分组统计文件 stats_*.txt（没有逐条 τ，不能导入）
};

// 收集目录下可导入的文件（.tdms、.txt，扩展名不区分大小写），跳过 stats_*.txt。
// recursive 为 true 时包括子目录（不跟随目录符号链接，无权限的子目录跳过）。路径按 UTF-8 处理，Windows 中文路径可用。
// 目录不存在、不是目录、文件数超过 kMaxBatchFiles 时返回 false，err 为中文原因
bool collectBatchFiles(const std::string &dirUtf8, bool recursive, CollectResult *out, std::string *err);

// 把 add 中尚未出现在 list 里的路径按顺序追加到 list，返回追加的个数。
// windowsRules 为 true 时按 Windows 规则判重：'\' 与 '/' 视为相同，ASCII 字母不区分大小写
size_t appendUnique(std::vector<std::string> &list, const std::vector<std::string> &add, bool windowsRules);

// 当前平台的判重规则（Windows 为 true）
bool platformUsesWindowsPathRules();

// 总进度（千分比 0～1000）：已完成的文件 + 当前文件内的比例
int overallPermille(const BatchProgress &p);

// 在后台线程里运行 runBatch。所有公开方法只应在同一个（界面）线程里调用；
// progress() 可随时调用，返回最近一次进度的拷贝
class BatchRunner {
public:
    BatchRunner() = default;
    ~BatchRunner();  // 正在运行时先取消再等待线程结束
    BatchRunner(const BatchRunner &) = delete;
    BatchRunner &operator=(const BatchRunner &) = delete;

    // 开始一批。正在运行、文件列表为空、参数不合法时返回 false（err 为中文原因），不开线程。
    // 上一批的结果没取走时会被丢弃。observer 在工作线程里随进度调用（测试用，界面不用），
    // 可以在里面调用 cancel()
    bool start(const std::vector<std::string> &files, const BatchParams &p, std::string *err,
               const ProgressCallback &observer = {});
    // 请求取消：当前条处理完后停止，已得到的结果保留
    void cancel();
    // 线程已开始且 runBatch 尚未返回
    bool running() const;
    // 一批结束（正常完成或取消）后取一次结果：成功返回 true 并回收线程；没有新结果返回 false
    bool takeResult(BatchResult *out);
    // 阻塞到当前一批结束（测试和析构用）
    void wait();

    BatchProgress progress() const;

private:
    std::thread m_thread;
    std::atomic<bool> m_cancel{false};
    std::atomic<bool> m_running{false};
    mutable std::mutex m_mutex;  // 保护 m_progress、m_result、m_hasResult
    BatchProgress m_progress;
    BatchResult m_result;
    bool m_hasResult = false;
};

} // namespace batch
} // namespace crds
