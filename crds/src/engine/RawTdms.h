// 录制时把原始波形写成 TDMS（规格书 3.8-1，方案 004 第 5、6 节 S2.4b）
// 按离线批量分析读取的约定（docs/batch-analysis.md 第 2 节）写组 raw：
//   signal（float，各条首尾相接）+ LabVIEW 波形属性 + 每条一个值的元数据通道。
// 纯 C++17，不依赖 Qt；不加锁，由调用方保证同一时间只有一个线程使用。说明见 docs/tdms.md 第 5 节。
#pragma once

#include "../acq/AcqTypes.h"
#include "Tdms.h"

#include <cstdint>
#include <string>
#include <vector>

namespace crds {

enum class RawTdmsMode {
    Off = 0,       // 不写 TDMS
    Averaged = 1,  // 叠加平均后的波形（去毛刺前），每次拟合一条
    Raw = 2,       // 每次触发的原始波形（数据量大）
};

// 写进文件属性 raw_mode 的英文名：off / averaged / raw
const char *rawTdmsModeName(RawTdmsMode m);

struct RawTdmsOptions {
    RawTdmsMode mode = RawTdmsMode::Off;
    // 单个文件的字节上限，超过时分卷（新开 _p2、_p3…）。0 = 不限。
    // 离线批量分析一次读入整个文件，单文件不宜过大
    uint64_t maxFileBytes = 512ull * 1024 * 1024;
};

class RawTdmsWriter {
public:
    RawTdmsWriter() = default;
    ~RawTdmsWriter();
    RawTdmsWriter(const RawTdmsWriter &) = delete;
    RawTdmsWriter &operator=(const RawTdmsWriter &) = delete;

    // 在已存在的目录 dir（UTF-8）下新建 raw_<stamp>.tdms。目标文件已存在时返回 false，不覆盖。
    // fileProps 写进每一卷的文件属性（另外自动加 raw_mode、averages_applied、part、created）。
    // mode 为 Off 时返回 false
    bool open(const std::string &dir, const std::string &stamp, const RawTdmsOptions &opt,
              const tdms::Properties &fileProps, std::string *err);

    // 写一条波形。averagesApplied = 这条波形已叠加平均的条数（原始波形为 1）。
    // groupStart = 这条是在线叠加平均一组的第一条（平均后模式每条都是 true）。
    // 波形点数、采样间隔、触发位置或 averagesApplied 与本卷不同时，先关闭本卷再开下一卷；
    // 本卷将超过字节上限时，只在 groupStart 为 true 的记录前分卷，保证一组平均不被拆到两卷
    // （离线批量分析每个文件单独平均），因此一卷最多超出上限一组的大小。
    // 本次录制还没写过任何一条时，groupStart 为 false 的记录跳过（录制开始前已开始的那组的后半，
    // 写进去会与离线平均错位）。signal 为空的记录跳过（返回 true）。
    // 写入失败返回 false：本卷已关闭，之后的 write 都返回 false
    bool write(const Record &r, int averagesApplied, std::string *err, bool groupStart = true);

    // 关闭当前卷并把所有卷设为只读。可重复调用
    void close();

    bool isOpen() const { return m_open; }
    RawTdmsMode mode() const { return m_opt.mode; }
    uint64_t records() const { return m_records; }  // 本次录制累计写入条数（含已关闭的卷）
    uint64_t bytes() const;                         // 本次录制累计写入字节数
    const std::vector<std::string> &files() const { return m_files; }  // 各卷路径（UTF-8）

    // 第 part 卷的文件名（part 从 1 起）：raw_<stamp>.tdms、raw_<stamp>_p2.tdms …
    static std::string fileName(const std::string &stamp, int part);

private:
    bool openPart(int part, std::string *err);
    void closePart();
    void fail();

    tdms::Writer m_w;
    RawTdmsOptions m_opt;
    tdms::Properties m_fileProps;
    std::string m_dir;
    std::string m_stamp;
    bool m_open = false;
    int m_part = 0;
    uint64_t m_partRecords = 0;
    // 本卷的波形形状
    size_t m_samples = 0;
    double m_dt = 0.0;
    int m_preTrigger = 0;
    int m_averages = 1;
    uint64_t m_records = 0;
    uint64_t m_closedBytes = 0;
    std::vector<std::string> m_files;
};

} // namespace crds
