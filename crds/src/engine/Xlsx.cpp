// Excel（.xlsx）写入器，说明见 Xlsx.h 与 docs/xlsx.md
#include "engine/Xlsx.h"

#include <algorithm>
#include <charconv>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <limits>
#include <system_error>
#include <unordered_map>

namespace crds {
namespace xlsx {

namespace {

void setErr(std::string *err, const std::string &msg)
{
    if (err)
        *err = msg;
}

bool isHex(char c)
{
    return (c >= '0' && c <= '9') || (c >= 'A' && c <= 'F') || (c >= 'a' && c <= 'f');
}

void appendHex4(std::string &out, unsigned v)
{
    static const char kDigits[] = "0123456789ABCDEF";
    out += "_x";
    for (int shift = 12; shift >= 0; shift -= 4)
        out.push_back(kDigits[(v >> shift) & 0xF]);
    out.push_back('_');
}

// ASCII 大小写不敏感的比较键（Excel 表名不区分大小写；非 ASCII 字符按原样比较）
std::string foldAscii(const std::string &s)
{
    std::string r = s;
    for (char &c : r) {
        if (c >= 'A' && c <= 'Z')
            c = static_cast<char>(c - 'A' + 'a');
    }
    return r;
}

std::string quoted(const std::string &s)
{
    return "\"" + s + "\"";
}

std::string sheetLabel(const Sheet &sh, size_t index)
{
    return "工作表 " + quoted(sh.name()) + "（第 " + std::to_string(index + 1) + " 个）";
}

void putU16(std::string &b, uint32_t v)
{
    b.push_back(static_cast<char>(v & 0xFF));
    b.push_back(static_cast<char>((v >> 8) & 0xFF));
}

void putU32(std::string &b, uint32_t v)
{
    for (int i = 0; i < 4; ++i)
        b.push_back(static_cast<char>((v >> (8 * i)) & 0xFF));
}

const uint32_t *crcTable()
{
    static const struct Table {
        uint32_t v[256];
        Table()
        {
            for (uint32_t i = 0; i < 256; ++i) {
                uint32_t c = i;
                for (int k = 0; k < 8; ++k)
                    c = (c & 1u) ? (0xEDB88320u ^ (c >> 1)) : (c >> 1);
                v[i] = c;
            }
        }
    } table;
    return table.v;
}

const char kXmlDecl[] = "<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?>\n";
const char kNsMain[] = "http://schemas.openxmlformats.org/spreadsheetml/2006/main";
const char kNsRel[] = "http://schemas.openxmlformats.org/officeDocument/2006/relationships";
const char kNsPkgRel[] = "http://schemas.openxmlformats.org/package/2006/relationships";
const char kRelWorksheet[] = "http://schemas.openxmlformats.org/officeDocument/2006/relationships/worksheet";
const char kRelStyles[] = "http://schemas.openxmlformats.org/officeDocument/2006/relationships/styles";
const char kRelSst[] = "http://schemas.openxmlformats.org/officeDocument/2006/relationships/sharedStrings";
const char kRelOfficeDoc[] = "http://schemas.openxmlformats.org/officeDocument/2006/relationships/officeDocument";
const char kCtWorkbook[] = "application/vnd.openxmlformats-officedocument.spreadsheetml.sheet.main+xml";
const char kCtWorksheet[] = "application/vnd.openxmlformats-officedocument.spreadsheetml.worksheet+xml";
const char kCtStyles[] = "application/vnd.openxmlformats-officedocument.spreadsheetml.styles+xml";
const char kCtSst[] = "application/vnd.openxmlformats-officedocument.spreadsheetml.sharedStrings+xml";

// 样式表：xf 下标与 Style 枚举值一一对应
std::string stylesXml()
{
    std::string x = kXmlDecl;
    x += "<styleSheet xmlns=\"";
    x += kNsMain;
    x += "\">"
         "<numFmts count=\"1\"><numFmt numFmtId=\"164\" formatCode=\"yyyy-mm-dd hh:mm:ss.000\"/></numFmts>"
         "<fonts count=\"2\">"
         "<font><sz val=\"11\"/><name val=\"Calibri\"/><family val=\"2\"/></font>"
         "<font><b/><sz val=\"11\"/><name val=\"Calibri\"/><family val=\"2\"/></font>"
         "</fonts>"
         "<fills count=\"2\"><fill><patternFill patternType=\"none\"/></fill>"
         "<fill><patternFill patternType=\"gray125\"/></fill></fills>"
         "<borders count=\"1\"><border><left/><right/><top/><bottom/><diagonal/></border></borders>"
         "<cellStyleXfs count=\"1\"><xf numFmtId=\"0\" fontId=\"0\" fillId=\"0\" borderId=\"0\"/></cellStyleXfs>"
         "<cellXfs count=\"3\">"
         "<xf numFmtId=\"0\" fontId=\"0\" fillId=\"0\" borderId=\"0\" xfId=\"0\"/>"
         "<xf numFmtId=\"0\" fontId=\"1\" fillId=\"0\" borderId=\"0\" xfId=\"0\" applyFont=\"1\"/>"
         "<xf numFmtId=\"164\" fontId=\"0\" fillId=\"0\" borderId=\"0\" xfId=\"0\" applyNumberFormat=\"1\"/>"
         "</cellXfs>"
         "<cellStyles count=\"1\"><cellStyle name=\"Normal\" xfId=\"0\" builtinId=\"0\"/></cellStyles>"
         "</styleSheet>";
    return x;
}

bool isWhitespace(char c)
{
    return c == ' ' || c == '\t' || c == '\n' || c == '\r';
}

} // namespace

// ---- Cell / Sheet ----

Cell Cell::empty(Style s)
{
    Cell c;
    c.style = s;
    return c;
}

Cell Cell::num(double v, Style s)
{
    Cell c;
    c.style = s;
    if (std::isfinite(v)) {
        c.kind = Kind::Number;
        c.number = v;
    }
    return c;
}

Cell Cell::str(std::string v, Style s)
{
    Cell c;
    c.kind = Kind::Text;
    c.style = s;
    c.text = std::move(v);
    return c;
}

Cell Cell::boolean(bool v, Style s)
{
    Cell c;
    c.kind = Kind::Bool;
    c.style = s;
    c.number = v ? 1.0 : 0.0;
    return c;
}

Cell Cell::dateTime(double unixSeconds)
{
    return num(excelSerialFromUnix(unixSeconds), Style::DateTime);
}

void Sheet::addHeader(const std::vector<std::string> &titles)
{
    Row r;
    r.reserve(titles.size());
    for (const std::string &t : titles)
        r.push_back(Cell::str(t, Style::Header));
    addRow(std::move(r));
}

void Sheet::addNumbers(const std::vector<double> &values)
{
    Row r;
    r.reserve(values.size());
    for (double v : values)
        r.push_back(Cell::num(v));
    addRow(std::move(r));
}

void Sheet::setColumnWidth(int col, double width)
{
    for (ColWidth &w : m_widths) {
        if (w.col == col) {
            w.width = width;
            return;
        }
    }
    m_widths.push_back({col, width});
}

Sheet &Workbook::addSheet(std::string name)
{
    m_sheets.emplace_back(std::move(name));
    return m_sheets.back();
}

// ---- 辅助函数 ----

std::string columnName(int col)
{
    if (col < 0 || col >= kMaxColumns)
        return std::string();
    std::string s;
    int n = col + 1;
    while (n > 0) {
        --n;
        s.insert(s.begin(), static_cast<char>('A' + n % 26));
        n /= 26;
    }
    return s;
}

std::string cellRef(int row, int col)
{
    if (row < 0 || row >= kMaxRows)
        return std::string();
    const std::string c = columnName(col);
    if (c.empty())
        return std::string();
    return c + std::to_string(row + 1);
}

bool checkUtf8(const std::string &s, size_t *utf16Units)
{
    size_t units = 0;
    const size_t n = s.size();
    size_t i = 0;
    while (i < n) {
        const unsigned char c = static_cast<unsigned char>(s[i]);
        uint32_t cp = 0;
        size_t len = 0;
        if (c < 0x80) {
            cp = c;
            len = 1;
        } else if (c >= 0xC2 && c <= 0xDF) {
            cp = c & 0x1Fu;
            len = 2;
        } else if (c >= 0xE0 && c <= 0xEF) {
            cp = c & 0x0Fu;
            len = 3;
        } else if (c >= 0xF0 && c <= 0xF4) {
            cp = c & 0x07u;
            len = 4;
        } else {
            return false;  // 续字节开头、C0/C1 超长编码前缀、F5 以上
        }
        if (i + len > n)
            return false;  // 截断
        for (size_t k = 1; k < len; ++k) {
            const unsigned char cc = static_cast<unsigned char>(s[i + k]);
            if ((cc & 0xC0u) != 0x80u)
                return false;
            cp = (cp << 6) | (cc & 0x3Fu);
        }
        if ((len == 3 && cp < 0x800) || (len == 4 && (cp < 0x10000 || cp > 0x10FFFF)))
            return false;  // 超长编码或超出 Unicode 范围
        if (cp >= 0xD800 && cp <= 0xDFFF)
            return false;  // 代理区
        units += (cp >= 0x10000) ? 2 : 1;
        i += len;
    }
    if (utf16Units)
        *utf16Units = units;
    return true;
}

bool validateSheetName(const std::string &name, std::string *err)
{
    size_t chars = 0;
    if (!checkUtf8(name, &chars)) {
        setErr(err, "表名不是合法的 UTF-8");
        return false;
    }
    if (name.empty()) {
        setErr(err, "表名不能为空");
        return false;
    }
    if (chars > kMaxSheetNameChars) {
        setErr(err, "表名 " + quoted(name) + " 超过 31 个字符");
        return false;
    }
    for (char c : name) {
        const unsigned char u = static_cast<unsigned char>(c);
        if (u < 0x20 || u == 0x7F) {
            setErr(err, "表名 " + quoted(name) + " 含控制字符");
            return false;
        }
        if (c == ':' || c == '\\' || c == '/' || c == '?' || c == '*' || c == '[' || c == ']') {
            setErr(err, "表名 " + quoted(name) + " 含不允许的字符（: \\ / ? * [ ]）");
            return false;
        }
    }
    if (name.front() == '\'' || name.back() == '\'') {
        setErr(err, "表名 " + quoted(name) + " 不能以单引号开头或结尾");
        return false;
    }
    if (foldAscii(name) == "history") {
        setErr(err, "表名 History 是 Excel 保留名");
        return false;
    }
    return true;
}

double excelSerialFromUnix(double unixSeconds)
{
    return unixSeconds / 86400.0 + 25569.0;
}

std::string escapeXmlText(const std::string &s)
{
    std::string out;
    out.reserve(s.size() + s.size() / 8);
    const size_t n = s.size();
    for (size_t i = 0; i < n; ++i) {
        const char c = s[i];
        const unsigned char u = static_cast<unsigned char>(c);
        switch (c) {
        case '&':
            out += "&amp;";
            continue;
        case '<':
            out += "&lt;";
            continue;
        case '>':
            out += "&gt;";
            continue;
        case '"':
            out += "&quot;";
            continue;
        default:
            break;
        }
        if (u < 0x20 && c != '\t' && c != '\n') {
            appendHex4(out, u);  // 包括 \r：XML 解析会把裸 \r 归一成 \n，写成 _x000D_ 才能保留
            continue;
        }
        if (c == '_' && i + 6 < n && s[i + 1] == 'x' && isHex(s[i + 2]) && isHex(s[i + 3]) && isHex(s[i + 4]) &&
            isHex(s[i + 5]) && s[i + 6] == '_') {
            out += "_x005F_";  // 原文里的 _xHHHH_：转义开头的下划线
            continue;
        }
        // U+FFFE、U+FFFF（UTF-8 为 EF BF BE / EF BF BF）不是合法的 XML 字符
        if (u == 0xEF && i + 2 < n && static_cast<unsigned char>(s[i + 1]) == 0xBF) {
            const unsigned char u3 = static_cast<unsigned char>(s[i + 2]);
            if (u3 == 0xBE || u3 == 0xBF) {
                appendHex4(out, u3 == 0xBE ? 0xFFFEu : 0xFFFFu);
                i += 2;
                continue;
            }
        }
        out.push_back(c);
    }
    return out;
}

std::string formatNumber(double v)
{
    char buf[64];
    const std::to_chars_result r = std::to_chars(buf, buf + sizeof(buf), v);
    if (r.ec != std::errc())
        return "0";
    return std::string(buf, r.ptr);
}

uint32_t crc32(const void *data, size_t size, uint32_t crc)
{
    const uint32_t *table = crcTable();
    const unsigned char *p = static_cast<const unsigned char *>(data);
    uint32_t c = crc ^ 0xFFFFFFFFu;
    for (size_t i = 0; i < size; ++i)
        c = table[(c ^ p[i]) & 0xFFu] ^ (c >> 8);
    return c ^ 0xFFFFFFFFu;
}

bool writeZip(const std::vector<ZipEntry> &entries, std::string *out, std::string *err)
{
    constexpr uint64_t kMax32 = 0xFFFFFFFFull;
    if (entries.size() > 0xFFFFu) {
        setErr(err, "ZIP 条目超过 65535 个（不支持 ZIP64）");
        return false;
    }
    for (size_t i = 0; i < entries.size(); ++i) {
        const std::string &name = entries[i].name;
        if (name.empty() || name.size() > 0xFFFFu) {
            setErr(err, "ZIP 条目名为空或过长");
            return false;
        }
        for (char c : name) {
            const unsigned char u = static_cast<unsigned char>(c);
            if (u < 0x20 || u >= 0x7F || c == '\\') {
                setErr(err, "ZIP 条目名 " + quoted(name) + " 含非 ASCII 字符或反斜杠");
                return false;
            }
        }
        for (size_t k = 0; k < i; ++k) {
            if (entries[k].name == name) {
                setErr(err, "ZIP 条目名 " + quoted(name) + " 重复");
                return false;
            }
        }
    }

    // 固定时间戳（1980-01-01 00:00，DOS 格式），同样的内容生成同样的文件
    constexpr uint32_t kDosTime = 0;
    constexpr uint32_t kDosDate = (0u << 9) | (1u << 5) | 1u;

    std::string zip;
    std::string central;
    uint64_t total = 0;
    for (const ZipEntry &e : entries)
        total += 30 + e.name.size() + e.data.size() + 46 + e.name.size();
    if (total + 22 > kMax32) {
        setErr(err, "文件超过 4 GiB（不支持 ZIP64），请拆分导出");
        return false;
    }
    zip.reserve(static_cast<size_t>(total + 22));

    for (const ZipEntry &e : entries) {
        const uint32_t offset = static_cast<uint32_t>(zip.size());
        const uint32_t crc = crc32(e.data.data(), e.data.size());
        const uint32_t size = static_cast<uint32_t>(e.data.size());
        const uint32_t nameLen = static_cast<uint32_t>(e.name.size());

        putU32(zip, 0x04034B50u);  // 本地文件头
        putU16(zip, 10);           // 解压所需版本 1.0（存储方式）
        putU16(zip, 0);            // 通用标志
        putU16(zip, 0);            // 压缩方式：存储
        putU16(zip, kDosTime);
        putU16(zip, kDosDate);
        putU32(zip, crc);
        putU32(zip, size);
        putU32(zip, size);
        putU16(zip, nameLen);
        putU16(zip, 0);  // 扩展字段长度
        zip += e.name;
        zip += e.data;

        putU32(central, 0x02014B50u);  // 中央目录项
        putU16(central, 20);           // 创建版本 2.0，主机 MS-DOS
        putU16(central, 10);
        putU16(central, 0);
        putU16(central, 0);
        putU16(central, kDosTime);
        putU16(central, kDosDate);
        putU32(central, crc);
        putU32(central, size);
        putU32(central, size);
        putU16(central, nameLen);
        putU16(central, 0);  // 扩展字段
        putU16(central, 0);  // 注释
        putU16(central, 0);  // 起始磁盘
        putU16(central, 0);  // 内部属性
        putU32(central, 0);  // 外部属性
        putU32(central, offset);
        central += e.name;
    }

    const uint32_t cdOffset = static_cast<uint32_t>(zip.size());
    const uint32_t cdSize = static_cast<uint32_t>(central.size());
    zip += central;
    putU32(zip, 0x06054B50u);  // 中央目录结束记录
    putU16(zip, 0);
    putU16(zip, 0);
    putU16(zip, static_cast<uint32_t>(entries.size()));
    putU16(zip, static_cast<uint32_t>(entries.size()));
    putU32(zip, cdSize);
    putU32(zip, cdOffset);
    putU16(zip, 0);

    if (out)
        *out = std::move(zip);
    return true;
}

// ---- 工作簿 ----

namespace {

struct SharedStrings {
    std::unordered_map<std::string, size_t> index;
    std::vector<const std::string *> list;
    size_t refs = 0;

    size_t add(const std::string &s)
    {
        ++refs;
        auto it = index.find(s);
        if (it != index.end())
            return it->second;
        const size_t id = list.size();
        auto ins = index.emplace(s, id);
        list.push_back(&ins.first->first);
        return id;
    }
};

// 工作表 XML 开头：命名空间、数据范围（行列数已在调用前校验）、视图开始标签（不含结束）
std::string sheetXmlHead(const std::vector<Row> &rows, bool selected)
{
    size_t lastRow = 0;
    size_t lastCol = 0;
    for (size_t r = 0; r < rows.size(); ++r) {
        if (!rows[r].empty()) {
            lastRow = r + 1;
            lastCol = std::max(lastCol, rows[r].size());
        }
    }

    std::string x = kXmlDecl;
    x += "<worksheet xmlns=\"";
    x += kNsMain;
    x += "\" xmlns:r=\"";
    x += kNsRel;
    x += "\">";
    if (lastRow > 0)
        x += "<dimension ref=\"A1:" + cellRef(static_cast<int>(lastRow - 1), static_cast<int>(lastCol - 1)) + "\"/>";
    else
        x += "<dimension ref=\"A1\"/>";
    x += "<sheetViews><sheetView";
    if (selected)
        x += " tabSelected=\"1\"";
    x += " workbookViewId=\"0\">";
    return x;
}

} // namespace

bool Workbook::serialize(std::string *out, std::string *err) const
{
    if (m_sheets.empty()) {
        setErr(err, "工作簿至少要有一个工作表");
        return false;
    }

    // 表名
    std::vector<std::string> folded;
    for (size_t i = 0; i < m_sheets.size(); ++i) {
        std::string e;
        if (!validateSheetName(m_sheets[i].name(), &e)) {
            setErr(err, "第 " + std::to_string(i + 1) + " 个工作表：" + e);
            return false;
        }
        const std::string f = foldAscii(m_sheets[i].name());
        if (std::find(folded.begin(), folded.end(), f) != folded.end()) {
            setErr(err, "表名 " + quoted(m_sheets[i].name()) + " 重复（不区分大小写）");
            return false;
        }
        folded.push_back(f);
    }

    SharedStrings sst;
    std::vector<ZipEntry> sheetEntries;
    sheetEntries.reserve(m_sheets.size());

    for (size_t si = 0; si < m_sheets.size(); ++si) {
        const Sheet &sh = m_sheets[si];
        const std::string label = sheetLabel(sh, si);
        const std::vector<Row> &rows = sh.rows();

        if (rows.size() > static_cast<size_t>(kMaxRows)) {
            setErr(err, label + "：行数 " + std::to_string(rows.size()) + " 超过 Excel 上限 " +
                            std::to_string(kMaxRows));
            return false;
        }
        if (sh.m_frozenRows < 0 || sh.m_frozenRows >= kMaxRows) {
            setErr(err, label + "：冻结行数 " + std::to_string(sh.m_frozenRows) + " 超出范围");
            return false;
        }
        std::vector<std::pair<int, double>> widths;
        for (const Sheet::ColWidth &w : sh.m_widths) {
            if (w.col < 0 || w.col >= kMaxColumns) {
                setErr(err, label + "：列宽的列号 " + std::to_string(w.col) + " 超出范围");
                return false;
            }
            if (!(w.width > 0.0 && w.width <= 255.0)) {
                setErr(err, label + "：第 " + columnName(w.col) + " 列宽度 " + formatNumber(w.width) +
                                " 超出范围（0～255 个字符）");
                return false;
            }
            widths.emplace_back(w.col, w.width);
        }
        std::sort(widths.begin(), widths.end());

        for (size_t r = 0; r < rows.size(); ++r) {
            if (rows[r].size() > static_cast<size_t>(kMaxColumns)) {
                setErr(err, label + "，第 " + std::to_string(r + 1) + " 行：列数 " + std::to_string(rows[r].size()) +
                                " 超过 Excel 上限 " + std::to_string(kMaxColumns));
                return false;
            }
        }

        std::string x = sheetXmlHead(rows, si == 0);
        if (sh.m_frozenRows > 0) {
            const std::string top = "A" + std::to_string(sh.m_frozenRows + 1);
            x += "<pane ySplit=\"" + std::to_string(sh.m_frozenRows) + "\" topLeftCell=\"" + top +
                 "\" activePane=\"bottomLeft\" state=\"frozen\"/>"
                 "<selection pane=\"bottomLeft\" activeCell=\"" + top + "\" sqref=\"" + top + "\"/>";
        }
        x += "</sheetView></sheetViews>";
        x += "<sheetFormatPr defaultRowHeight=\"15\"/>";
        if (!widths.empty()) {
            x += "<cols>";
            for (const auto &w : widths) {
                const std::string c = std::to_string(w.first + 1);
                x += "<col min=\"" + c + "\" max=\"" + c + "\" width=\"" + formatNumber(w.second) +
                     "\" customWidth=\"1\"/>";
            }
            x += "</cols>";
        }

        x += "<sheetData>";
        for (size_t r = 0; r < rows.size(); ++r) {
            const Row &row = rows[r];
            std::string cells;
            for (size_t c = 0; c < row.size(); ++c) {
                const Cell &cell = row[c];
                const unsigned style = static_cast<unsigned>(cell.style);
                if (style > static_cast<unsigned>(Style::DateTime)) {
                    setErr(err, label + "，单元格 " + cellRef(static_cast<int>(r), static_cast<int>(c)) +
                                    "：样式编号无效");
                    return false;
                }
                const bool numeric = cell.kind == Cell::Kind::Number && std::isfinite(cell.number);
                const bool isEmpty = cell.kind == Cell::Kind::Empty ||
                                     (cell.kind == Cell::Kind::Number && !numeric);
                if (isEmpty && style == 0)
                    continue;
                const std::string ref = cellRef(static_cast<int>(r), static_cast<int>(c));
                cells += "<c r=\"" + ref + "\"";
                if (style != 0)
                    cells += " s=\"" + std::to_string(style) + "\"";
                if (isEmpty) {
                    cells += "/>";
                } else if (numeric) {
                    cells += "><v>" + formatNumber(cell.number) + "</v></c>";
                } else if (cell.kind == Cell::Kind::Bool) {
                    cells += std::string(" t=\"b\"><v>") + (cell.number != 0.0 ? "1" : "0") + "</v></c>";
                } else {
                    size_t units = 0;
                    if (!checkUtf8(cell.text, &units)) {
                        setErr(err, label + "，单元格 " + ref + "：文本不是合法的 UTF-8");
                        return false;
                    }
                    if (units > kMaxCellTextChars) {
                        setErr(err, label + "，单元格 " + ref + "：文本 " + std::to_string(units) +
                                        " 个字符，超过 Excel 上限 " + std::to_string(kMaxCellTextChars));
                        return false;
                    }
                    cells += " t=\"s\"><v>" + std::to_string(sst.add(cell.text)) + "</v></c>";
                }
            }
            if (!cells.empty()) {
                x += "<row r=\"" + std::to_string(r + 1) + "\">";
                x += cells;
                x += "</row>";
            }
        }
        x += "</sheetData>";
        x += "<pageMargins left=\"0.7\" right=\"0.7\" top=\"0.75\" bottom=\"0.75\" header=\"0.3\" footer=\"0.3\"/>";
        x += "</worksheet>";
        sheetEntries.push_back({"xl/worksheets/sheet" + std::to_string(si + 1) + ".xml", std::move(x)});
    }

    const size_t n = m_sheets.size();

    std::string ct = kXmlDecl;
    ct += "<Types xmlns=\"http://schemas.openxmlformats.org/package/2006/content-types\">"
          "<Default Extension=\"rels\" ContentType=\"application/vnd.openxmlformats-package.relationships+xml\"/>"
          "<Default Extension=\"xml\" ContentType=\"application/xml\"/>"
          "<Override PartName=\"/xl/workbook.xml\" ContentType=\"";
    ct += kCtWorkbook;
    ct += "\"/>";
    for (size_t i = 0; i < n; ++i) {
        ct += "<Override PartName=\"/xl/worksheets/sheet" + std::to_string(i + 1) + ".xml\" ContentType=\"";
        ct += kCtWorksheet;
        ct += "\"/>";
    }
    ct += "<Override PartName=\"/xl/styles.xml\" ContentType=\"";
    ct += kCtStyles;
    ct += "\"/><Override PartName=\"/xl/sharedStrings.xml\" ContentType=\"";
    ct += kCtSst;
    ct += "\"/></Types>";

    std::string rootRels = kXmlDecl;
    rootRels += "<Relationships xmlns=\"";
    rootRels += kNsPkgRel;
    rootRels += "\"><Relationship Id=\"rId1\" Type=\"";
    rootRels += kRelOfficeDoc;
    rootRels += "\" Target=\"xl/workbook.xml\"/></Relationships>";

    std::string wb = kXmlDecl;
    wb += "<workbook xmlns=\"";
    wb += kNsMain;
    wb += "\" xmlns:r=\"";
    wb += kNsRel;
    wb += "\"><bookViews><workbookView/></bookViews><sheets>";
    for (size_t i = 0; i < n; ++i) {
        const std::string id = std::to_string(i + 1);
        wb += "<sheet name=\"" + escapeXmlText(m_sheets[i].name()) + "\" sheetId=\"" + id + "\" r:id=\"rId" + id +
              "\"/>";
    }
    wb += "</sheets></workbook>";

    std::string wbRels = kXmlDecl;
    wbRels += "<Relationships xmlns=\"";
    wbRels += kNsPkgRel;
    wbRels += "\">";
    for (size_t i = 0; i < n; ++i) {
        const std::string id = std::to_string(i + 1);
        wbRels += "<Relationship Id=\"rId" + id + "\" Type=\"";
        wbRels += kRelWorksheet;
        wbRels += "\" Target=\"worksheets/sheet" + id + ".xml\"/>";
    }
    wbRels += "<Relationship Id=\"rId" + std::to_string(n + 1) + "\" Type=\"";
    wbRels += kRelStyles;
    wbRels += "\" Target=\"styles.xml\"/>";
    wbRels += "<Relationship Id=\"rId" + std::to_string(n + 2) + "\" Type=\"";
    wbRels += kRelSst;
    wbRels += "\" Target=\"sharedStrings.xml\"/></Relationships>";

    std::string ss = kXmlDecl;
    ss += "<sst xmlns=\"";
    ss += kNsMain;
    ss += "\" count=\"" + std::to_string(sst.refs) + "\" uniqueCount=\"" + std::to_string(sst.list.size()) + "\">";
    for (const std::string *s : sst.list) {
        const bool preserve = !s->empty() && (isWhitespace(s->front()) || isWhitespace(s->back()) ||
                                              s->find('\n') != std::string::npos);
        ss += preserve ? "<si><t xml:space=\"preserve\">" : "<si><t>";
        ss += escapeXmlText(*s);
        ss += "</t></si>";
    }
    ss += "</sst>";

    std::vector<ZipEntry> entries;
    entries.reserve(n + 6);
    entries.push_back({"[Content_Types].xml", std::move(ct)});
    entries.push_back({"_rels/.rels", std::move(rootRels)});
    entries.push_back({"xl/workbook.xml", std::move(wb)});
    entries.push_back({"xl/_rels/workbook.xml.rels", std::move(wbRels)});
    entries.push_back({"xl/styles.xml", stylesXml()});
    entries.push_back({"xl/sharedStrings.xml", std::move(ss)});
    for (ZipEntry &e : sheetEntries)
        entries.push_back(std::move(e));

    return writeZip(entries, out, err);
}

bool Workbook::save(const std::string &utf8Path, std::string *err) const
{
    std::string bytes;
    std::string e;
    if (!serialize(&bytes, &e)) {
        setErr(err, e + "（未保存，原文件保持不变）");
        return false;
    }
#if defined(__cpp_char8_t)
    const std::filesystem::path p(reinterpret_cast<const char8_t *>(utf8Path.c_str()));
#else
    const std::filesystem::path p = std::filesystem::u8path(utf8Path);
#endif
    std::ofstream f(p, std::ios::binary | std::ios::trunc);
    if (!f) {
        setErr(err, "无法打开文件写入：" + utf8Path);
        return false;
    }
    f.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
    f.close();
    if (!f) {
        setErr(err, "写入文件失败：" + utf8Path);
        return false;
    }
    return true;
}

} // namespace xlsx
} // namespace crds
