// Excel（.xlsx）写入测试（S2.8a）：列名、CRC-32、XML 转义、UTF-8、表名规则、ZIP 结构（独立解析器核对）、
// 工作表内容、共享字符串去重、各种上限与错误信息、中文路径保存、失败时原文件不变、输出可重复
#include "engine/Xlsx.h"

#include <clocale>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <limits>
#include <map>
#include <string>
#include <system_error>
#include <vector>

using namespace crds::xlsx;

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

std::filesystem::path u8(const std::string &s)
{
    return std::filesystem::u8path(s);
}

std::string readAll(const std::filesystem::path &path)
{
    std::ifstream in(path, std::ios::binary);
    return std::string(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
}

void writeAll(const std::filesystem::path &path, const std::string &bytes)
{
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    out.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
}

// ---- 与被测代码独立的 ZIP 读取（只支持存储方式）----
uint32_t rd16(const std::string &b, size_t p)
{
    return static_cast<uint32_t>(static_cast<unsigned char>(b[p])) |
           (static_cast<uint32_t>(static_cast<unsigned char>(b[p + 1])) << 8);
}
uint32_t rd32(const std::string &b, size_t p)
{
    return rd16(b, p) | (rd16(b, p + 2) << 16);
}

// 逐位计算的 CRC-32（不查表），与被测实现独立
uint32_t bitCrc(const std::string &s)
{
    uint32_t c = 0xFFFFFFFFu;
    for (char ch : s) {
        c ^= static_cast<unsigned char>(ch);
        for (int k = 0; k < 8; ++k)
            c = (c >> 1) ^ (0xEDB88320u & (0u - (c & 1u)));
    }
    return ~c;
}

struct Unzipped {
    bool ok = false;
    std::string why;
    std::vector<std::string> order;
    std::map<std::string, std::string> files;
};

Unzipped unzip(const std::string &z)
{
    Unzipped u;
    if (z.size() < 22) {
        u.why = "太短";
        return u;
    }
    const size_t eocd = z.size() - 22;
    if (rd32(z, eocd) != 0x06054B50u) {
        u.why = "没有中央目录结束记录";
        return u;
    }
    const uint32_t count = rd16(z, eocd + 10);
    const uint32_t cdSize = rd32(z, eocd + 12);
    const uint32_t cdOff = rd32(z, eocd + 16);
    if (rd16(z, eocd + 8) != count || static_cast<size_t>(cdOff) + cdSize != eocd) {
        u.why = "中央目录位置不对";
        return u;
    }
    size_t p = cdOff;
    for (uint32_t i = 0; i < count; ++i) {
        if (p + 46 > eocd || rd32(z, p) != 0x02014B50u) {
            u.why = "中央目录项损坏";
            return u;
        }
        const uint32_t method = rd16(z, p + 10);
        const uint32_t crc = rd32(z, p + 16);
        const uint32_t csize = rd32(z, p + 20);
        const uint32_t usize = rd32(z, p + 24);
        const uint32_t nlen = rd16(z, p + 28);
        const uint32_t xlen = rd16(z, p + 30);
        const uint32_t clen = rd16(z, p + 32);
        const uint32_t loff = rd32(z, p + 42);
        const std::string name = z.substr(p + 46, nlen);
        p += 46 + nlen + xlen + clen;
        if (method != 0 || csize != usize) {
            u.why = "不是存储方式";
            return u;
        }
        if (static_cast<size_t>(loff) + 30 > z.size() || rd32(z, loff) != 0x04034B50u) {
            u.why = "本地文件头损坏";
            return u;
        }
        const uint32_t lnlen = rd16(z, loff + 26);
        const uint32_t lxlen = rd16(z, loff + 28);
        if (z.substr(loff + 30, lnlen) != name || rd32(z, loff + 14) != crc || rd32(z, loff + 18) != csize) {
            u.why = "本地文件头与中央目录不一致：" + name;
            return u;
        }
        const size_t dataOff = static_cast<size_t>(loff) + 30 + lnlen + lxlen;
        if (dataOff + csize > cdOff) {
            u.why = "数据越界";
            return u;
        }
        const std::string data = z.substr(dataOff, csize);
        if (bitCrc(data) != crc) {
            u.why = "CRC 不符：" + name;
            return u;
        }
        u.order.push_back(name);
        u.files[name] = data;
    }
    u.ok = true;
    return u;
}

std::string part(const Unzipped &u, const std::string &name)
{
    const auto it = u.files.find(name);
    return it == u.files.end() ? std::string() : it->second;
}

// ---- 用例 ----

void testColumns()
{
    std::printf("列名与单元格引用\n");
    check(columnName(0) == "A", "0 → A");
    check(columnName(25) == "Z", "25 → Z");
    check(columnName(26) == "AA", "26 → AA");
    check(columnName(51) == "AZ", "51 → AZ");
    check(columnName(52) == "BA", "52 → BA");
    check(columnName(701) == "ZZ", "701 → ZZ");
    check(columnName(702) == "AAA", "702 → AAA");
    check(columnName(16383) == "XFD", "16383 → XFD");
    check(columnName(16384).empty() && columnName(-1).empty(), "列越界返回空");
    check(cellRef(0, 0) == "A1" && cellRef(2, 1) == "B3", "A1 / B3");
    check(cellRef(1048575, 16383) == "XFD1048576", "右下角 XFD1048576");
    check(cellRef(1048576, 0).empty() && cellRef(-1, 0).empty(), "行越界返回空");
}

void testCrcAndNumbers()
{
    std::printf("CRC-32 与数值格式\n");
    check(crc32("123456789", 9) == 0xCBF43926u, "标准校验值 0xCBF43926");
    check(crc32("", 0) == 0u, "空数据 CRC 为 0");
    const std::string s = "分段计算 CRC 与一次计算一致";
    const uint32_t part = crc32(s.data(), 5);
    check(crc32(s.data() + 5, s.size() - 5, part) == crc32(s.data(), s.size()), "分段计算一致");
    check(crc32(s.data(), s.size()) == bitCrc(s), "查表与逐位一致");

    check(formatNumber(0.1) == "0.1", "0.1");
    check(formatNumber(42.0) == "42", "42");
    check(formatNumber(-2.5e-7) == "-2.5e-07", "-2.5e-07");
    const double vals[] = {1.0 / 3.0, 1e300, -1e-300, 123456789.123456789, 5e-324, 1.7976931348623157e308};
    bool round = true;
    for (double v : vals)
        round = round && std::strtod(formatNumber(v).c_str(), nullptr) == v;
    check(round, "最短表示能精确读回");

    // 区域设置不影响小数点
    const char *locales[] = {"de_DE.UTF-8", "de_DE.utf8", "de_DE", "German_Germany.1252"};
    const char *used = nullptr;
    for (const char *l : locales) {
        if (std::setlocale(LC_ALL, l)) {
            used = l;
            break;
        }
    }
    if (used) {
        check(formatNumber(0.5) == "0.5", "德语区域设置下仍用小数点");
        std::setlocale(LC_ALL, "C");
    } else {
        std::printf("  （本机没有德语区域设置，跳过区域设置检查）\n");
    }

    check(excelSerialFromUnix(0.0) == 25569.0, "1970-01-01 = 25569");
    check(excelSerialFromUnix(1796169600.0) == 46358.0, "2026-12-02 = 46358");
    check(std::fabs(excelSerialFromUnix(1796169600.0 + 43200.0) - 46358.5) < 1e-9, "中午 = .5");
}

void testEscapeAndUtf8()
{
    std::printf("XML 转义与 UTF-8\n");
    check(escapeXmlText("a&b<c>\"d'") == "a&amp;b&lt;c&gt;&quot;d'", "实体转义");
    check(escapeXmlText("x\ty\nz") == "x\ty\nz", "制表符和换行保留");
    check(escapeXmlText("a\rb") == "a_x000D_b", "回车写成 _x000D_");
    check(escapeXmlText(std::string("\x01\x1F", 2)) == "_x0001__x001F_", "控制字符写成 _xHHHH_");
    check(escapeXmlText(std::string("a\0b", 3)) == "a_x0000_b", "NUL 写成 _x0000_");
    check(escapeXmlText("_x0041_") == "_x005F_x0041_", "原文 _xHHHH_ 的下划线被转义");
    check(escapeXmlText("_x00_ _x12G4_ _x1234") == "_x00_ _x12G4_ _x1234", "不完整的 _x 片段不动");
    check(escapeXmlText("\xEF\xBF\xBF\xEF\xBF\xBE") == "_xFFFF__xFFFE_", "U+FFFF / U+FFFE 转义");
    check(escapeXmlText("中文 µs") == "中文 µs", "普通多字节字符原样输出");

    size_t units = 0;
    check(checkUtf8("中文abc", &units) && units == 5, "中文按 1 个码元计");
    check(checkUtf8("\xF0\x9F\x98\x80", &units) && units == 2, "表情符号按 2 个码元计");
    check(!checkUtf8("\xC0\x80", nullptr), "超长编码 C0 80 拒绝");
    check(!checkUtf8("\xE0\x80\x80", nullptr), "超长编码 E0 80 80 拒绝");
    check(!checkUtf8("\xED\xA0\x80", nullptr), "代理区拒绝");
    check(!checkUtf8("\xE4\xB8", nullptr), "截断拒绝");
    check(!checkUtf8("\xF5\x80\x80\x80", nullptr), "F5 以上拒绝");
    check(!checkUtf8("\x80", nullptr), "孤立续字节拒绝");
    check(!checkUtf8("\xF4\x90\x80\x80", nullptr), "超出 U+10FFFF 拒绝");
}

void testSheetNames()
{
    std::printf("表名规则\n");
    std::string e;
    check(validateSheetName("数据", &e), "中文表名");
    check(validateSheetName("Results 1", &e), "带空格");
    check(validateSheetName(std::string(31, 'a'), &e), "31 个字符");
    std::string cn31;
    for (int i = 0; i < 31; ++i)
        cn31 += "表";
    check(validateSheetName(cn31, &e), "31 个汉字（按字符数，不按字节数）");
    check(!validateSheetName(std::string(32, 'a'), &e) && contains(e, "31"), "32 个字符拒绝");
    check(!validateSheetName("", &e) && contains(e, "为空"), "空名拒绝");
    const char *bad[] = {"a/b", "a\\b", "a:b", "a?b", "a*b", "[x]"};
    bool allBad = true;
    for (const char *b : bad)
        allBad = allBad && !validateSheetName(b, &e) && contains(e, "不允许的字符");
    check(allBad, ": \\ / ? * [ ] 拒绝");
    check(!validateSheetName("'a", &e) && !validateSheetName("a'", &e) && contains(e, "单引号"), "单引号开头/结尾拒绝");
    check(validateSheetName("a'b", &e), "中间的单引号允许");
    check(!validateSheetName("history", &e) && contains(e, "保留名"), "保留名 History（不区分大小写）");
    check(!validateSheetName("a\tb", &e) && contains(e, "控制字符"), "控制字符拒绝");
    check(!validateSheetName("\xC0\x80", &e) && contains(e, "UTF-8"), "非法 UTF-8 拒绝");
}

void testZip()
{
    std::printf("ZIP 打包\n");
    std::string z;
    std::string e;
    const std::vector<ZipEntry> entries = {{"a.txt", "hello"}, {"dir/b.xml", "<x/>"}, {"empty", ""}};
    check(writeZip(entries, &z, &e), "打包成功");
    const Unzipped u = unzip(z);
    check(u.ok, ("独立解析器读回：" + u.why).c_str());
    check(u.order == std::vector<std::string>({"a.txt", "dir/b.xml", "empty"}), "条目顺序");
    check(u.files.count("a.txt") && u.files.at("a.txt") == "hello", "内容一致");
    check(u.files.count("empty") && u.files.at("empty").empty(), "空条目");

    // 手工核对第一个本地文件头的固定字段
    check(rd32(z, 0) == 0x04034B50u && rd16(z, 4) == 10 && rd16(z, 8) == 0, "本地头：签名、版本、存储方式");
    check(rd16(z, 12) == 0x21, "DOS 日期固定为 1980-01-01");
    check(rd32(z, 14) == 0x3610A686u, "\"hello\" 的 CRC = 0x3610A686");

    check(!writeZip({{"a", "1"}, {"a", "2"}}, &z, &e) && contains(e, "重复"), "条目名重复拒绝");
    check(!writeZip({{"中文.xml", "1"}}, &z, &e) && contains(e, "ASCII"), "非 ASCII 条目名拒绝");
    check(!writeZip({{"a\\b", "1"}}, &z, &e), "反斜杠条目名拒绝");
    check(!writeZip({{"", "1"}}, &z, &e), "空条目名拒绝");
}

Workbook sampleWorkbook()
{
    Workbook wb;
    Sheet &s = wb.addSheet("浓度");
    s.addHeader({"时间", "τ (µs)", "浓度 (ppm)", "有效"});
    s.setFrozenRows(1);
    s.setColumnWidth(0, 22.5);
    s.setColumnWidth(2, 12);
    s.addRow({Cell::dateTime(1796169600.0), Cell::num(31.25), Cell::num(1.5), Cell::boolean(true)});
    s.addRow({Cell::dateTime(1796169601.5), Cell::num(std::numeric_limits<double>::quiet_NaN()), Cell::num(-0.25),
              Cell::boolean(false)});
    s.addRow({});  // 空行
    s.addRow({Cell::str("备注 <A&B>"), Cell::empty(), Cell::str("浓度 (ppm)"), Cell::str("  首尾空格 ")});
    Sheet &m = wb.addSheet("元数据");
    m.addRow({Cell::str("腔长 (m)"), Cell::num(0.5)});
    m.addRow({Cell::str("多行\n文本"), Cell::num(std::numeric_limits<double>::infinity())});
    return wb;
}

void testWorkbook()
{
    std::printf("工作簿内容\n");
    const Workbook wb = sampleWorkbook();
    std::string bytes;
    std::string e;
    check(wb.serialize(&bytes, &e), ("生成成功：" + e).c_str());
    const Unzipped u = unzip(bytes);
    check(u.ok, ("ZIP 结构正确：" + u.why).c_str());
    const std::vector<std::string> expect = {"[Content_Types].xml", "_rels/.rels", "xl/workbook.xml",
                                             "xl/_rels/workbook.xml.rels", "xl/styles.xml", "xl/sharedStrings.xml",
                                             "xl/worksheets/sheet1.xml", "xl/worksheets/sheet2.xml"};
    check(u.order == expect, "包内条目与顺序");
    if (!u.ok)
        return;

    const std::string &ct = u.files.at("[Content_Types].xml");
    check(contains(ct, "<Override PartName=\"/xl/worksheets/sheet2.xml\""), "内容类型含第 2 张表");
    check(contains(u.files.at("_rels/.rels"), "Target=\"xl/workbook.xml\""), "根关系指向 workbook");

    const std::string &wbx = u.files.at("xl/workbook.xml");
    check(contains(wbx, "<sheet name=\"浓度\" sheetId=\"1\" r:id=\"rId1\"/>"), "工作表 1 名称与关系");
    check(contains(wbx, "<sheet name=\"元数据\" sheetId=\"2\" r:id=\"rId2\"/>"), "工作表 2 名称与关系");
    const std::string &rels = u.files.at("xl/_rels/workbook.xml.rels");
    check(contains(rels, "Id=\"rId3\"") && contains(rels, "Target=\"styles.xml\""), "样式关系 rId3");
    check(contains(rels, "Id=\"rId4\"") && contains(rels, "Target=\"sharedStrings.xml\""), "共享字符串关系 rId4");
    check(contains(u.files.at("xl/styles.xml"), "formatCode=\"yyyy-mm-dd hh:mm:ss.000\""), "日期时间格式");

    const std::string &sst = u.files.at("xl/sharedStrings.xml");
    // 文本：时间 τ (µs) 浓度 (ppm) 有效 备注 <A&B> 浓度 (ppm)(重复) 首尾空格 | 腔长 (m) 多行\n文本
    check(contains(sst, "count=\"9\" uniqueCount=\"8\""), "共享字符串计数与去重");
    check(contains(sst, "<si><t>浓度 (ppm)</t></si>"), "共享字符串内容");
    check(contains(sst, "<si><t>备注 &lt;A&amp;B&gt;</t></si>"), "共享字符串转义");
    check(contains(sst, "<si><t xml:space=\"preserve\">  首尾空格 </t></si>"), "首尾空格保留");
    check(contains(sst, "<si><t xml:space=\"preserve\">多行\n文本</t></si>"), "换行保留");

    const std::string &s1 = u.files.at("xl/worksheets/sheet1.xml");
    check(contains(s1, "<dimension ref=\"A1:D5\"/>"), "数据范围 A1:D5");
    check(contains(s1, "<pane ySplit=\"1\" topLeftCell=\"A2\" activePane=\"bottomLeft\" state=\"frozen\"/>"),
          "冻结表头");
    check(contains(s1, "tabSelected=\"1\""), "第 1 张表为选中");
    check(contains(s1, "<col min=\"1\" max=\"1\" width=\"22.5\" customWidth=\"1\"/>"
                       "<col min=\"3\" max=\"3\" width=\"12\" customWidth=\"1\"/>"),
          "列宽（按列号排序）");
    check(contains(s1, "<row r=\"1\"><c r=\"A1\" s=\"1\" t=\"s\"><v>0</v></c>"), "表头加粗、共享字符串 0");
    check(contains(s1, "<c r=\"A2\" s=\"2\"><v>46358</v></c><c r=\"B2\"><v>31.25</v></c>"), "日期时间与数值");
    check(contains(s1, "<c r=\"D2\" t=\"b\"><v>1</v></c>"), "布尔真");
    check(contains(s1, "<c r=\"A3\" s=\"2\"><v>46358.00001736111</v></c><c r=\"C3\"><v>-0.25</v></c>"),
          "NaN 写成空单元格（B3 不出现）");
    check(!contains(s1, "r=\"B3\""), "B3 不存在");
    check(contains(s1, "<c r=\"D3\" t=\"b\"><v>0</v></c>"), "布尔假");
    check(!contains(s1, "<row r=\"4\""), "空行不写");
    check(contains(s1, "<row r=\"5\"><c r=\"A5\" t=\"s\"><v>4</v></c><c r=\"C5\" t=\"s\"><v>2</v></c>"),
          "空单元格跳过、重复字符串引用同一编号");

    const std::string &s2 = u.files.at("xl/worksheets/sheet2.xml");
    check(!contains(s2, "tabSelected"), "第 2 张表不选中");
    check(!contains(s2, "<pane"), "第 2 张表不冻结");
    check(contains(s2, "<row r=\"2\"><c r=\"A2\" t=\"s\"><v>7</v></c></row>"), "Inf 写成空单元格");

    std::string again;
    check(wb.serialize(&again, &e) && again == bytes, "同样内容生成的字节完全相同");

    Workbook styled;
    styled.addSheet("S").addRow({Cell::empty(Style::Header)});
    check(styled.serialize(&bytes, &e) && contains(part(unzip(bytes), "xl/worksheets/sheet1.xml"),
                                                   "<c r=\"A1\" s=\"1\"/>"),
          "带样式的空单元格保留");

    Workbook blank;
    blank.addSheet("空表");
    check(blank.serialize(&bytes, &e), "空工作表可生成");
    const Unzipped ub = unzip(bytes);
    check(ub.ok && contains(part(ub, "xl/worksheets/sheet1.xml"), "<dimension ref=\"A1\"/><sheetViews>") &&
              contains(part(ub, "xl/worksheets/sheet1.xml"), "<sheetData></sheetData>"),
          "空工作表结构");
    check(contains(part(ub, "xl/sharedStrings.xml"), "count=\"0\" uniqueCount=\"0\""), "空共享字符串表");
}

void testErrors()
{
    std::printf("上限与错误\n");
    std::string bytes;
    std::string e;

    Workbook none;
    check(!none.serialize(&bytes, &e) && contains(e, "至少要有一个"), "没有工作表");

    Workbook dup;
    dup.addSheet("Data");
    dup.addSheet("data");
    check(!dup.serialize(&bytes, &e) && contains(e, "重复") && contains(e, "data"), "表名重复（不区分大小写）");

    Workbook badName;
    badName.addSheet("ok");
    badName.addSheet("a/b");
    check(!badName.serialize(&bytes, &e) && contains(e, "第 2 个工作表"), "非法表名指出是第几个");

    Workbook wide;
    wide.addSheet("宽").addRow(Row(16384, Cell::num(1)));
    check(wide.serialize(&bytes, &e), "16384 列可以");
    const Unzipped uw = unzip(bytes);
    check(uw.ok && contains(part(uw, "xl/worksheets/sheet1.xml"), "<dimension ref=\"A1:XFD1\"/>") &&
              contains(part(uw, "xl/worksheets/sheet1.xml"), "<c r=\"XFD1\"><v>1</v></c>"),
          "最后一列 XFD");
    Workbook wider;
    Sheet &ws = wider.addSheet("宽");
    ws.addRow({Cell::num(1)});
    ws.addRow(Row(16385, Cell::num(1)));
    check(!wider.serialize(&bytes, &e) && contains(e, "第 2 行") && contains(e, "16385"), "16385 列拒绝并指出行号");

    Workbook tall;
    Sheet &ts = tall.addSheet("长");
    for (int i = 0; i < kMaxRows; ++i)
        ts.addRow({});
    ts.addRow({Cell::num(1)});
    check(!tall.serialize(&bytes, &e) && contains(e, "1048577"), "1048577 行拒绝");

    Workbook longText;
    Sheet &ls = longText.addSheet("长文本");
    ls.addRow({Cell::str(std::string(32767, 'x'))});
    check(longText.serialize(&bytes, &e), "32767 个字符可以");
    std::string emoji;
    for (int i = 0; i < 16384; ++i)
        emoji += "\xF0\x9F\x98\x80";  // 16384 个表情 = 32768 个 UTF-16 码元
    ls.addRow({Cell::num(1), Cell::str(emoji)});
    check(!longText.serialize(&bytes, &e) && contains(e, "B2") && contains(e, "32768"),
          "超过 32767 个 UTF-16 码元拒绝并指出单元格");

    Workbook badUtf;
    badUtf.addSheet("表").addRow({Cell::num(1), Cell::num(2), Cell::str("\xE4\xB8")});
    check(!badUtf.serialize(&bytes, &e) && contains(e, "C1") && contains(e, "UTF-8") && contains(e, "表"),
          "非法 UTF-8 文本指出表和单元格");

    Workbook badWidth;
    badWidth.addSheet("w").setColumnWidth(1, 300);
    check(!badWidth.serialize(&bytes, &e) && contains(e, "B") && contains(e, "宽度"), "列宽超过 255 拒绝");
    Workbook badWidthCol;
    badWidthCol.addSheet("w").setColumnWidth(16384, 10);
    check(!badWidthCol.serialize(&bytes, &e) && contains(e, "列号"), "列宽的列号越界拒绝");
    Workbook nanWidth;
    nanWidth.addSheet("w").setColumnWidth(0, std::numeric_limits<double>::quiet_NaN());
    check(!nanWidth.serialize(&bytes, &e), "列宽 NaN 拒绝");

    Workbook badFreeze;
    badFreeze.addSheet("f").setFrozenRows(-1);
    check(!badFreeze.serialize(&bytes, &e) && contains(e, "冻结"), "冻结行数为负拒绝");

    Workbook badStyle;
    Cell c = Cell::num(1);
    c.style = static_cast<Style>(9);
    badStyle.addSheet("s").addRow({c});
    check(!badStyle.serialize(&bytes, &e) && contains(e, "样式"), "无效样式编号拒绝");
}

void testSave()
{
    std::printf("保存文件\n");
    std::error_code ec;
    const std::filesystem::path dir = std::filesystem::temp_directory_path() / u8("crds_xlsx_测试");
    std::filesystem::create_directories(dir, ec);
    const std::filesystem::path file = dir / u8("导出 结果.xlsx");
    const std::string fileU8 = file.u8string();

    const Workbook wb = sampleWorkbook();
    std::string e;
    check(wb.save(fileU8, &e), ("中文路径保存：" + e).c_str());
    std::string bytes;
    wb.serialize(&bytes, &e);
    check(readAll(file) == bytes, "文件内容与 serialize 一致");

    // 校验失败：不打开目标文件，原文件保持不变
    writeAll(file, "原文件内容");
    Workbook bad;
    bad.addSheet("a/b");
    check(!bad.save(fileU8, &e) && contains(e, "未保存"), "无效工作簿拒绝保存");
    check(readAll(file) == "原文件内容", "失败时原文件不变");

    // 覆盖已有文件
    check(wb.save(fileU8, &e) && readAll(file) == bytes, "覆盖已有文件");

    const std::string missing = (dir / u8("不存在的目录") / "x.xlsx").u8string();
    check(!wb.save(missing, &e) && contains(e, "无法打开"), "目录不存在时报错");

    // 供本地用 openpyxl / LibreOffice 核对：设置 CRDS_XLSX_KEEP 时保留文件并打印路径
    if (std::getenv("CRDS_XLSX_KEEP")) {
        std::printf("  保留示例文件：%s\n", fileU8.c_str());
        return;
    }
    std::filesystem::remove_all(dir, ec);
}

} // namespace

int main()
{
    testColumns();
    testCrcAndNumbers();
    testEscapeAndUtf8();
    testSheetNames();
    testZip();
    testWorkbook();
    testErrors();
    testSave();
    std::printf("\n%d 项检查，%d 项失败\n", g_checks, g_failed);
    return g_failed == 0 ? 0 : 1;
}
