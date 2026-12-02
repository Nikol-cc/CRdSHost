// 定时自动备份测试（S2.8b-1）：首次镜像、增量（只复制新增 / 变化的文件）、保留修改时间和只读属性、
// 覆盖只读的旧备份、源里删除的文件在备份里保留、中文路径、目录互相包含时拒绝、定时器
#include "engine/Backup.h"

#include <chrono>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <string>
#include <system_error>

using namespace crds;
namespace fs = std::filesystem;

namespace {

int g_failed = 0;
int g_checks = 0;

void check(bool ok, const char *what)
{
    ++g_checks;
    if (!ok) {
        ++g_failed;
        std::printf("  失败：%s\n", what);
    }
}

bool contains(const std::string &s, const std::string &sub)
{
    return s.find(sub) != std::string::npos;
}

fs::path g_root;

fs::path u8(const std::string &s)
{
#if defined(__cpp_char8_t)
    return fs::path(std::u8string(s.begin(), s.end()));
#else
    return fs::u8path(s);
#endif
}

std::string str(const fs::path &p)
{
#if defined(__cpp_char8_t)
    const std::u8string u = p.u8string();
    return std::string(u.begin(), u.end());
#else
    return p.u8string();
#endif
}

void writeFile(const fs::path &p, const std::string &content)
{
    std::error_code ec;
    fs::create_directories(p.parent_path(), ec);
    std::ofstream f(p, std::ios::binary | std::ios::trunc);
    f << content;
}

std::string readFile(const fs::path &p)
{
    std::ifstream f(p, std::ios::binary);
    return std::string(std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>());
}

bool readOnly(const fs::path &p)
{
    std::error_code ec;
    return (fs::status(p, ec).permissions() & fs::perms::owner_write) == fs::perms::none;
}

void setReadOnly(const fs::path &p, bool ro)
{
    std::error_code ec;
    fs::permissions(p, fs::perms::owner_write | fs::perms::group_write | fs::perms::others_write,
                    ro ? fs::perm_options::remove : fs::perm_options::add, ec);
}

void makeAllWritable(const fs::path &dir)
{
    std::error_code ec;
    if (!fs::exists(dir, ec))
        return;
    for (fs::recursive_directory_iterator it(dir, ec), end; !ec && it != end; it.increment(ec))
        if (fs::is_regular_file(it->symlink_status(ec)))
            setReadOnly(it->path(), false);
}

// 把文件修改时间往前拨，模拟“很早以前写的”
void ageFile(const fs::path &p, std::chrono::seconds by)
{
    std::error_code ec;
    const auto t = fs::last_write_time(p, ec);
    fs::last_write_time(p, t - by, ec);
}

// 目录 dir（不递归）里名字带 “.crdsbak-part-” 的文件数（本次运行留下的临时文件）
int tempFilesIn(const fs::path &dir)
{
    int n = 0;
    std::error_code ec;
    for (fs::directory_iterator it(dir, ec), end; !ec && it != end; it.increment(ec))
        if (contains(str(it->path().filename()), ".crdsbak-part-"))
            ++n;
    return n;
}

void testFirstAndIncremental()
{
    std::printf("[首次镜像与增量]\n");
    const fs::path src = g_root / u8("数据");
    const fs::path dst = g_root / u8("备份") / u8("数据");
    writeFile(src / u8("2026-12-03") / u8("样品甲") / u8("fit_120000.txt"), "tau\t30.1\n");
    writeFile(src / u8("2026-12-03") / u8("样品甲") / u8("stats_120000.txt"), "n\t10\n");
    writeFile(src / u8("说明.txt"), "根目录文件");
    // 已关闭的录制文件是只读的（ResultWriter::close）
    setReadOnly(src / u8("2026-12-03") / u8("样品甲") / u8("fit_120000.txt"), true);
    ageFile(src / u8("说明.txt"), std::chrono::seconds(3600));

    backup::Report r = backup::mirror(str(src), str(dst));
    check(r.ok && r.error.empty(), "首次备份成功");
    check(r.scanned == 3 && r.copied == 3 && r.skipped == 0 && r.failed == 0, "首次备份复制全部 3 个文件");
    check(r.bytesCopied == std::string("tau\t30.1\n").size() + std::string("n\t10\n").size()
                               + std::string("根目录文件").size(),
          "复制字节数正确");
    check(readFile(dst / u8("2026-12-03") / u8("样品甲") / u8("fit_120000.txt")) == "tau\t30.1\n",
          "子目录里的文件内容一致");
    check(readFile(dst / u8("说明.txt")) == "根目录文件", "中文文件名的内容一致");
    check(readOnly(dst / u8("2026-12-03") / u8("样品甲") / u8("fit_120000.txt")), "只读的源文件备份后也是只读");
    check(!readOnly(dst / u8("说明.txt")), "可写的源文件备份后可写");
    std::error_code ec;
    const auto ts = fs::last_write_time(src / u8("说明.txt"), ec);
    const auto td = fs::last_write_time(dst / u8("说明.txt"), ec);
    const auto diff = ts > td ? ts - td : td - ts;
    check(std::chrono::duration_cast<std::chrono::milliseconds>(diff).count() <= 2000, "备份保留源文件的修改时间");
    check(tempFilesIn(dst) == 0 && tempFilesIn(dst / u8("2026-12-03") / u8("样品甲")) == 0, "不留临时文件");

    // 第二次：没有变化，全部跳过
    r = backup::mirror(str(src), str(dst));
    check(r.ok && r.copied == 0 && r.skipped == 3, "没有变化时全部跳过");

    // 追加写（录制中文件变大）、新增文件
    writeFile(src / u8("2026-12-03") / u8("样品甲") / u8("stats_120000.txt"), "n\t10\nn\t20\n");
    writeFile(src / u8("2026-12-03") / u8("样品乙") / u8("fit_130000.txt"), "new");
    r = backup::mirror(str(src), str(dst));
    check(r.ok && r.copied == 2 && r.skipped == 2 && r.scanned == 4, "只复制变大的和新增的 2 个文件");
    check(readFile(dst / u8("2026-12-03") / u8("样品甲") / u8("stats_120000.txt")) == "n\t10\nn\t20\n",
          "变化的文件内容已更新");

    // 大小不变但修改时间变了（超出容差）
    writeFile(src / u8("说明.txt"), "根目录文件");  // 重写，时间是现在；备份里是 1 小时前
    r = backup::mirror(str(src), str(dst));
    check(r.ok && r.copied == 1, "大小相同但修改时间变化的文件重新复制");

    // 源文件改动后覆盖只读的旧备份
    const fs::path ro = src / u8("2026-12-03") / u8("样品甲") / u8("fit_120000.txt");
    setReadOnly(ro, false);
    writeFile(ro, "tau\t31.7\nchanged\n");
    setReadOnly(ro, true);
    r = backup::mirror(str(src), str(dst));
    check(r.ok && r.copied == 1, "只读的旧备份可以被更新");
    check(readFile(dst / u8("2026-12-03") / u8("样品甲") / u8("fit_120000.txt")) == "tau\t31.7\nchanged\n",
          "只读旧备份的内容已替换");
    check(readOnly(dst / u8("2026-12-03") / u8("样品甲") / u8("fit_120000.txt")), "替换后仍是只读");

    // 源里删除的文件在备份里保留
    setReadOnly(src / u8("说明.txt"), false);
    fs::remove(src / u8("说明.txt"), ec);
    r = backup::mirror(str(src), str(dst));
    check(r.ok && r.scanned == 3 && r.copied == 0, "源里删除文件后不报错");
    check(fs::exists(dst / u8("说明.txt"), ec), "源里删除的文件在备份里保留");

    // 目标里已有和临时文件同名样式的文件（旧版本残留，或真实数据的备份）：不删除、不覆盖，照常备份
    const fs::path yi = dst / u8("2026-12-03") / u8("样品乙");
    writeFile(yi / u8("fit_130000.txt.crdsbak-part"), "残留");
    writeFile(yi / u8("fit_130000.txt.crdsbak-part-0"), "残留 0");
    writeFile(src / u8("2026-12-03") / u8("样品乙") / u8("fit_130000.txt"), "newer content");
    r = backup::mirror(str(src), str(dst));
    check(r.ok && r.copied == 1, "目标里有同名样式的文件时照常备份");
    check(readFile(yi / u8("fit_130000.txt.crdsbak-part")) == "残留"
              && readFile(yi / u8("fit_130000.txt.crdsbak-part-0")) == "残留 0",
          "已有的同名样式文件不被删除或覆盖");
    check(tempFilesIn(yi) == 1, "本次没有留下新的临时文件");
    check(readFile(yi / u8("fit_130000.txt")) == "newer content", "内容为最新");

    // 路径末尾带分隔符
    r = backup::mirror(str(src) + "/", str(dst) + "/");
    check(r.ok && r.copied == 0 && r.skipped == 3, "路径末尾带“/”时相对路径正确");
    check(!fs::exists(dst.parent_path() / u8("fit_120000.txt"), ec), "没有把文件写到备份目录外");
}

// 回归（Codex P2）：数据目录里同时有 a 和 a.crdsbak-part 这类名字时，临时文件不能占用或删除后者的备份
void testTempNameCollision()
{
    std::printf("[临时文件名与真实文件同名]\n");
    const fs::path src = g_root / u8("同名源");
    const fs::path dst = g_root / u8("同名备份");
    writeFile(src / u8("a"), "真实 a");
    writeFile(src / u8("a.crdsbak-part"), "真实 a.crdsbak-part");
    writeFile(src / u8("a.crdsbak-part-1"), "真实 a.crdsbak-part-1");
    writeFile(src / u8("a.crdsbak-part-2"), "真实 a.crdsbak-part-2");
    // 与新的临时文件命名样式（.crdsbak-part-<序号>）相同的真实文件
    writeFile(src / u8(".crdsbak-part-7"), "真实 .crdsbak-part-7");

    backup::Report r = backup::mirror(str(src), str(dst));
    check(r.ok && r.copied == 5 && r.failed == 0, "5 个文件都复制成功");
    check(readFile(dst / u8("a")) == "真实 a", "a 的备份正确");
    check(readFile(dst / u8("a.crdsbak-part")) == "真实 a.crdsbak-part", "a.crdsbak-part 的备份存在且内容正确");
    check(readFile(dst / u8("a.crdsbak-part-1")) == "真实 a.crdsbak-part-1"
              && readFile(dst / u8("a.crdsbak-part-2")) == "真实 a.crdsbak-part-2",
          "带序号样式的文件备份也都正确");
    check(readFile(dst / u8(".crdsbak-part-7")) == "真实 .crdsbak-part-7", ".crdsbak-part-7 的备份正确");

    // 之后 a 更新、带后缀的文件从数据目录删除：再备份 a 时不能删掉它们的备份
    std::error_code ec;
    fs::remove(src / u8("a.crdsbak-part"), ec);
    fs::remove(src / u8("a.crdsbak-part-1"), ec);
    fs::remove(src / u8("a.crdsbak-part-2"), ec);
    fs::remove(src / u8(".crdsbak-part-7"), ec);
    writeFile(src / u8("a"), "更新后的 a");
    r = backup::mirror(str(src), str(dst));
    check(r.ok && r.copied == 1, "更新 a");
    check(readFile(dst / u8("a")) == "更新后的 a", "a 的备份已更新");
    check(readFile(dst / u8("a.crdsbak-part")) == "真实 a.crdsbak-part", "源里已删除的 a.crdsbak-part 备份仍保留");
    check(readFile(dst / u8("a.crdsbak-part-1")) == "真实 a.crdsbak-part-1"
              && readFile(dst / u8("a.crdsbak-part-2")) == "真实 a.crdsbak-part-2",
          "源里已删除的带序号样式文件的备份仍保留");
    check(readFile(dst / u8(".crdsbak-part-7")) == "真实 .crdsbak-part-7",
          "源里已删除的 .crdsbak-part-7 备份仍保留");
    check(tempFilesIn(dst) == 3, "没有留下新的临时文件");
}

// 回归（Codex P2）：源文件名接近单个名称长度上限（常见 255）时，临时文件名不能因为追加后缀而超限
void testLongFileName()
{
    std::printf("[接近长度上限的文件名]\n");
#ifdef _WIN32
    // Windows 上先受整条路径长度（MAX_PATH）限制，单个名称上限不是瓶颈，跳过
    std::printf("  （Windows 下跳过）\n");
#else
    const fs::path src = g_root / u8("长名源");
    const fs::path dst = g_root / u8("长名备份");
    const std::string name250(250, 'n');
    const std::string name240 = std::string(236, 'm') + ".txt";
    writeFile(src / u8(name250), "250 字符");
    writeFile(src / u8(name240), "240 字符");
    std::error_code ec;
    if (!fs::exists(src / u8(name250), ec) || !fs::exists(src / u8(name240), ec)) {
        std::printf("  （本文件系统不支持 250 字符的文件名，跳过）\n");
        return;
    }
    backup::Report r = backup::mirror(str(src), str(dst));
    check(r.ok && r.copied == 2 && r.failed == 0, "长文件名的文件都备份成功");
    check(readFile(dst / u8(name250)) == "250 字符" && readFile(dst / u8(name240)) == "240 字符",
          "长文件名的备份内容正确");
    check(tempFilesIn(dst) == 0, "不留临时文件");
    // 更新后再备份（替换已有的长文件名备份）
    writeFile(src / u8(name250), "250 字符，更新");
    r = backup::mirror(str(src), str(dst));
    check(r.ok && r.copied == 1, "长文件名的文件更新后再备份成功");
    check(readFile(dst / u8(name250)) == "250 字符，更新", "长文件名的备份已更新");
#endif
}

void testErrors()
{
    std::printf("[错误与拒绝]\n");
    const fs::path src = g_root / u8("源");
    writeFile(src / u8("a.txt"), "a");

    backup::Report r = backup::mirror(str(g_root / u8("不存在")), str(g_root / u8("备份2")));
    check(!r.ok && contains(r.error, "不存在"), "数据目录不存在时报错");
    r = backup::mirror("", str(g_root / u8("备份2")));
    check(!r.ok && !r.error.empty(), "空路径报错");
    r = backup::mirror(str(src), str(src));
    check(!r.ok && contains(r.error, "包含"), "备份目录与数据目录相同时拒绝");
    r = backup::mirror(str(src), str(src / u8("备份")));
    check(!r.ok && contains(r.error, "包含"), "备份目录在数据目录里面时拒绝");
    std::error_code ec;
    check(!fs::exists(src / u8("备份"), ec), "拒绝时不创建备份目录");
    r = backup::mirror(str(src / u8("..") / u8("源")), str(src / u8("x")));
    check(!r.ok && contains(r.error, "包含"), "带“..”的路径按规范化后判断");
    r = backup::mirror(str(src), str(g_root));
    check(!r.ok && contains(r.error, "包含"), "数据目录在备份目录里面时拒绝");
    writeFile(g_root / u8("是文件"), "x");
    r = backup::mirror(str(src), str(g_root / u8("是文件")));
    check(!r.ok && contains(r.error, "不是目录"), "备份目录是已有文件时报错");
    r = backup::mirror(str(g_root / u8("是文件")), str(g_root / u8("备份3")));
    check(!r.ok && contains(r.error, "不是目录"), "数据目录是文件时报错");

    // 目标位置被同名目录占着：该文件失败，其他文件照常
    const fs::path dst = g_root / u8("备份4");
    writeFile(src / u8("b.txt"), "b");
    fs::create_directories(dst / u8("a.txt") / u8("占位"), ec);
    r = backup::mirror(str(src), str(dst));
    check(!r.ok && r.failed == 1 && r.copied == 1, "单个文件失败不影响其他文件");
    check(r.failures.size() == 1 && contains(r.failures[0], "a.txt"), "失败明细写明相对路径");
    check(readFile(dst / u8("b.txt")) == "b", "其他文件已备份");
    check(tempFilesIn(dst) == 0, "失败时临时文件已清理");

    backup::Options opt;
    opt.maxFailureDetails = 0;
    r = backup::mirror(str(src), str(dst), opt);
    check(r.failed == 1 && r.failures.empty(), "失败明细条数受上限控制，计数不受影响");
}

void testSymlink()
{
    std::printf("[符号链接]\n");
    const fs::path src = g_root / u8("链接源");
    writeFile(src / u8("real.txt"), "real");
    std::error_code ec;
    fs::create_symlink(src / u8("real.txt"), src / u8("link.txt"), ec);
    if (ec) {
        std::printf("  （本系统不能建符号链接：%s，跳过）\n", ec.message().c_str());
        return;
    }
    fs::create_directory_symlink(g_root, src / u8("loop"), ec);
    const backup::Report r = backup::mirror(str(src), str(g_root / u8("链接备份")));
    check(r.ok && r.copied == 1, "只复制普通文件");
    check(r.ignored >= 1, "符号链接计入 ignored");
    check(!fs::exists(g_root / u8("链接备份") / u8("loop"), ec), "不跟随目录符号链接");
}

// 回归（Codex P1）：备份目录里的子目录是指向外部的符号链接时，不能顺着链接写到备份目录之外
void testDestinationSymlink()
{
    std::printf("[备份目录中的符号链接]\n");
    const fs::path src = g_root / u8("目标链接源");
    const fs::path dst = g_root / u8("目标链接备份");
    const fs::path outside = g_root / u8("备份目录之外");
    writeFile(src / u8("sub") / u8("a.txt"), "来自数据目录");
    writeFile(src / u8("sub") / u8("深") / u8("c.txt"), "深层");
    writeFile(src / u8("b.txt"), "b 新内容");
    writeFile(src / u8("ok.txt"), "ok");
    writeFile(outside / u8("a.txt"), "外部数据");
    writeFile(outside / u8("b.txt"), "外部 b");
    std::error_code ec;
    fs::create_directories(dst, ec);
    fs::create_directory_symlink(outside, dst / u8("sub"), ec);
    if (ec) {
        std::printf("  （本系统不能建符号链接：%s，跳过）\n", ec.message().c_str());
        return;
    }
    fs::create_symlink(outside / u8("b.txt"), dst / u8("b.txt"), ec);
    const bool fileLink = !ec;

    const backup::Report r = backup::mirror(str(src), str(dst));
    check(!r.ok && r.error.empty(), "子目录是符号链接时报告不成功（不是准备失败）");
    check(r.failed == 2, "符号链接子目录下的 2 个文件都失败");
    check(readFile(outside / u8("a.txt")) == "外部数据", "链接指向的外部文件没有被覆盖");
    check(!fs::exists(outside / u8("深"), ec), "没有在外部目录里建子目录");
    bool mentioned = false;
    for (const std::string &f : r.failures)
        mentioned = mentioned || (contains(f, "sub") && contains(f, "符号链接"));
    check(mentioned, "失败明细写明是哪一级符号链接");
    check(readFile(dst / u8("ok.txt")) == "ok", "其他文件照常备份");
    check(fs::is_symlink(fs::symlink_status(dst / u8("sub"), ec)), "不删除备份目录里已有的符号链接");
    if (fileLink) {
        check(readFile(outside / u8("b.txt")) == "外部 b", "目标文件本身是符号链接时，不写到链接指向的文件");
        check(fs::is_regular_file(fs::symlink_status(dst / u8("b.txt"), ec)) && readFile(dst / u8("b.txt")) == "b 新内容",
              "目标文件位置的符号链接被替换为备份文件");
    }
}

// 回归（Codex P2）：目标文件位置是指向外部只读文件的符号链接时，替换链接不能改外部文件的权限
void testDestinationSymlinkPerms()
{
    std::printf("[备份目录中的文件符号链接不改外部权限]\n");
    const fs::path src = g_root / u8("链接权限源");
    const fs::path dst = g_root / u8("链接权限备份");
    const fs::path outside = g_root / u8("链接权限外部");
    writeFile(src / u8("ro.txt"), "数据目录里的 ro");
    writeFile(outside / u8("ro.txt"), "外部只读");
    std::error_code ec;
    fs::permissions(outside / u8("ro.txt"), fs::perms::owner_read, fs::perm_options::replace, ec);
    fs::create_directories(dst, ec);
    fs::create_symlink(outside / u8("ro.txt"), dst / u8("ro.txt"), ec);
    if (ec) {
        std::printf("  （本系统不能建符号链接：%s，跳过）\n", ec.message().c_str());
        return;
    }
    const fs::perms before = fs::status(outside / u8("ro.txt"), ec).permissions();

    const backup::Report r = backup::mirror(str(src), str(dst));
    const fs::perms after = fs::status(outside / u8("ro.txt"), ec).permissions();
    check(r.ok && r.copied == 1, "备份成功");
    check(after == before, "链接指向的外部文件权限不变");
    check((after & fs::perms::owner_write) == fs::perms::none, "外部文件仍是只读");
    check(readFile(outside / u8("ro.txt")) == "外部只读", "外部文件内容不变");
    check(fs::is_regular_file(fs::symlink_status(dst / u8("ro.txt"), ec))
              && readFile(dst / u8("ro.txt")) == "数据目录里的 ro",
          "链接被替换为备份文件");
    setReadOnly(outside / u8("ro.txt"), false);
}

// 回归（Codex P2）：无权读取的子目录不能静默跳过
void testUnreadableDir()
{
    std::printf("[无权读取的子目录]\n");
    const fs::path src = g_root / u8("权限源");
    const fs::path dst = g_root / u8("权限备份");
    const fs::path locked = src / u8("锁定");
    writeFile(locked / u8("data.txt"), "看不到");
    writeFile(src / u8("可读") / u8("x.txt"), "x");
    writeFile(src / u8("y.txt"), "y");
    std::error_code ec;
    fs::permissions(locked, fs::perms::none, fs::perm_options::replace, ec);
    bool blocked = !ec;
    if (blocked) {
        std::error_code ec2;
        fs::directory_iterator probe(locked, ec2);
        blocked = static_cast<bool>(ec2);  // 管理员 / root 或 Windows 下仍能读，跳过
    }
    if (!blocked) {
        std::printf("  （当前用户仍能读取无权限目录，跳过）\n");
        fs::permissions(locked, fs::perms::owner_all, fs::perm_options::replace, ec);
        return;
    }
    const backup::Report r = backup::mirror(str(src), str(dst));
    fs::permissions(locked, fs::perms::owner_all, fs::perm_options::replace, ec);
    check(!r.ok && r.error.empty(), "有子目录读不了时报告不成功");
    check(r.failed == 1, "读不了的子目录计入失败");
    check(r.failures.size() == 1 && contains(r.failures[0], "锁定") && contains(r.failures[0], "无法读取目录"),
          "失败明细写明是哪个目录");
    check(r.copied == 2 && readFile(dst / u8("可读") / u8("x.txt")) == "x" && readFile(dst / u8("y.txt")) == "y",
          "其他可读目录照常备份");
}

void testTimer()
{
    std::printf("[定时器]\n");
    backup::Timer off;
    check(!off.poll(1000000), "间隔为 0 时关闭");
    check(off.nextDueMs() == 0, "关闭时没有下次时间");

    backup::Timer t(60000);
    t.start(1000);
    check(!t.poll(60999), "不到间隔不触发");
    check(t.nextDueMs() == 61000, "下次时间正确");
    check(t.poll(61000), "到间隔触发");
    check(t.poll(70000), "没有 markDone 时一直提示");
    t.markDone(70000);
    check(!t.poll(70001), "完成后重新计时");
    check(t.poll(130000), "下一个间隔触发");
    t.markDone(130000);
    check(!t.poll(5000), "时钟回拨不触发");
    check(!t.poll(64999), "回拨后按新时间计时");
    check(t.poll(65000), "回拨后满一个间隔触发");
    t.setInterval(-5, 0);
    check(t.interval() == 0 && !t.poll(1000000000), "负间隔视为关闭");
    t.setInterval(1000, 500);
    check(!t.poll(1499) && t.poll(1500), "改间隔后从设置时刻重新计时");
}

} // namespace

int main()
{
    std::error_code ec;
    g_root = fs::temp_directory_path() / u8("crds_备份测试");
    makeAllWritable(g_root);
    fs::remove_all(g_root, ec);
    ec.clear();
    fs::create_directories(g_root, ec);
    if (ec) {
        std::printf("无法创建临时目录：%s\n", ec.message().c_str());
        return 1;
    }

    testFirstAndIncremental();
    testTempNameCollision();
    testLongFileName();
    testErrors();
    testSymlink();
    testDestinationSymlink();
    testDestinationSymlinkPerms();
    testUnreadableDir();
    testTimer();

    makeAllWritable(g_root);
    fs::remove_all(g_root, ec);
    std::printf("%d 项检查，%d 项失败\n", g_checks, g_failed);
    return g_failed == 0 ? 0 : 1;
}
