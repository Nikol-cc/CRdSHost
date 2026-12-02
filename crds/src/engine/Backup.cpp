#include "Backup.h"

#include <chrono>
#include <filesystem>
#include <system_error>
#include <utility>

#ifdef _WIN32
#include <cwctype>
#endif

namespace fs = std::filesystem;

namespace crds {
namespace backup {

namespace {

// UTF-8 ⇄ path（C++17 用 u8path，C++20 起用 char8_t 版本）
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

const char *const kPartSuffix = ".crdsbak-part";

// 规范化后的绝对路径（不要求存在）
fs::path normalized(const fs::path &p, std::error_code &ec)
{
    fs::path r = fs::weakly_canonical(fs::absolute(p, ec), ec);
    return r.lexically_normal();
}

bool sameComponent(const fs::path &a, const fs::path &b)
{
#ifdef _WIN32
    // Windows 路径不区分大小写
    const std::wstring x = a.native();
    const std::wstring y = b.native();
    if (x.size() != y.size())
        return false;
    for (size_t i = 0; i < x.size(); ++i)
        if (std::towlower(static_cast<wint_t>(x[i])) != std::towlower(static_cast<wint_t>(y[i])))
            return false;
    return true;
#else
    return a == b;
#endif
}

// prefix 是否等于 p 或是 p 的上级目录（按路径分量比较）
bool isPrefix(const fs::path &prefix, const fs::path &p)
{
    auto a = prefix.begin();
    auto b = p.begin();
    for (; a != prefix.end(); ++a, ++b) {
        if (a->empty())  // 末尾的“/”产生的空分量
            continue;
        if (b == p.end() || !sameComponent(*a, *b))
            return false;
    }
    return true;
}

void makeWritable(const fs::path &p)
{
    std::error_code ec;
    fs::permissions(p, fs::perms::owner_write, fs::perm_options::add, ec);
}

void addFailure(Report &r, const Options &opt, const std::string &rel, const std::string &why)
{
    ++r.failed;
    if (r.failures.size() < opt.maxFailureDetails)
        r.failures.push_back(rel + "：" + why);
}

bool unchanged(const fs::path &dst, uintmax_t srcSize, fs::file_time_type srcTime, int64_t tolMs)
{
    std::error_code ec;
    const fs::file_status st = fs::symlink_status(dst, ec);
    if (ec || !fs::is_regular_file(st))
        return false;
    const uintmax_t dstSize = fs::file_size(dst, ec);
    if (ec || dstSize != srcSize)
        return false;
    const fs::file_time_type dstTime = fs::last_write_time(dst, ec);
    if (ec)
        return false;
    const auto diff = srcTime > dstTime ? srcTime - dstTime : dstTime - srcTime;
    return std::chrono::duration_cast<std::chrono::milliseconds>(diff).count() <= tolMs;
}

// 复制一个文件：先写临时文件，设好修改时间，再替换目标，最后恢复源文件的权限（只读属性）
bool copyOne(const fs::path &src, const fs::path &dst, fs::file_time_type srcTime, fs::perms srcPerms,
             uintmax_t *bytes, std::string *why)
{
    std::error_code ec;
    fs::create_directories(dst.parent_path(), ec);
    if (ec) {
        *why = "无法创建目录：" + ec.message();
        return false;
    }
    fs::path tmp = dst;
    tmp += kPartSuffix;
    if (fs::exists(fs::symlink_status(tmp, ec))) {
        makeWritable(tmp);
        fs::remove(tmp, ec);
    }
    ec.clear();
    if (!fs::copy_file(src, tmp, fs::copy_options::overwrite_existing, ec) || ec) {
        *why = "复制失败：" + (ec ? ec.message() : std::string("未知错误"));
        std::error_code ec2;
        fs::remove(tmp, ec2);
        return false;
    }
    makeWritable(tmp);
    // 修改时间设不上只会让下次再复制一遍，不算失败
    fs::last_write_time(tmp, srcTime, ec);
    ec.clear();
    const uintmax_t size = fs::file_size(tmp, ec);
    if (fs::exists(fs::symlink_status(dst, ec))) {
        makeWritable(dst);
        fs::remove(dst, ec);  // Windows 上 rename 不一定能覆盖已有文件，先删掉旧备份
        if (ec) {
            *why = "无法替换旧备份：" + ec.message();
            std::error_code ec2;
            fs::remove(tmp, ec2);
            return false;
        }
    }
    ec.clear();
    fs::rename(tmp, dst, ec);
    if (ec) {
        *why = "无法替换旧备份：" + ec.message();
        std::error_code ec2;
        fs::remove(tmp, ec2);
        return false;
    }
    fs::permissions(dst, srcPerms, fs::perm_options::replace, ec);
    *bytes = size;
    return true;
}

} // namespace

Report mirror(const std::string &srcDirUtf8, const std::string &dstDirUtf8, const Options &opt)
{
    Report r;
    if (srcDirUtf8.empty() || dstDirUtf8.empty()) {
        r.error = "数据目录和备份目录都不能为空";
        return r;
    }
    // 去掉末尾的“/”，否则 lexically_relative 会算出“../文件名”
    fs::path src = fromUtf8(srcDirUtf8);
    if (!src.has_filename() && src.has_relative_path())
        src = src.parent_path();
    fs::path dst = fromUtf8(dstDirUtf8);
    if (!dst.has_filename() && dst.has_relative_path())
        dst = dst.parent_path();
    r.targetDir = dstDirUtf8;

    std::error_code ec;
    if (!fs::is_directory(src, ec)) {
        r.error = "数据目录不存在或不是目录：" + srcDirUtf8;
        return r;
    }
    const fs::path srcN = normalized(src, ec);
    if (ec) {
        r.error = "无法解析数据目录：" + srcDirUtf8 + "（" + ec.message() + "）";
        return r;
    }
    const fs::path dstN = normalized(dst, ec);
    if (ec) {
        r.error = "无法解析备份目录：" + dstDirUtf8 + "（" + ec.message() + "）";
        return r;
    }
    if (isPrefix(srcN, dstN) || isPrefix(dstN, srcN)) {
        r.error = "备份目录不能与数据目录相同，也不能互相包含：" + srcDirUtf8 + " → " + dstDirUtf8;
        return r;
    }
    if (fs::exists(dst, ec) && !fs::is_directory(dst, ec)) {
        r.error = "备份目录已存在但不是目录：" + dstDirUtf8;
        return r;
    }
    fs::create_directories(dst, ec);
    if (ec) {
        r.error = "无法创建备份目录：" + dstDirUtf8 + "（" + ec.message() + "）";
        return r;
    }

    fs::recursive_directory_iterator it(src, fs::directory_options::skip_permission_denied, ec);
    if (ec) {
        r.error = "无法读取数据目录：" + srcDirUtf8 + "（" + ec.message() + "）";
        return r;
    }
    const fs::recursive_directory_iterator end;
    while (it != end) {
        const fs::path p = it->path();
        const fs::path rel = p.lexically_relative(src);
        const std::string relU8 = toUtf8(rel);
        std::error_code sec;
        const fs::file_status st = fs::symlink_status(p, sec);
        if (sec) {
            addFailure(r, opt, relU8, "无法读取文件信息：" + sec.message());
        } else if (fs::is_directory(st)) {
            // 目录本身不处理，文件复制时按需建
        } else if (!fs::is_regular_file(st)) {
            ++r.ignored;  // 符号链接、设备文件等
        } else {
            ++r.scanned;
            const uintmax_t size = fs::file_size(p, sec);
            const fs::file_time_type t = sec ? fs::file_time_type() : fs::last_write_time(p, sec);
            if (sec) {
                addFailure(r, opt, relU8, "无法读取文件信息：" + sec.message());
            } else {
                const fs::path target = dst / rel;
                if (unchanged(target, size, t, opt.mtimeToleranceMs)) {
                    ++r.skipped;
                } else {
                    uintmax_t bytes = 0;
                    std::string why;
                    if (copyOne(p, target, t, st.permissions(), &bytes, &why)) {
                        ++r.copied;
                        r.bytesCopied += bytes;
                    } else {
                        addFailure(r, opt, relU8, why);
                    }
                }
            }
        }
        it.increment(ec);
        if (ec) {
            addFailure(r, opt, relU8, "遍历中断：" + ec.message());
            break;
        }
    }
    r.ok = r.failed == 0;
    return r;
}

void Timer::setInterval(int64_t intervalMs, int64_t nowMs)
{
    m_intervalMs = intervalMs > 0 ? intervalMs : 0;
    m_lastMs = nowMs;
}

bool Timer::poll(int64_t nowMs)
{
    if (m_intervalMs <= 0)
        return false;
    if (nowMs < m_lastMs) {
        m_lastMs = nowMs;
        return false;
    }
    return nowMs - m_lastMs >= m_intervalMs;
}

} // namespace backup
} // namespace crds
