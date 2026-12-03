#include "RawTdms.h"

#include "BatchAnalysis.h"

#include <filesystem>
#include <system_error>

namespace fs = std::filesystem;

namespace crds {

namespace {

fs::path u8ToPath(const std::string &s)
{
#if defined(__cpp_char8_t)
    return fs::path(std::u8string(s.begin(), s.end()));
#else
    return fs::u8path(s);
#endif
}

std::string pathToU8(const fs::path &p)
{
#if defined(__cpp_char8_t)
    const std::u8string u = p.u8string();
    return std::string(u.begin(), u.end());
#else
    return p.u8string();
#endif
}

void setErr(std::string *err, const std::string &msg)
{
    if (err)
        *err = msg;
}

// 一条波形一段：段头 28 字节 + signal + 6 个元数据值（与上一段相同时不写元数据）
uint64_t segmentBytes(size_t samples)
{
    return 28 + static_cast<uint64_t>(samples) * sizeof(float) + 8 + 8 + 8 + 4 + 8 + 8;
}

} // namespace

const char *rawTdmsModeName(RawTdmsMode m)
{
    switch (m) {
    case RawTdmsMode::Off: return "off";
    case RawTdmsMode::Averaged: return "averaged";
    case RawTdmsMode::Raw: return "raw";
    }
    return "off";
}

RawTdmsWriter::~RawTdmsWriter()
{
    close();
}

std::string RawTdmsWriter::fileName(const std::string &stamp, int part)
{
    if (part <= 1)
        return "raw_" + stamp + ".tdms";
    return "raw_" + stamp + "_p" + std::to_string(part) + ".tdms";
}

uint64_t RawTdmsWriter::bytes() const
{
    return m_closedBytes + (m_w.isOpen() ? m_w.bytesWritten() : 0);
}

bool RawTdmsWriter::open(const std::string &dir, const std::string &stamp, const RawTdmsOptions &opt,
                         const tdms::Properties &fileProps, std::string *err)
{
    close();
    m_files.clear();
    m_records = 0;
    m_closedBytes = 0;
    m_opt = opt;
    if (opt.mode == RawTdmsMode::Off) {
        setErr(err, "原始波形 TDMS 模式为“不保存”");
        return false;
    }
    if (stamp.empty()) {
        setErr(err, "TDMS 文件名时间戳为空");
        return false;
    }
    m_dir = dir;
    m_stamp = stamp;
    m_fileProps = fileProps;
    if (!openPart(1, err))
        return false;
    m_open = true;
    return true;
}

bool RawTdmsWriter::openPart(int part, std::string *err)
{
    const fs::path p = u8ToPath(m_dir) / u8ToPath(fileName(m_stamp, part));
    std::error_code ec;
    if (fs::exists(p, ec) || ec) {
        // 不覆盖已有文件（例如同目录下另一次录制留下的同名文件）
        setErr(err, ec ? "无法检查 TDMS 文件是否已存在：" + ec.message()
                       : "TDMS 文件已存在，不覆盖：" + pathToU8(p));
        return false;
    }
    std::string e;
    if (!m_w.open(pathToU8(p), &e)) {
        setErr(err, e);
        return false;
    }
    m_files.push_back(pathToU8(p));
    m_part = part;
    m_partRecords = 0;
    m_samples = 0;
    m_dt = 0.0;
    m_preTrigger = 0;
    m_averages = 1;
    // 文件属性在第一段写入；一条波形都没写就关闭时，close() 补一个只有属性的段，文件仍然合法
    for (const tdms::Property &pr : m_fileProps)
        m_w.setFileProperty(pr.name, pr.value);
    m_w.setFileProperty("raw_mode", std::string(rawTdmsModeName(m_opt.mode)));
    m_w.setFileProperty("part", static_cast<int32_t>(part));
    return true;
}

void RawTdmsWriter::closePart()
{
    if (!m_w.isOpen())
        return;
    m_w.close();
    m_closedBytes += m_w.bytesWritten();
    // 只读：与 TXT 结果一致，防止误改原始数据
    std::error_code ec;
    fs::permissions(u8ToPath(m_files.back()), fs::perms::owner_write | fs::perms::group_write | fs::perms::others_write,
                    fs::perm_options::remove, ec);
}

void RawTdmsWriter::fail()
{
    closePart();
    m_open = false;
}

void RawTdmsWriter::close()
{
    closePart();
    m_open = false;
}

bool RawTdmsWriter::write(const Record &r, int averagesApplied, std::string *err, bool groupStart)
{
    if (!m_open) {
        setErr(err, "TDMS 文件未打开");
        return false;
    }
    if (r.signal.empty())
        return true;
    if (m_records == 0 && !groupStart)
        return true;  // 录制开始前就开始的一组，后半不写
    if (averagesApplied < 1)
        averagesApplied = 1;

    const size_t samples = r.signal.size();
    const bool shapeChanged = m_partRecords > 0
                              && (samples != m_samples || r.dt != m_dt || r.preTrigger != m_preTrigger
                                  || averagesApplied != m_averages);
    const bool overSize = groupStart && m_partRecords > 0 && m_opt.maxFileBytes > 0
                          && m_w.bytesWritten() + segmentBytes(samples) > m_opt.maxFileBytes;
    if (shapeChanged || overSize) {
        closePart();
        std::string e;
        if (!openPart(m_part + 1, &e)) {
            m_open = false;
            setErr(err, "TDMS 分卷失败：" + e);
            return false;
        }
    }

    const std::string g = batch::kRawGroup;
    const std::string sig = batch::kSignalChannel;
    if (m_partRecords == 0) {
        m_samples = samples;
        m_dt = r.dt;
        m_preTrigger = r.preTrigger;
        m_averages = averagesApplied;
        m_w.setFileProperty("averages_applied", static_cast<int32_t>(averagesApplied));
        m_w.setFileProperty("created", tdms::Timestamp::fromUnixMs(r.hostTimeMs));
        m_w.setWaveformProperties(g, sig, tdms::Timestamp::fromUnixMs(r.hostTimeMs), r.dt, -r.preTrigger * r.dt,
                                  static_cast<int32_t>(samples));
        m_w.setChannelProperty(g, sig, "unit_string", std::string("V"));
    }

    const uint64_t seq = r.seq;
    const int64_t tms = r.hostTimeMs;
    const double nu = r.wavenumber;
    const int32_t scanIndex = r.scanIndex;
    const uint64_t cycle = r.scanCycle;
    const uint64_t ver = r.configVersion;
    const std::vector<tdms::ChannelData> chans = {
        {g, sig, tdms::DataType::Float, r.signal.data(), samples},
        {g, batch::kSeqChannel, tdms::DataType::U64, &seq, 1},
        {g, batch::kTimeChannel, tdms::DataType::I64, &tms, 1},
        {g, batch::kWavenumberChannel, tdms::DataType::Double, &nu, 1},
        {g, batch::kScanIndexChannel, tdms::DataType::I32, &scanIndex, 1},
        {g, batch::kScanCycleChannel, tdms::DataType::U64, &cycle, 1},
        {g, batch::kConfigVersionChannel, tdms::DataType::U64, &ver, 1},
    };
    std::string e;
    if (!m_w.writeSegment(chans, &e)) {
        fail();
        setErr(err, "写 TDMS 失败：" + e);
        return false;
    }
    ++m_partRecords;
    ++m_records;
    return true;
}

} // namespace crds
