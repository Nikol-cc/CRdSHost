#include "BatchRunner.h"

#include <algorithm>
#include <filesystem>
#include <system_error>
#include <unordered_set>
#include <utility>

namespace fs = std::filesystem;

namespace crds {
namespace batch {

namespace {

// UTF-8 ⇄ path（C++17 用 u8path，C++20 起用 char8_t 版本），与 Backup.cpp 相同
fs::path fromUtf8(const std::string &s)
{
#if defined(__cpp_char8_t)
    return fs::path(std::u8string(s.begin(), s.end()));
#else
    return fs::u8path(s);
#endif
}

std::string toUtf8(const fs::path &p)
{
#if defined(__cpp_char8_t)
    const std::u8string u = p.u8string();
    return std::string(u.begin(), u.end());
#else
    return p.u8string();
#endif
}

char asciiLower(char c)
{
    return (c >= 'A' && c <= 'Z') ? static_cast<char>(c - 'A' + 'a') : c;
}

bool startsWithNoCase(const std::string &s, const char *prefix)
{
    size_t i = 0;
    for (; prefix[i] != '\0'; ++i) {
        if (i >= s.size() || asciiLower(s[i]) != asciiLower(prefix[i]))
            return false;
    }
    return true;
}

std::string dedupKey(const std::string &path, bool windowsRules)
{
    if (!windowsRules)
        return path;
    std::string k = path;
    for (char &c : k)
        c = (c == '\\') ? '/' : asciiLower(c);
    return k;
}

// 一个目录项：可导入的文件加入结果；stats_*.txt 计数后跳过。超过上限返回 false
bool consider(const fs::directory_entry &e, CollectResult *out)
{
    std::error_code ec;
    if (!e.is_regular_file(ec) || ec)
        return true;
    const std::string name = toUtf8(e.path().filename());
    const FileKind kind = detectFileKind(name);
    if (kind == FileKind::Unknown)
        return true;
    if (kind == FileKind::FitTxt && startsWithNoCase(name, "stats_")) {
        ++out->statsSkipped;
        return true;
    }
    out->files.push_back(toUtf8(e.path()));
    return out->files.size() <= kMaxBatchFiles;
}

void setErr(std::string *err, const std::string &msg)
{
    if (err)
        *err = msg;
}

} // namespace

bool collectBatchFiles(const std::string &dirUtf8, bool recursive, CollectResult *out, std::string *err)
{
    *out = CollectResult();
    if (dirUtf8.empty()) {
        setErr(err, "未选择目录");
        return false;
    }
    fs::path dir;
    try {
        dir = fromUtf8(dirUtf8);
    } catch (...) {
        setErr(err, "目录路径无效：" + dirUtf8);
        return false;
    }
    std::error_code ec;
    const fs::file_status st = fs::status(dir, ec);
    if (ec || !fs::exists(st)) {
        setErr(err, "目录不存在：" + dirUtf8);
        return false;
    }
    if (!fs::is_directory(st)) {
        setErr(err, "不是目录：" + dirUtf8);
        return false;
    }

    const auto tooMany = [&] {
        *out = CollectResult();
        setErr(err, "目录 “" + dirUtf8 + "” 里可导入的文件超过 " + std::to_string(kMaxBatchFiles)
                        + " 个，请选择范围更小的目录");
        return false;
    };
    const auto readFailed = [&](const std::error_code &e) {
        *out = CollectResult();
        setErr(err, "读取目录 “" + dirUtf8 + "” 失败：" + e.message());
        return false;
    };

    try {
        if (recursive) {
            fs::recursive_directory_iterator it(dir, fs::directory_options::skip_permission_denied, ec);
            if (ec)
                return readFailed(ec);
            for (; it != fs::recursive_directory_iterator(); it.increment(ec)) {
                if (ec)
                    return readFailed(ec);
                if (!consider(*it, out))
                    return tooMany();
            }
            if (ec)
                return readFailed(ec);
        } else {
            fs::directory_iterator it(dir, fs::directory_options::skip_permission_denied, ec);
            if (ec)
                return readFailed(ec);
            for (; it != fs::directory_iterator(); it.increment(ec)) {
                if (ec)
                    return readFailed(ec);
                if (!consider(*it, out))
                    return tooMany();
            }
            if (ec)
                return readFailed(ec);
        }
    } catch (const std::exception &e) {
        *out = CollectResult();
        setErr(err, std::string("读取目录 “") + dirUtf8 + "” 失败：" + e.what());
        return false;
    }
    std::sort(out->files.begin(), out->files.end());
    return true;
}

size_t appendUnique(std::vector<std::string> &list, const std::vector<std::string> &add, bool windowsRules)
{
    std::unordered_set<std::string> seen;
    seen.reserve(list.size() + add.size());
    for (const std::string &p : list)
        seen.insert(dedupKey(p, windowsRules));
    size_t added = 0;
    for (const std::string &p : add) {
        if (p.empty())
            continue;
        if (seen.insert(dedupKey(p, windowsRules)).second) {
            list.push_back(p);
            ++added;
        }
    }
    return added;
}

bool platformUsesWindowsPathRules()
{
#ifdef _WIN32
    return true;
#else
    return false;
#endif
}

int overallPermille(const BatchProgress &p)
{
    if (p.fileCount == 0)
        return 0;
    double frac = 0.0;
    if (p.total > 0)
        frac = static_cast<double>(std::min(p.done, p.total)) / static_cast<double>(p.total);
    const double v = (static_cast<double>(p.fileIndex) + frac) / static_cast<double>(p.fileCount) * 1000.0;
    if (!(v > 0.0))
        return 0;
    if (v >= 1000.0)
        return 1000;
    return static_cast<int>(v);
}

// ---- BatchRunner ----

BatchRunner::~BatchRunner()
{
    cancel();
    wait();
}

bool BatchRunner::start(const std::vector<std::string> &files, const BatchParams &p, std::string *err,
                        const ProgressCallback &observer)
{
    if (m_running.load()) {
        setErr(err, "上一批分析还在进行，请等待完成或先取消");
        return false;
    }
    if (files.empty()) {
        setErr(err, "没有要分析的文件，请先添加文件或文件夹");
        return false;
    }
    const std::string pe = validate(p);
    if (!pe.empty()) {
        setErr(err, pe);
        return false;
    }
    wait();  // 上一批已结束但结果没取走：回收线程，结果丢弃
    {
        std::lock_guard<std::mutex> lk(m_mutex);
        m_progress = BatchProgress();
        m_progress.fileCount = files.size();
        m_progress.path = files.front();
        m_result = BatchResult();
        m_hasResult = false;
    }
    m_cancel.store(false);
    m_running.store(true);
    try {
        m_thread = std::thread([this, files, p, observer] {
            const ProgressCallback cb = [this, &observer](const BatchProgress &bp) {
                {
                    std::lock_guard<std::mutex> lk(m_mutex);
                    m_progress = bp;
                }
                if (observer)
                    observer(bp);
            };
            BatchResult r;
            try {
                r = runBatch(files, p, &m_cancel, cb);
            } catch (const std::exception &e) {
                // runBatch 本身不抛异常；内存不足等极端情况下给出说明，界面不会一直停在“分析中”
                r = BatchResult();
                r.summary.files = files.size();
                r.paramError = std::string("分析中断：") + e.what();
            }
            {
                std::lock_guard<std::mutex> lk(m_mutex);
                m_result = std::move(r);
                m_hasResult = true;
            }
            m_running.store(false);
        });
    } catch (const std::system_error &e) {
        m_running.store(false);
        setErr(err, std::string("无法创建分析线程：") + e.what());
        return false;
    }
    return true;
}

void BatchRunner::cancel()
{
    m_cancel.store(true);
}

bool BatchRunner::running() const
{
    return m_running.load();
}

bool BatchRunner::takeResult(BatchResult *out)
{
    {
        std::lock_guard<std::mutex> lk(m_mutex);
        if (!m_hasResult)
            return false;
        *out = std::move(m_result);
        m_result = BatchResult();
        m_hasResult = false;
    }
    wait();  // 结果已写好，线程随即结束
    return true;
}

void BatchRunner::wait()
{
    if (m_thread.joinable())
        m_thread.join();
}

BatchProgress BatchRunner::progress() const
{
    std::lock_guard<std::mutex> lk(m_mutex);
    return m_progress;
}

} // namespace batch
} // namespace crds
