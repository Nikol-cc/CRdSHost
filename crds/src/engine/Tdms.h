// TDMS 文件写入 / 读取（规格书 3.8-1，方案 004 第 5 节）
// 按 NI 公开的 TDMS 文件格式（版本 4713，小端）自写，不依赖 NI 库；纯 C++17，不依赖 Qt。
// 文件布局、属性约定和支持范围见 docs/tdms.md。
#pragma once

#include <cstddef>
#include <cstdint>
#include <fstream>
#include <map>
#include <set>
#include <string>
#include <utility>
#include <variant>
#include <vector>

namespace crds {
namespace tdms {

enum class DataType : uint32_t {
    I8 = 1,
    I16 = 2,
    I32 = 3,
    I64 = 4,
    U8 = 5,
    U16 = 6,
    U32 = 7,
    U64 = 8,
    Float = 9,
    Double = 10,
    String = 0x20,
    Bool = 0x21,
    TimeStamp = 0x44,
};

// 固定长度类型的字节数；字符串和未知类型返回 0
size_t typeSize(DataType t);

// TDMS 时间戳：自 1904-01-01 00:00:00 UTC 起的秒数 + 2^-64 秒为单位的小数部分
struct Timestamp {
    int64_t seconds = 0;
    uint64_t fractions = 0;

    static Timestamp fromUnixMs(int64_t unixMs);
    int64_t toUnixMs() const;
    bool operator==(const Timestamp &o) const { return seconds == o.seconds && fractions == o.fractions; }
};

constexpr int64_t kUnixEpochFrom1904 = 2082844800;  // 1904-01-01 到 1970-01-01 的秒数

using Value = std::variant<int32_t, int64_t, uint32_t, uint64_t, double, std::string, bool, Timestamp>;

struct Property {
    std::string name;
    Value value;
};
using Properties = std::vector<Property>;  // 保持写入顺序

const Value *findProperty(const Properties &props, const std::string &name);

// 对象路径：根 "/"，组 "/'组名'"，通道 "/'组名'/'通道名'"；名字里的单引号写成两个单引号
std::string rootPath();
std::string groupPath(const std::string &group);
std::string channelPath(const std::string &group, const std::string &channel);
// 解析路径为名字列表（根返回空列表）。格式不对返回 false
bool parsePath(const std::string &path, std::vector<std::string> *parts);

// ---- 写入 ----

struct ChannelData {
    std::string group;
    std::string channel;
    DataType type = DataType::Double;
    const void *data = nullptr;  // type 对应的数组，小端
    uint64_t count = 0;
};

class Writer {
public:
    Writer() = default;
    ~Writer();
    Writer(const Writer &) = delete;
    Writer &operator=(const Writer &) = delete;

    // 新建文件（已存在则覆盖）。path 为 UTF-8，Windows 下中文路径可用
    bool open(const std::string &path, std::string *err);
    void close();
    bool isOpen() const { return m_out.is_open(); }

    // 设置属性：在下一次 writeSegment / writeProperties 时写入文件（同名属性后写的覆盖先写的）
    void setFileProperty(const std::string &name, Value v);
    void setGroupProperty(const std::string &group, const std::string &name, Value v);
    void setChannelProperty(const std::string &group, const std::string &channel, const std::string &name, Value v);

    // 写一个段：各通道按顺序追加数据。通道列表、类型、长度与上一段相同且没有待写属性时，只写原始数据。
    // 只支持数值类型通道。通道首次写入后数据类型固定（NI 格式规范），之后换类型返回 false，不写任何字节
    bool writeSegment(const std::vector<ChannelData> &channels, std::string *err);
    // 只写待写属性（没有原始数据）
    bool writeProperties(std::string *err);

    // 便捷接口：写一个通道
    bool write(const std::string &group, const std::string &channel, const std::vector<double> &v, std::string *err);
    bool write(const std::string &group, const std::string &channel, const std::vector<float> &v, std::string *err);
    bool write(const std::string &group, const std::string &channel, const std::vector<int16_t> &v, std::string *err);

    // 设置 LabVIEW 波形属性（wf_start_time、wf_increment、wf_start_offset、wf_samples），下一段写入
    void setWaveformProperties(const std::string &group, const std::string &channel, Timestamp start, double dt,
                               double startOffset_s, int32_t samples);

    uint64_t segmentCount() const { return m_segments; }
    uint64_t bytesWritten() const { return m_bytes; }

private:
    struct PendingObject {
        std::string path;
        Properties props;
    };
    struct IndexEntry {
        std::string path;
        DataType type;
        uint64_t count;
    };

    void setProperty(const std::string &path, const std::string &name, Value v);
    bool writeSegmentImpl(const std::vector<ChannelData> &channels, std::string *err);

    std::ofstream m_out;
    std::vector<PendingObject> m_pending;
    std::set<std::string> m_written;                 // 已写进文件的对象路径
    std::map<std::string, DataType> m_channelTypes;  // 各通道首次写入原始数据时的类型（之后不能改）
    std::vector<IndexEntry> m_prevIndex;             // 上一段的原始数据索引（判断能否省掉元数据）
    bool m_havePrev = false;
    uint64_t m_segments = 0;
    uint64_t m_bytes = 0;
};

// ---- 读取 ----

struct Channel {
    std::string group;
    std::string name;
    DataType type = DataType::Double;  // 最后一次出现的数据类型
    Properties props;
    std::vector<double> data;          // 数值统一转成 double（int64/uint64 超过 2^53 会丢精度）
};

struct Group {
    std::string name;
    Properties props;
};

struct File {
    Properties props;
    std::vector<Group> groups;
    std::vector<Channel> channels;
    uint64_t segments = 0;
    bool truncated = false;  // 最后一段不完整（例如写入时断电），只读出了完整的数据块

    const Group *group(const std::string &name) const;
    const Channel *channel(const std::string &group, const std::string &name) const;
};

// 读取器内部使用：向 v 追加 add 个点之前预留容量。容量不够时至少翻倍（几何扩容），
// 避免每段都精确 reserve 导致反复重新分配、读取开销随段数二次增长
void reserveForAppend(std::vector<double> &v, size_t add);

// 读整个文件。path 为 UTF-8，Windows 下中文路径可用。失败返回 false 并写 err（out 内容不可用）
bool readFile(const std::string &path, File *out, std::string *err);

} // namespace tdms
} // namespace crds
