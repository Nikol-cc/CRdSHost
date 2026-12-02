// 定时自动备份（规格书 3.8-3）：把数据目录镜像到备份目录，只复制新增或变化的文件
// 纯 C++17，不依赖 Qt；路径一律按 UTF-8 处理（Windows 中文路径可用）。
// 不开线程：mirror() 在调用线程里同步执行，界面层放到工作线程调用。
#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace crds {
namespace backup {

struct Options {
    // 目标文件与源文件大小相同、修改时间相差不超过该值时视为未变化，跳过（兼容 FAT/exFAT 的 2 秒精度）
    int64_t mtimeToleranceMs = 2000;
    // 最多记录多少条失败明细（计数不受限制）
    size_t maxFailureDetails = 50;
};

struct Report {
    bool ok = false;           // 准备工作成功且没有文件失败
    std::string error;         // 准备工作失败的原因（源目录不存在、目标在源内部等）
    std::string targetDir;     // 实际镜像到的目录（UTF-8）
    uint64_t scanned = 0;      // 源目录中的普通文件数
    uint64_t copied = 0;       // 本次复制（新增或更新）的文件数
    uint64_t skipped = 0;      // 未变化、跳过的文件数
    uint64_t failed = 0;       // 失败数：复制失败的文件 + 无法读取的子目录
    uint64_t ignored = 0;      // 跳过的符号链接等非普通文件
    uint64_t bytesCopied = 0;
    std::vector<std::string> failures;  // “相对路径：原因”，最多 maxFailureDetails 条
};

// 把 srcDir 镜像到 dstDir（不存在则创建）：
// - 只复制普通文件；新增或变化（大小不同或修改时间超出容差）的文件先写到同目录里一个当前不存在的临时文件
//   “.crdsbak-part-<序号>”（名字长度与原文件名无关，原文件名接近文件系统上限时也能备份），
//   完成后替换目标，目标文件保留源文件的修改时间和只读属性。
//   从不删除或覆盖已有的同名临时文件（它可能是数据目录里同名真实文件的备份）
// - 不删除目标里多出来的文件（源里删掉的数据在备份里保留）；不跟随符号链接：
//   源里的符号链接跳过；备份目录里某一级子目录是符号链接 / 目录联接时，该文件失败，不沿链接写到备份目录之外；
//   目标文件位置本身是符号链接时只替换链接本身，不修改链接指向文件的内容和权限
// - 无权读取的子目录计入 failed（ok 为 false），其他目录照常备份
// - srcDir 与 dstDir 相同或互相包含时拒绝
// 单个文件失败只记入 failures，不影响其他文件
Report mirror(const std::string &srcDirUtf8, const std::string &dstDirUtf8, const Options &opt = Options());

// 备份定时器：间隔为 0 表示关闭。系统时间往回调时以新时间为基准重新计时
class Timer {
public:
    explicit Timer(int64_t intervalMs = 0) : m_intervalMs(intervalMs > 0 ? intervalMs : 0) {}
    void setInterval(int64_t intervalMs, int64_t nowMs);  // 重新从 nowMs 开始计时
    int64_t interval() const { return m_intervalMs; }
    void start(int64_t nowMs) { m_lastMs = nowMs; }
    // 到了该备份的时间返回 true；调用方完成备份后调用 markDone()
    bool poll(int64_t nowMs);
    void markDone(int64_t nowMs) { m_lastMs = nowMs; }
    int64_t nextDueMs() const { return m_intervalMs > 0 ? m_lastMs + m_intervalMs : 0; }

private:
    int64_t m_intervalMs = 0;
    int64_t m_lastMs = 0;
};

} // namespace backup
} // namespace crds
