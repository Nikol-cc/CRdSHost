// Excel（.xlsx）写入器（规格书 3.11-3，方案 004 第 5 节）
// 按 ECMA-376（Office Open XML）自写，不引入第三方库；纯 C++17，不依赖 Qt。
// 输出为 ZIP 容器（存储方式，不压缩）+ SpreadsheetML。格式约定和限制见 docs/xlsx.md。
#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <utility>
#include <vector>

namespace crds {
namespace xlsx {

// Excel 工作表上限（ECMA-376 / Excel 2007 起）
constexpr int kMaxRows = 1048576;
constexpr int kMaxColumns = 16384;
constexpr size_t kMaxSheetNameChars = 31;
constexpr size_t kMaxCellTextChars = 32767;  // 单元格文本上限（按 UTF-16 码元计）

// 单元格样式（对应 styles.xml 里固定的几种格式）
enum class Style : uint8_t {
    Default = 0,   // 常规
    Header = 1,    // 加粗（表头）
    DateTime = 2,  // yyyy-mm-dd hh:mm:ss.000（数值为 Excel 序列日期）
};

struct Cell {
    enum class Kind : uint8_t { Empty, Number, Text, Bool };

    Kind kind = Kind::Empty;
    Style style = Style::Default;
    double number = 0.0;  // Number：数值；Bool：0 / 1
    std::string text;     // Text：UTF-8

    static Cell empty(Style s = Style::Default);
    // 非有限数（NaN、±Inf）在 Excel 里没有对应的数值，写成空单元格（docs/xlsx.md 第 3 节）
    static Cell num(double v, Style s = Style::Default);
    static Cell str(std::string v, Style s = Style::Default);
    static Cell boolean(bool v, Style s = Style::Default);
    // Unix 时间（秒，UTC）→ 带日期时间格式的单元格
    static Cell dateTime(double unixSeconds);
};

using Row = std::vector<Cell>;

class Sheet {
public:
    explicit Sheet(std::string name) : m_name(std::move(name)) {}

    const std::string &name() const { return m_name; }

    // 追加一行（行号从 1 开始依次递增）
    void addRow(Row row) { m_rows.push_back(std::move(row)); }
    // 便捷接口：一行表头（加粗）
    void addHeader(const std::vector<std::string> &titles);
    // 便捷接口：一行数值
    void addNumbers(const std::vector<double> &values);

    // 列宽（字符数，0 起的列号）；不设置时用 Excel 默认宽度
    void setColumnWidth(int col, double width);
    // 冻结前 n 行（通常 n = 1 冻结表头）；0 表示不冻结
    void setFrozenRows(int n) { m_frozenRows = n; }

    const std::vector<Row> &rows() const { return m_rows; }
    size_t rowCount() const { return m_rows.size(); }

private:
    friend class Workbook;
    struct ColWidth {
        int col;
        double width;
    };

    std::string m_name;
    std::vector<Row> m_rows;
    std::vector<ColWidth> m_widths;
    int m_frozenRows = 0;
};

class Workbook {
public:
    // 添加工作表；返回的引用在下一次 addSheet 之前有效
    Sheet &addSheet(std::string name);
    size_t sheetCount() const { return m_sheets.size(); }
    const Sheet &sheet(size_t i) const { return m_sheets[i]; }

    // 校验（表名、行列数、文本）后生成完整的 .xlsx 字节。失败返回 false 并写 err，out 不可用
    bool serialize(std::string *out, std::string *err) const;

    // 写文件（UTF-8 路径，Windows 中文路径可用）。先在内存里完整生成并校验，
    // 失败时不打开目标文件，已有文件保持不变；超过 4 GiB（不支持 ZIP64）返回错误
    bool save(const std::string &utf8Path, std::string *err) const;

private:
    std::vector<Sheet> m_sheets;
};

// ---- 辅助函数（公开以便测试）----

// 0 起的列号 → 列字母（0 → "A"，25 → "Z"，26 → "AA"，16383 → "XFD"）；越界返回空串
std::string columnName(int col);
// 单元格引用，0 起的行列号 → "A1" 形式；越界返回空串
std::string cellRef(int row, int col);

// 表名校验：1～31 个字符，不含 : \ / ? * [ ]，不以单引号开头或结尾，是合法 UTF-8，
// 不是保留名 History。失败返回 false 并写 err
bool validateSheetName(const std::string &name, std::string *err);

// Unix 时间（秒，UTC）→ Excel 序列日期（1900 日期系统，1970-01-01 = 25569）
double excelSerialFromUnix(double unixSeconds);

// XML 文本转义：& < > " 转成实体；XML 1.0 不允许的控制字符写成 OOXML 的 _xHHHH_；
// 原文里本身形如 _xHHHH_ 的片段把下划线写成 _x005F_，读回时不会被误解码
std::string escapeXmlText(const std::string &s);

// UTF-8 校验；ok 时 utf16Units 为按 UTF-16 码元计的长度（Excel 的字符计数方式）
bool checkUtf8(const std::string &s, size_t *utf16Units);

// 数值 → 最短往返表示的十进制文本（与区域设置无关）
std::string formatNumber(double v);

// CRC-32（ZIP / IEEE 802.3 多项式 0xEDB88320）
uint32_t crc32(const void *data, size_t size, uint32_t crc = 0);

// ZIP（存储方式）打包：按给定顺序写入条目。条目名必须是 ASCII
struct ZipEntry {
    std::string name;
    std::string data;
};
bool writeZip(const std::vector<ZipEntry> &entries, std::string *out, std::string *err);

} // namespace xlsx
} // namespace crds
