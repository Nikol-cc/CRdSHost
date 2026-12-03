#include "Backup.h"

#include <atomic>
#include <chrono>
#include <filesystem>
#include <system_error>
#include <utility>

#ifdef _WIN32
#include <cwctype>
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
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

// 临时文件名：目标所在目录里的“.crdsbak-part-<序号>”。名字不含原文件名，长度固定在 34 个字符以内，
// 原文件名接近文件系统的单个名称长度上限（常见 255）时也不会超限。
// 序号每次不同，且只用当前不存在的名字，所以不会占用、删除或覆盖备份目录里已有的文件
// （数据目录里可能真有叫这个名字的文件）
const char *const kPartPrefix = ".crdsbak-part-";
const int kTempNameAttempts = 64;

// 进程内递增的序号，起点取时钟，避免两次运行之间重复（mirror 可能在不同线程调用）
std::atomic<uint64_t> g_tempSeq{static_cast<uint64_t>(
    std::chrono::steady_clock::now().time_since_epoch().count())};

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

// 路径本身是否为重分析点（Windows 的符号链接、目录联接等）；其他系统由 symlink_status 判断
bool isReparsePoint(const fs::path &p)
{
#ifdef _WIN32
    const DWORD a = ::GetFileAttributesW(p.c_str());
    return a != INVALID_FILE_ATTRIBUTES && (a & FILE_ATTRIBUTE_REPARSE_POINT) != 0;
#else
    (void)p;
    return false;
#endif
}

// 去掉只读属性，以便删除或替换。fs::permissions 缺省跟随符号链接，
// 所以只对路径本身是普通文件（不是符号链接 / 重分析点）的情况调用，不改链接指向文件的权限
void makeWritableIfRegular(const fs::path &p)
{
    std::error_code ec;
    const fs::file_status st = fs::symlink_status(p, ec);
    if (ec || !fs::is_regular_file(st) || isReparsePoint(p))
        return;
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

// 在备份根目录 root 下逐级建立相对目录 relDir（不用 create_directories，它会顺着符号链接走）。
// 任何一级已存在但不是真实目录（符号链接、目录联接、普通文件等）都拒绝，
// 保证后续的复制、删除、重命名只发生在备份目录之内
bool ensureDirUnder(const fs::path &root, const fs::path &relDir, std::string *why)
{
    fs::path cur = root;
    fs::path relSoFar;
    for (const fs::path &part : relDir) {
        if (part.empty() || part == ".")
            continue;
        cur /= part;
        relSoFar /= part;
        std::error_code ec;
        const fs::file_status st = fs::symlink_status(cur, ec);
        if (st.type() == fs::file_type::not_found) {
            ec.clear();
            fs::create_directory(cur, ec);
            if (ec) {
                *why = "无法创建目录 " + toUtf8(relSoFar) + "：" + ec.message();
                return false;
            }
            continue;
        }
        if (ec) {
            *why = "无法读取目录信息 " + toUtf8(relSoFar) + "：" + ec.message();
            return false;
        }
        if (st.type() != fs::file_type::directory || isReparsePoint(cur)) {
            *why = "备份目录中的 " + toUtf8(relSoFar) + " 是符号链接或不是目录，为避免写到备份目录之外，拒绝写入";
            return false;
        }
    }
    return true;
}

// 把 src 复制到 dst 同目录里一个新的临时文件。只使用当前不存在的名字，复制时不允许覆盖
// （copy_options::none：目标已存在即失败），从不删除已有文件。成功时 *tmpOut 为临时文件路径
bool copyToNewTemp(const fs::path &src, const fs::path &dst, fs::path *tmpOut, std::string *why)
{
    const fs::path dir = dst.parent_path();
    for (int attempt = 0; attempt < kTempNameAttempts; ++attempt) {
        const fs::path tmp =
            dir / (std::string(kPartPrefix) + std::to_string(g_tempSeq.fetch_add(1, std::memory_order_relaxed)));
        std::error_code ec;
        const fs::file_status st = fs::symlink_status(tmp, ec);
        if (st.type() == fs::file_type::none) {
            // 查询本身出错（不是“不存在”）：换名字也不会好，直接报告真实原因
            *why = "复制失败：无法检查临时文件：" + ec.message();
            return false;
        }
        if (st.type() != fs::file_type::not_found)
            continue;  // 已被占用（真实文件、残留临时文件或链接），换下一个序号，不动它
        ec.clear();
        if (fs::copy_file(src, tmp, fs::copy_options::none, ec) && !ec) {
            *tmpOut = tmp;
            return true;
        }
        if (ec == std::errc::file_exists)
            continue;  // 检查之后被别人建了，同样换名字
        *why = "复制失败：" + (ec ? ec.message() : std::string("未知错误"));
        // 这个名字刚才不存在，残留的只可能是本次写了一半的文件
        std::error_code ec2;
        if (fs::is_regular_file(fs::symlink_status(tmp, ec2))) {
            makeWritableIfRegular(tmp);
            fs::remove(tmp, ec2);
        }
        return false;
    }
    *why = "复制失败：找不到可用的临时文件名";
    return false;
}

// 复制一个文件：先写临时文件，设好修改时间，再替换目标，最后恢复源文件的权限（只读属性）。
// 调用前 dst 的上级目录已由 ensureDirUnder 检查过；dst 本身若是符号链接，只删除链接本身，
// 不跟随，也不修改链接指向文件的权限
bool copyOne(const fs::path &src, const fs::path &dst, fs::file_time_type srcTime, fs::perms srcPerms,
             uintmax_t *bytes, std::string *why)
{
    fs::path tmp;
    if (!copyToNewTemp(src, dst, &tmp, why))
        return false;
    const auto dropTmp = [&tmp]() {
        std::error_code ec2;
        makeWritableIfRegular(tmp);
        fs::remove(tmp, ec2);
    };
    std::error_code ec;
    makeWritableIfRegular(tmp);
    // 修改时间设不上只会让下次再复制一遍，不算失败
    fs::last_write_time(tmp, srcTime, ec);
    ec.clear();
    const uintmax_t size = fs::file_size(tmp, ec);
    const fs::file_status dstSt = fs::symlink_status(dst, ec);
    if (fs::exists(dstSt)) {
        makeWritableIfRegular(dst);  // 只读的旧备份；符号链接不处理（删除链接本身不需要改权限）
        ec.clear();
        fs::remove(dst, ec);  // Windows 上 rename 不一定能覆盖已有文件，先删掉旧备份
        if (ec) {
            *why = "无法替换旧备份：" + ec.message();
            dropTmp();
            return false;
        }
    }
    ec.clear();
    fs::rename(tmp, dst, ec);
    if (ec) {
        *why = "无法替换旧备份：" + ec.message();
        dropTmp();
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

    // 自己维护目录栈逐层遍历（不用 recursive_directory_iterator + skip_permission_denied：
    // 那样无权读取的子目录会被静默跳过）。读不了的子目录计入失败，其他目录照常处理
    std::vector<fs::path> pending;  // 待处理的目录（相对 src）；空路径表示数据目录本身
    pending.emplace_back();
    bool rootDone = false;
    while (!pending.empty()) {
        const fs::path relDir = pending.back();
        pending.pop_back();
        const std::string relDirU8 = relDir.empty() ? std::string(".") : toUtf8(relDir);
        std::error_code dec;
        fs::directory_iterator it(relDir.empty() ? src : src / relDir, dec);
        if (dec) {
            if (!rootDone) {
                r.error = "无法读取数据目录：" + srcDirUtf8 + "（" + dec.message() + "）";
                return r;
            }
            addFailure(r, opt, relDirU8, "无法读取目录：" + dec.message());
            continue;
        }
        rootDone = true;
        const fs::directory_iterator end;
        while (it != end) {
            const fs::path p = it->path();
            const fs::path rel = relDir / p.filename();
            const std::string relU8 = toUtf8(rel);
            std::error_code sec;
            const fs::file_status st = fs::symlink_status(p, sec);
            if (sec) {
                addFailure(r, opt, relU8, "无法读取文件信息：" + sec.message());
            } else if (fs::is_directory(st)) {
                pending.push_back(rel);  // 目录本身不复制，文件复制时按需建
            } else if (!fs::is_regular_file(st)) {
                ++r.ignored;  // 符号链接（含目录符号链接，不跟随）、设备文件等
            } else {
                ++r.scanned;
                const uintmax_t size = fs::file_size(p, sec);
                const fs::file_time_type t = sec ? fs::file_time_type() : fs::last_write_time(p, sec);
                std::string why;
                if (sec) {
                    addFailure(r, opt, relU8, "无法读取文件信息：" + sec.message());
                } else if (!ensureDirUnder(dst, rel.parent_path(), &why)) {
                    addFailure(r, opt, relU8, why);
                } else {
                    const fs::path target = dst / rel;
                    if (unchanged(target, size, t, opt.mtimeToleranceMs)) {
                        ++r.skipped;
                    } else {
                        uintmax_t bytes = 0;
                        if (copyOne(p, target, t, st.permissions(), &bytes, &why)) {
                            ++r.copied;
                            r.bytesCopied += bytes;
                        } else {
                            addFailure(r, opt, relU8, why);
                        }
                    }
                }
            }
            it.increment(dec);
            if (dec) {
                addFailure(r, opt, relDirU8, "遍历目录中断：" + dec.message());
                break;
            }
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
