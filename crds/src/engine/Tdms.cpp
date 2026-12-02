#include "Tdms.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <limits>
#include <map>

namespace crds {
namespace tdms {

namespace {

constexpr uint32_t kTocMetaData = 1u << 1;
constexpr uint32_t kTocNewObjList = 1u << 2;
constexpr uint32_t kTocRawData = 1u << 3;
constexpr uint32_t kTocInterleavedData = 1u << 5;
constexpr uint32_t kTocBigEndian = 1u << 6;
constexpr uint32_t kTocDAQmxRawData = 1u << 7;
constexpr uint32_t kVersion = 4713;
constexpr uint32_t kNoRawData = 0xFFFFFFFFu;
constexpr uint32_t kSameAsPrevious = 0;
constexpr uint32_t kIndexLength = 20;  // 长度字段 + 类型 + 维度 + 个数
constexpr size_t kLeadInSize = 28;

bool hostIsLittleEndian()
{
    const uint16_t x = 1;
    unsigned char b;
    std::memcpy(&b, &x, 1);
    return b == 1;
}

bool isNumeric(DataType t)
{
    switch (t) {
    case DataType::I8:
    case DataType::I16:
    case DataType::I32:
    case DataType::I64:
    case DataType::U8:
    case DataType::U16:
    case DataType::U32:
    case DataType::U64:
    case DataType::Float:
    case DataType::Double:
        return true;
    default:
        return false;
    }
}

// ---- 小端编码 ----
void putU8(std::string &b, uint8_t v)
{
    b.push_back(static_cast<char>(v));
}
void putU32(std::string &b, uint32_t v)
{
    for (int i = 0; i < 4; ++i)
        b.push_back(static_cast<char>((v >> (8 * i)) & 0xFFu));
}
void putU64(std::string &b, uint64_t v)
{
    for (int i = 0; i < 8; ++i)
        b.push_back(static_cast<char>((v >> (8 * i)) & 0xFFu));
}
void putString(std::string &b, const std::string &s)
{
    putU32(b, static_cast<uint32_t>(s.size()));
    b += s;
}
void putDouble(std::string &b, double v)
{
    uint64_t u;
    std::memcpy(&u, &v, 8);
    putU64(b, u);
}

void putValue(std::string &b, const Value &v)
{
    struct Visitor {
        std::string &b;
        void operator()(int32_t x) const
        {
            putU32(b, static_cast<uint32_t>(DataType::I32));
            putU32(b, static_cast<uint32_t>(x));
        }
        void operator()(int64_t x) const
        {
            putU32(b, static_cast<uint32_t>(DataType::I64));
            putU64(b, static_cast<uint64_t>(x));
        }
        void operator()(uint32_t x) const
        {
            putU32(b, static_cast<uint32_t>(DataType::U32));
            putU32(b, x);
        }
        void operator()(uint64_t x) const
        {
            putU32(b, static_cast<uint32_t>(DataType::U64));
            putU64(b, x);
        }
        void operator()(double x) const
        {
            putU32(b, static_cast<uint32_t>(DataType::Double));
            putDouble(b, x);
        }
        void operator()(const std::string &x) const
        {
            putU32(b, static_cast<uint32_t>(DataType::String));
            putString(b, x);
        }
        void operator()(bool x) const
        {
            putU32(b, static_cast<uint32_t>(DataType::Bool));
            putU8(b, static_cast<uint8_t>(x ? 1 : 0));
        }
        void operator()(const Timestamp &x) const
        {
            putU32(b, static_cast<uint32_t>(DataType::TimeStamp));
            putU64(b, x.fractions);
            putU64(b, static_cast<uint64_t>(x.seconds));
        }
    };
    std::visit(Visitor{b}, v);
}

std::string quoteName(const std::string &name)
{
    std::string s = "'";
    for (char c : name) {
        if (c == '\'')
            s += "''";
        else
            s += c;
    }
    s += "'";
    return s;
}

void upsertProperty(Properties &props, const std::string &name, Value v)
{
    for (Property &p : props) {
        if (p.name == name) {
            p.value = std::move(v);
            return;
        }
    }
    props.push_back({name, std::move(v)});
}

// ---- 小端解码 ----
class Cursor {
public:
    Cursor(const unsigned char *p, size_t n) : m_p(p), m_n(n) {}
    size_t remaining() const { return m_n - m_pos; }
    bool bytes(size_t n, const unsigned char **out)
    {
        if (n > remaining())
            return false;
        *out = m_p + m_pos;
        m_pos += n;
        return true;
    }
    bool u8(uint8_t *v)
    {
        const unsigned char *q;
        if (!bytes(1, &q))
            return false;
        *v = q[0];
        return true;
    }
    bool u16(uint16_t *v)
    {
        const unsigned char *q;
        if (!bytes(2, &q))
            return false;
        *v = static_cast<uint16_t>(q[0] | (q[1] << 8));
        return true;
    }
    bool u32(uint32_t *v)
    {
        const unsigned char *q;
        if (!bytes(4, &q))
            return false;
        *v = 0;
        for (int i = 3; i >= 0; --i)
            *v = (*v << 8) | q[i];
        return true;
    }
    bool u64(uint64_t *v)
    {
        const unsigned char *q;
        if (!bytes(8, &q))
            return false;
        *v = 0;
        for (int i = 7; i >= 0; --i)
            *v = (*v << 8) | q[i];
        return true;
    }
    bool str(std::string *s)
    {
        uint32_t n;
        const unsigned char *q;
        if (!u32(&n) || !bytes(n, &q))
            return false;
        s->assign(reinterpret_cast<const char *>(q), n);
        return true;
    }

private:
    const unsigned char *m_p;
    size_t m_n;
    size_t m_pos = 0;
};

bool readValue(Cursor &c, DataType t, Value *out)
{
    switch (t) {
    case DataType::I8: {
        uint8_t v;
        if (!c.u8(&v))
            return false;
        *out = static_cast<int32_t>(static_cast<int8_t>(v));
        return true;
    }
    case DataType::I16: {
        uint16_t v;
        if (!c.u16(&v))
            return false;
        *out = static_cast<int32_t>(static_cast<int16_t>(v));
        return true;
    }
    case DataType::I32: {
        uint32_t v;
        if (!c.u32(&v))
            return false;
        *out = static_cast<int32_t>(v);
        return true;
    }
    case DataType::I64: {
        uint64_t v;
        if (!c.u64(&v))
            return false;
        *out = static_cast<int64_t>(v);
        return true;
    }
    case DataType::U8: {
        uint8_t v;
        if (!c.u8(&v))
            return false;
        *out = static_cast<uint32_t>(v);
        return true;
    }
    case DataType::U16: {
        uint16_t v;
        if (!c.u16(&v))
            return false;
        *out = static_cast<uint32_t>(v);
        return true;
    }
    case DataType::U32: {
        uint32_t v;
        if (!c.u32(&v))
            return false;
        *out = v;
        return true;
    }
    case DataType::U64: {
        uint64_t v;
        if (!c.u64(&v))
            return false;
        *out = v;
        return true;
    }
    case DataType::Float: {
        uint32_t u;
        if (!c.u32(&u))
            return false;
        float f;
        std::memcpy(&f, &u, 4);
        *out = static_cast<double>(f);
        return true;
    }
    case DataType::Double: {
        uint64_t u;
        if (!c.u64(&u))
            return false;
        double d;
        std::memcpy(&d, &u, 8);
        *out = d;
        return true;
    }
    case DataType::String: {
        std::string s;
        if (!c.str(&s))
            return false;
        *out = std::move(s);
        return true;
    }
    case DataType::Bool: {
        uint8_t v;
        if (!c.u8(&v))
            return false;
        *out = v != 0;
        return true;
    }
    case DataType::TimeStamp: {
        Timestamp ts;
        uint64_t s;
        if (!c.u64(&ts.fractions) || !c.u64(&s))
            return false;
        ts.seconds = static_cast<int64_t>(s);
        *out = ts;
        return true;
    }
    }
    return false;
}

// 从原始数据里取一个数值（小端），转成 double
double decodeNumber(const unsigned char *q, DataType t)
{
    uint64_t u = 0;
    const size_t n = typeSize(t);
    for (size_t i = n; i-- > 0;)
        u = (u << 8) | q[i];
    switch (t) {
    case DataType::I8: return static_cast<double>(static_cast<int8_t>(u));
    case DataType::I16: return static_cast<double>(static_cast<int16_t>(u));
    case DataType::I32: return static_cast<double>(static_cast<int32_t>(u));
    case DataType::I64: return static_cast<double>(static_cast<int64_t>(u));
    case DataType::U8:
    case DataType::U16:
    case DataType::U32:
    case DataType::U64:
    case DataType::Bool: return static_cast<double>(u);
    case DataType::Float: {
        const uint32_t w = static_cast<uint32_t>(u);
        float f;
        std::memcpy(&f, &w, 4);
        return static_cast<double>(f);
    }
    case DataType::Double: {
        double d;
        std::memcpy(&d, &u, 8);
        return d;
    }
    default: return 0.0;
    }
}

// 把 UTF-8 路径转成 std::filesystem::path。Windows 上窄字符 fstream 按系统代码页（GBK 等）解释路径，
// 中文路径会打不开或建出乱码文件名；转成 path 后由标准库用宽字符 API 打开（与 Xlsx.cpp 的做法相同）
std::filesystem::path utf8ToPath(const std::string &utf8Path)
{
#if defined(__cpp_char8_t)
    return std::filesystem::path(reinterpret_cast<const char8_t *>(utf8Path.c_str()));
#else
    return std::filesystem::u8path(utf8Path);
#endif
}

void setErr(std::string *err, const std::string &msg)
{
    if (err)
        *err = msg;
}

} // namespace

size_t typeSize(DataType t)
{
    switch (t) {
    case DataType::I8:
    case DataType::U8:
    case DataType::Bool: return 1;
    case DataType::I16:
    case DataType::U16: return 2;
    case DataType::I32:
    case DataType::U32:
    case DataType::Float: return 4;
    case DataType::I64:
    case DataType::U64:
    case DataType::Double: return 8;
    case DataType::TimeStamp: return 16;
    case DataType::String: return 0;
    }
    return 0;
}

Timestamp Timestamp::fromUnixMs(int64_t unixMs)
{
    int64_t secs = unixMs / 1000;
    int64_t rem = unixMs % 1000;
    if (rem < 0) {
        rem += 1000;
        --secs;
    }
    Timestamp t;
    t.seconds = secs + kUnixEpochFrom1904;
    // 2^64 / 1000 = 18446744073709551.616，拆成整数和小数两部分算，避免 128 位乘法
    const uint64_t r = static_cast<uint64_t>(rem);
    t.fractions = r * 18446744073709551ull + r * 616ull / 1000ull;
    return t;
}

int64_t Timestamp::toUnixMs() const
{
    const double frac = static_cast<double>(fractions) / 18446744073709551616.0;
    return (seconds - kUnixEpochFrom1904) * 1000 + static_cast<int64_t>(std::llround(frac * 1000.0));
}

const Value *findProperty(const Properties &props, const std::string &name)
{
    for (const Property &p : props)
        if (p.name == name)
            return &p.value;
    return nullptr;
}

std::string rootPath()
{
    return "/";
}

std::string groupPath(const std::string &group)
{
    return "/" + quoteName(group);
}

std::string channelPath(const std::string &group, const std::string &channel)
{
    return "/" + quoteName(group) + "/" + quoteName(channel);
}

bool parsePath(const std::string &path, std::vector<std::string> *parts)
{
    parts->clear();
    if (path == "/")
        return true;
    size_t i = 0;
    while (i < path.size()) {
        if (path[i] != '/' || i + 1 >= path.size() || path[i + 1] != '\'')
            return false;
        i += 2;
        std::string name;
        bool closed = false;
        while (i < path.size()) {
            if (path[i] == '\'') {
                if (i + 1 < path.size() && path[i + 1] == '\'') {
                    name += '\'';
                    i += 2;
                    continue;
                }
                ++i;
                closed = true;
                break;
            }
            name += path[i++];
        }
        if (!closed)
            return false;
        parts->push_back(std::move(name));
    }
    return !parts->empty();
}

// ---------------------------------------------------------------- Writer

Writer::~Writer()
{
    close();
}

bool Writer::open(const std::string &path, std::string *err)
{
    close();
    if (!hostIsLittleEndian()) {
        setErr(err, "TDMS 写入器只支持小端主机");
        return false;
    }
    m_out.open(utf8ToPath(path), std::ios::binary | std::ios::trunc);
    if (!m_out.is_open()) {
        setErr(err, "无法创建 TDMS 文件：" + path);
        return false;
    }
    m_pending.clear();
    m_written.clear();
    m_channelTypes.clear();
    m_prevIndex.clear();
    m_havePrev = false;
    m_segments = 0;
    m_bytes = 0;
    return true;
}

void Writer::close()
{
    if (!m_out.is_open())
        return;
    if (!m_pending.empty())
        writeProperties(nullptr);  // 没来得及写的属性补一个只有元数据的段
    m_out.close();
}

void Writer::setProperty(const std::string &path, const std::string &name, Value v)
{
    for (PendingObject &o : m_pending) {
        if (o.path == path) {
            upsertProperty(o.props, name, std::move(v));
            return;
        }
    }
    PendingObject o;
    o.path = path;
    o.props.push_back({name, std::move(v)});
    m_pending.push_back(std::move(o));
}

void Writer::setFileProperty(const std::string &name, Value v)
{
    setProperty(rootPath(), name, std::move(v));
}

void Writer::setGroupProperty(const std::string &group, const std::string &name, Value v)
{
    setProperty(groupPath(group), name, std::move(v));
}

void Writer::setChannelProperty(const std::string &group, const std::string &channel, const std::string &name,
                                Value v)
{
    setProperty(channelPath(group, channel), name, std::move(v));
}

void Writer::setWaveformProperties(const std::string &group, const std::string &channel, Timestamp start, double dt,
                                   double startOffset_s, int32_t samples)
{
    setChannelProperty(group, channel, "wf_start_time", start);
    setChannelProperty(group, channel, "wf_increment", dt);
    setChannelProperty(group, channel, "wf_start_offset", startOffset_s);
    setChannelProperty(group, channel, "wf_samples", samples);
}

bool Writer::writeSegment(const std::vector<ChannelData> &channels, std::string *err)
{
    if (!m_out.is_open()) {
        setErr(err, "TDMS 文件未打开");
        return false;
    }
    if (channels.empty()) {
        setErr(err, "没有要写的通道");
        return false;
    }
    return writeSegmentImpl(channels, err);
}

bool Writer::writeProperties(std::string *err)
{
    if (!m_out.is_open()) {
        setErr(err, "TDMS 文件未打开");
        return false;
    }
    if (m_pending.empty())
        return true;
    return writeSegmentImpl({}, err);
}

bool Writer::write(const std::string &group, const std::string &channel, const std::vector<double> &v,
                   std::string *err)
{
    return writeSegment({{group, channel, DataType::Double, v.data(), v.size()}}, err);
}

bool Writer::write(const std::string &group, const std::string &channel, const std::vector<float> &v,
                   std::string *err)
{
    return writeSegment({{group, channel, DataType::Float, v.data(), v.size()}}, err);
}

bool Writer::write(const std::string &group, const std::string &channel, const std::vector<int16_t> &v,
                   std::string *err)
{
    return writeSegment({{group, channel, DataType::I16, v.data(), v.size()}}, err);
}

bool Writer::writeSegmentImpl(const std::vector<ChannelData> &channels, std::string *err)
{
    // 校验通道、算原始数据长度
    std::vector<IndexEntry> index;
    index.reserve(channels.size());
    uint64_t rawLen = 0;
    for (const ChannelData &c : channels) {
        if (!isNumeric(c.type)) {
            setErr(err, "TDMS 通道只支持数值类型：" + c.group + "/" + c.channel);
            return false;
        }
        if (c.count > 0 && !c.data) {
            setErr(err, "通道数据为空指针：" + c.group + "/" + c.channel);
            return false;
        }
        const std::string path = channelPath(c.group, c.channel);
        for (const IndexEntry &e : index) {
            if (e.path == path) {
                setErr(err, "同一段里通道重复：" + c.group + "/" + c.channel);
                return false;
            }
        }
        // NI 格式规范（Raw Data 一节）：通道首次写入原始数据后不能再改数据类型。
        // 按通道路径记住首次写入的类型（通道可能隔段再出现，不能只比上一段索引），在写任何字节之前拒绝
        const auto typeIt = m_channelTypes.find(path);
        if (typeIt != m_channelTypes.end() && typeIt->second != c.type) {
            setErr(err, "通道已按另一种数据类型写过，不能改变类型：" + c.group + "/" + c.channel);
            return false;
        }
        const uint64_t sz = typeSize(c.type);
        if (c.count > (std::numeric_limits<uint64_t>::max() - rawLen) / sz) {
            setErr(err, "TDMS 段长度溢出");
            return false;
        }
        rawLen += c.count * sz;
        index.push_back({path, c.type, c.count});
    }

    bool sameAsPrev = m_havePrev && m_pending.empty() && index.size() == m_prevIndex.size();
    for (size_t i = 0; sameAsPrev && i < index.size(); ++i) {
        const IndexEntry &a = index[i];
        const IndexEntry &b = m_prevIndex[i];
        sameAsPrev = a.path == b.path && a.type == b.type && a.count == b.count;
    }

    std::string meta;
    uint32_t toc = 0;
    std::vector<std::string> paths;  // 本段元数据里的对象（父对象在前）
    if (!sameAsPrev) {
        auto add = [&paths](const std::string &p) {
            if (std::find(paths.begin(), paths.end(), p) == paths.end())
                paths.push_back(p);
        };
        auto addWithParents = [&](const std::string &p) {
            std::vector<std::string> parts;
            parsePath(p, &parts);
            if (!m_written.count(rootPath()))
                add(rootPath());
            if (parts.size() == 2 && !m_written.count(groupPath(parts[0])))
                add(groupPath(parts[0]));
            add(p);
        };
        for (const PendingObject &o : m_pending)
            addWithParents(o.path);
        for (const ChannelData &c : channels)
            addWithParents(channelPath(c.group, c.channel));
        // 父对象（根、组）排在子对象前面
        std::stable_sort(paths.begin(), paths.end(), [](const std::string &a, const std::string &b) {
            auto depth = [](const std::string &p) {
                std::vector<std::string> parts;
                parsePath(p, &parts);
                return parts.size();
            };
            return depth(a) < depth(b);
        });
        // 带原始数据的通道必须严格按实际写入顺序排在元数据里：读取方按元数据中的顺序切分原始数据。
        // 只靠上面的按深度排序时，先设了属性的通道会排到前面，造成数据串道。
        {
            std::vector<std::string> ordered;
            ordered.reserve(paths.size());
            for (const std::string &p : paths) {
                bool raw = false;
                for (const IndexEntry &e : index)
                    if (e.path == p)
                        raw = true;
                if (!raw)
                    ordered.push_back(p);
            }
            for (const IndexEntry &e : index)
                ordered.push_back(e.path);
            paths.swap(ordered);
        }

        putU32(meta, static_cast<uint32_t>(paths.size()));
        for (const std::string &p : paths) {
            putString(meta, p);
            const IndexEntry *idx = nullptr;
            for (const IndexEntry &e : index)
                if (e.path == p)
                    idx = &e;
            if (idx) {
                putU32(meta, kIndexLength);
                putU32(meta, static_cast<uint32_t>(idx->type));
                putU32(meta, 1);  // 维度，规范要求为 1
                putU64(meta, idx->count);
            } else {
                putU32(meta, kNoRawData);
            }
            const Properties *props = nullptr;
            for (const PendingObject &o : m_pending)
                if (o.path == p)
                    props = &o.props;
            putU32(meta, props ? static_cast<uint32_t>(props->size()) : 0u);
            if (props) {
                for (const Property &prop : *props) {
                    putString(meta, prop.name);
                    putValue(meta, prop.value);
                }
            }
        }
        toc |= kTocMetaData | kTocNewObjList;
    }
    if (!channels.empty())
        toc |= kTocRawData;

    std::string lead;
    lead += "TDSm";
    putU32(lead, toc);
    putU32(lead, kVersion);
    putU64(lead, static_cast<uint64_t>(meta.size()) + rawLen);  // 段剩余长度（元数据 + 原始数据）
    putU64(lead, static_cast<uint64_t>(meta.size()));            // 原始数据相对元数据起点的偏移

    m_out.write(lead.data(), static_cast<std::streamsize>(lead.size()));
    m_out.write(meta.data(), static_cast<std::streamsize>(meta.size()));
    for (const ChannelData &c : channels) {
        const uint64_t n = c.count * typeSize(c.type);
        if (n > 0)
            m_out.write(static_cast<const char *>(c.data), static_cast<std::streamsize>(n));
    }
    m_out.flush();
    if (!m_out.good()) {
        setErr(err, "写 TDMS 文件失败（磁盘满或设备已移除？）");
        return false;
    }

    for (const std::string &p : paths)
        m_written.insert(p);
    for (const IndexEntry &e : index)
        m_channelTypes.emplace(e.path, e.type);
    m_pending.clear();
    // 只有带原始数据的段才能作为下一段省略元数据的依据：只写属性的段用了新对象列表，不含通道索引
    m_havePrev = !channels.empty();
    m_prevIndex = std::move(index);
    ++m_segments;
    m_bytes += lead.size() + meta.size() + rawLen;
    return true;
}

// ---------------------------------------------------------------- 读取

const Group *File::group(const std::string &name) const
{
    for (const Group &g : groups)
        if (g.name == name)
            return &g;
    return nullptr;
}

const Channel *File::channel(const std::string &group, const std::string &name) const
{
    for (const Channel &c : channels)
        if (c.group == group && c.name == name)
            return &c;
    return nullptr;
}

void reserveForAppend(std::vector<double> &v, size_t add)
{
    const size_t need = v.size() + add;
    if (need <= v.capacity())
        return;
    // 至少翻倍：逐段读入 N 段时重新分配次数为 O(log N)，总拷贝量与最终点数同阶
    v.reserve(std::max(need, v.capacity() * 2));
}

namespace {

constexpr size_t kNoChannel = static_cast<size_t>(-1);

struct ActiveObject {
    std::string path;
    bool hasRaw = false;
    DataType type = DataType::Double;
    uint64_t count = 0;
    size_t channel = kNoChannel;  // 在 File::channels 里的下标；通道对象才有（不存指针，vector 扩容会失效）
};

class Reader {
public:
    explicit Reader(File *f) : m_f(f) {}

    // 按路径找到 / 建立对象，返回其属性表；通道还返回它在 File::channels 里的下标
    bool object(const std::string &path, Properties **props, size_t *ch, std::string *err)
    {
        std::vector<std::string> parts;
        if (!parsePath(path, &parts) || parts.size() > 2) {
            setErr(err, "TDMS 对象路径格式不对：" + path);
            return false;
        }
        *ch = kNoChannel;
        if (parts.empty()) {
            *props = &m_f->props;
            return true;
        }
        size_t gi = m_f->groups.size();
        for (size_t i = 0; i < m_f->groups.size(); ++i)
            if (m_f->groups[i].name == parts[0])
                gi = i;
        if (gi == m_f->groups.size())
            m_f->groups.push_back({parts[0], {}});
        if (parts.size() == 1) {
            *props = &m_f->groups[gi].props;
            return true;
        }
        auto it = m_channelIndex.find(path);
        if (it == m_channelIndex.end()) {
            Channel c;
            c.group = parts[0];
            c.name = parts[1];
            m_f->channels.push_back(std::move(c));
            it = m_channelIndex.emplace(path, m_f->channels.size() - 1).first;
        }
        *ch = it->second;
        *props = &m_f->channels[it->second].props;
        return true;
    }

    bool metadata(Cursor &c, bool newList, std::string *err)
    {
        if (newList)
            m_active.clear();
        uint32_t nObj;
        if (!c.u32(&nObj)) {
            setErr(err, "TDMS 元数据不完整");
            return false;
        }
        for (uint32_t i = 0; i < nObj; ++i) {
            std::string path;
            uint32_t idxLen;
            if (!c.str(&path) || !c.u32(&idxLen)) {
                setErr(err, "TDMS 元数据不完整");
                return false;
            }
            Properties *props = nullptr;
            size_t ch = kNoChannel;
            if (!object(path, &props, &ch, err))
                return false;

            ActiveObject obj;
            obj.path = path;
            obj.channel = ch;
            if (idxLen == kNoRawData) {
                obj.hasRaw = false;
            } else if (idxLen == kSameAsPrevious) {
                auto it = m_lastIndex.find(path);
                if (it == m_lastIndex.end()) {
                    setErr(err, "TDMS 对象引用了不存在的上一段索引：" + path);
                    return false;
                }
                obj.hasRaw = true;
                obj.type = it->second.first;
                obj.count = it->second.second;
            } else {
                uint32_t type, dim;
                uint64_t count;
                if (!c.u32(&type) || !c.u32(&dim) || !c.u64(&count)) {
                    setErr(err, "TDMS 原始数据索引不完整");
                    return false;
                }
                if (dim != 1) {
                    setErr(err, "TDMS 数组维度必须为 1：" + path);
                    return false;
                }
                const DataType t = static_cast<DataType>(type);
                if (t == DataType::String) {
                    setErr(err, "不支持字符串类型的通道数据：" + path);
                    return false;
                }
                if (!isNumeric(t) && t != DataType::Bool) {
                    setErr(err, "不支持的通道数据类型 " + std::to_string(type) + "：" + path);
                    return false;
                }
                if (idxLen != kIndexLength) {
                    setErr(err, "TDMS 原始数据索引长度不对：" + path);
                    return false;
                }
                obj.hasRaw = true;
                obj.type = t;
                obj.count = count;
                m_lastIndex[path] = {t, count};
            }
            if (obj.hasRaw && ch == kNoChannel) {
                setErr(err, "只有通道对象能带原始数据：" + path);
                return false;
            }
            if (obj.hasRaw)
                m_f->channels[ch].type = obj.type;

            uint32_t nProps;
            if (!c.u32(&nProps)) {
                setErr(err, "TDMS 属性不完整");
                return false;
            }
            for (uint32_t k = 0; k < nProps; ++k) {
                std::string name;
                uint32_t type;
                Value v;
                if (!c.str(&name) || !c.u32(&type) || !readValue(c, static_cast<DataType>(type), &v)) {
                    setErr(err, "TDMS 属性不完整或类型不支持：" + path);
                    return false;
                }
                upsertProperty(*props, name, std::move(v));
            }

            auto it = std::find_if(m_active.begin(), m_active.end(),
                                   [&](const ActiveObject &a) { return a.path == path; });
            if (it != m_active.end())
                *it = obj;
            else
                m_active.push_back(obj);
        }
        m_haveList = true;
        return true;
    }

    // complete = false：最后一段被截断，n 只是实际剩下的字节数，不能拿来校验声明的个数
    bool rawData(const unsigned char *p, uint64_t n, bool interleaved, bool complete, std::string *err)
    {
        if (!m_haveList) {
            setErr(err, "TDMS 段缺少元数据");
            return false;
        }
        std::vector<const ActiveObject *> chs;
        uint64_t chunk = 0;
        for (const ActiveObject &a : m_active) {
            if (!a.hasRaw)
                continue;
            const uint64_t sz = typeSize(a.type);
            const uint64_t limit = complete ? n : std::numeric_limits<uint64_t>::max();
            if (sz == 0 || a.count > limit / sz || chunk > limit - a.count * sz) {
                setErr(err, "TDMS 数据个数超出段长度：" + a.path);
                return false;
            }
            chunk += a.count * sz;
            chs.push_back(&a);
        }
        if (chunk == 0)
            return true;
        const uint64_t nChunks = n / chunk;
        if (interleaved) {
            for (const ActiveObject *a : chs) {
                if (a->count != chs.front()->count) {
                    setErr(err, "交错存储的通道个数不一致");
                    return false;
                }
            }
        }
        for (const ActiveObject *a : chs) {
            reserveForAppend(m_f->channels[a->channel].data, static_cast<size_t>(a->count * nChunks));
        }
        const unsigned char *q = p;
        for (uint64_t k = 0; k < nChunks; ++k) {
            if (interleaved) {
                const uint64_t cnt = chs.front()->count;
                for (uint64_t i = 0; i < cnt; ++i) {
                    for (const ActiveObject *a : chs) {
                        m_f->channels[a->channel].data.push_back(decodeNumber(q, a->type));
                        q += typeSize(a->type);
                    }
                }
            } else {
                for (const ActiveObject *a : chs) {
                    const size_t sz = typeSize(a->type);
                    std::vector<double> &d = m_f->channels[a->channel].data;
                    for (uint64_t i = 0; i < a->count; ++i) {
                        d.push_back(decodeNumber(q, a->type));
                        q += sz;
                    }
                }
            }
        }
        return true;
    }

private:
    File *m_f;
    std::vector<ActiveObject> m_active;
    bool m_haveList = false;
    std::map<std::string, std::pair<DataType, uint64_t>> m_lastIndex;
    std::map<std::string, size_t> m_channelIndex;
};

} // namespace

bool readFile(const std::string &path, File *out, std::string *err)
{
    *out = File();
    std::ifstream in(utf8ToPath(path), std::ios::binary);
    if (!in.is_open()) {
        setErr(err, "无法打开 TDMS 文件：" + path);
        return false;
    }
    in.seekg(0, std::ios::end);
    const uint64_t fileSize = static_cast<uint64_t>(in.tellg());
    in.seekg(0, std::ios::beg);

    Reader reader(out);
    uint64_t pos = 0;
    std::vector<unsigned char> buf;
    while (pos < fileSize) {
        if (fileSize - pos < kLeadInSize) {
            out->truncated = true;
            break;
        }
        unsigned char lead[kLeadInSize];
        in.seekg(static_cast<std::streamoff>(pos));
        if (!in.read(reinterpret_cast<char *>(lead), kLeadInSize)) {
            setErr(err, "读 TDMS 段头失败");
            return false;
        }
        Cursor lc(lead, kLeadInSize);
        const unsigned char *tag;
        uint32_t toc, version;
        uint64_t nextOff, rawOff;
        lc.bytes(4, &tag);
        lc.u32(&toc);
        lc.u32(&version);
        lc.u64(&nextOff);
        lc.u64(&rawOff);
        if (std::memcmp(tag, "TDSm", 4) != 0) {
            setErr(err, std::memcmp(tag, "TDSh", 4) == 0 ? "这是 TDMS 索引文件（.tdms_index），请打开 .tdms 文件"
                                                         : "不是 TDMS 文件（段标识不对）");
            return false;
        }
        if (toc & kTocBigEndian) {
            setErr(err, "不支持大端 TDMS 文件");
            return false;
        }
        if (toc & kTocDAQmxRawData) {
            setErr(err, "不支持 DAQmx 原始格式的 TDMS 数据");
            return false;
        }
        if (version != 4712 && version != 4713) {
            setErr(err, "不支持的 TDMS 版本 " + std::to_string(version));
            return false;
        }

        const uint64_t bodyStart = pos + kLeadInSize;
        const uint64_t avail = fileSize - bodyStart;
        uint64_t bodyLen = nextOff;
        bool lastTruncated = false;
        if (nextOff == std::numeric_limits<uint64_t>::max() || nextOff > avail) {
            // 写入时中断：段头写好了但数据没写完，只读完整的数据块
            bodyLen = avail;
            lastTruncated = true;
        }
        if (rawOff > bodyLen) {
            if (lastTruncated) {
                out->truncated = true;
                break;  // 连元数据都不完整，丢弃这一段
            }
            setErr(err, "TDMS 段头的原始数据偏移超出段长度");
            return false;
        }

        buf.resize(static_cast<size_t>(bodyLen));
        if (bodyLen > 0 && !in.read(reinterpret_cast<char *>(buf.data()), static_cast<std::streamsize>(bodyLen))) {
            setErr(err, "读 TDMS 段失败");
            return false;
        }
        if (toc & kTocMetaData) {
            Cursor mc(buf.data(), static_cast<size_t>(rawOff));
            if (!reader.metadata(mc, (toc & kTocNewObjList) != 0, err))
                return false;
        }
        if (toc & kTocRawData) {
            if (!reader.rawData(buf.data() + rawOff, bodyLen - rawOff, (toc & kTocInterleavedData) != 0,
                                !lastTruncated, err))
                return false;
        }
        ++out->segments;
        if (lastTruncated) {
            out->truncated = true;
            break;
        }
        pos = bodyStart + bodyLen;
    }
    return true;
}

} // namespace tdms
} // namespace crds

