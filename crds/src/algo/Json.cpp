#include "Json.h"

#include <charconv>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <system_error>

namespace crds {
namespace json {

// ---- Value ----

Value Value::boolean(bool b)
{
    Value v;
    v.m_type = Type::Bool;
    v.m_bool = b;
    return v;
}

Value Value::number(double d)
{
    Value v;
    v.m_type = Type::Number;
    v.m_number = d;
    return v;
}

Value Value::string(std::string s)
{
    Value v;
    v.m_type = Type::String;
    v.m_string = std::move(s);
    return v;
}

Value Value::array()
{
    Value v;
    v.m_type = Type::Array;
    return v;
}

Value Value::object()
{
    Value v;
    v.m_type = Type::Object;
    return v;
}

void Value::push(Value v)
{
    m_items.push_back(std::move(v));
}

const Value *Value::find(const std::string &key) const
{
    for (const auto &m : m_members)
        if (m.first == key)
            return &m.second;
    return nullptr;
}

void Value::set(const std::string &key, Value v)
{
    for (auto &m : m_members) {
        if (m.first == key) {
            m.second = std::move(v);
            return;
        }
    }
    m_members.emplace_back(key, std::move(v));
}

bool Value::operator==(const Value &o) const
{
    if (m_type != o.m_type)
        return false;
    switch (m_type) {
    case Type::Null:
        return true;
    case Type::Bool:
        return m_bool == o.m_bool;
    case Type::Number:
        return m_number == o.m_number;
    case Type::String:
        return m_string == o.m_string;
    case Type::Array:
        return m_items == o.m_items;
    case Type::Object:
        return m_members == o.m_members;
    }
    return false;
}

const char *typeName(Value::Type t)
{
    switch (t) {
    case Value::Type::Null:
        return "null";
    case Value::Type::Bool:
        return "布尔值";
    case Value::Type::Number:
        return "数字";
    case Value::Type::String:
        return "字符串";
    case Value::Type::Array:
        return "数组";
    case Value::Type::Object:
        return "对象";
    }
    return "未知";
}

// ---- 解析 ----

namespace {

void appendUtf8(std::string &out, uint32_t cp)
{
    if (cp < 0x80) {
        out.push_back(static_cast<char>(cp));
    } else if (cp < 0x800) {
        out.push_back(static_cast<char>(0xC0 | (cp >> 6)));
        out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
    } else if (cp < 0x10000) {
        out.push_back(static_cast<char>(0xE0 | (cp >> 12)));
        out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
        out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
    } else {
        out.push_back(static_cast<char>(0xF0 | (cp >> 18)));
        out.push_back(static_cast<char>(0x80 | ((cp >> 12) & 0x3F)));
        out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
        out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
    }
}

class Parser {
public:
    Parser(const char *begin, const char *end) : m_begin(begin), m_p(begin), m_end(end) {}

    bool run(Value *out)
    {
        skipWs();
        if (!parseValue(out, 0))
            return false;
        skipWs();
        if (m_p != m_end)
            return fail("JSON 值之后还有多余内容");
        return true;
    }

    const std::string &error() const { return m_err; }

private:
    bool fail(const char *why) { return failAt(m_p, why); }

    bool failAt(const char *at, const std::string &why)
    {
        if (!m_err.empty())
            return false;
        int line = 1, col = 1;
        for (const char *q = m_begin; q < at && q < m_end; ++q) {
            const unsigned char c = static_cast<unsigned char>(*q);
            if (c == '\n') {
                ++line;
                col = 1;
            } else if ((c & 0xC0) != 0x80) {
                ++col;  // 按 UTF-8 字符计列（续字节不计）
            }
        }
        m_err = "第 " + std::to_string(line) + " 行第 " + std::to_string(col) + " 列：" + why;
        return false;
    }

    void skipWs()
    {
        while (m_p < m_end && (*m_p == ' ' || *m_p == '\t' || *m_p == '\n' || *m_p == '\r'))
            ++m_p;
    }

    bool literal(const char *word)
    {
        const char *q = m_p;
        for (const char *w = word; *w; ++w, ++q) {
            if (q >= m_end || *q != *w)
                return false;
        }
        m_p = q;
        return true;
    }

    bool parseValue(Value *out, int depth)
    {
        if (m_p >= m_end)
            return fail("意外的文件结尾，缺少值");
        switch (*m_p) {
        case '{':
            return parseObject(out, depth + 1);
        case '[':
            return parseArray(out, depth + 1);
        case '"': {
            std::string s;
            if (!parseString(&s))
                return false;
            *out = Value::string(std::move(s));
            return true;
        }
        case 't':
            if (literal("true")) {
                *out = Value::boolean(true);
                return true;
            }
            return fail("无法识别的值");
        case 'f':
            if (literal("false")) {
                *out = Value::boolean(false);
                return true;
            }
            return fail("无法识别的值");
        case 'n':
            if (literal("null")) {
                *out = Value::null();
                return true;
            }
            return fail("无法识别的值");
        default:
            if (*m_p == '-' || (*m_p >= '0' && *m_p <= '9'))
                return parseNumber(out);
            return fail("无法识别的值");
        }
    }

    bool parseObject(Value *out, int depth)
    {
        if (depth > kMaxDepth)
            return fail("嵌套层数超过上限");
        ++m_p;  // '{'
        Value obj = Value::object();
        skipWs();
        if (m_p < m_end && *m_p == '}') {
            ++m_p;
            *out = std::move(obj);
            return true;
        }
        for (;;) {
            skipWs();
            if (m_p >= m_end)
                return fail("对象未闭合，缺少 }");
            if (*m_p != '"')
                return fail("对象的键必须是字符串");
            const char *keyAt = m_p;
            std::string key;
            if (!parseString(&key))
                return false;
            if (obj.find(key))
                return failAt(keyAt, "键 \"" + key + "\" 重复");
            skipWs();
            if (m_p >= m_end || *m_p != ':')
                return fail("键后面缺少冒号");
            ++m_p;
            skipWs();
            Value v;
            if (!parseValue(&v, depth))
                return false;
            obj.set(key, std::move(v));
            skipWs();
            if (m_p >= m_end)
                return fail("对象未闭合，缺少 }");
            if (*m_p == ',') {
                ++m_p;
                skipWs();
                if (m_p < m_end && *m_p == '}')
                    return fail("对象最后一个成员后面多了逗号");
                continue;
            }
            if (*m_p == '}') {
                ++m_p;
                *out = std::move(obj);
                return true;
            }
            return fail("对象成员之间缺少逗号");
        }
    }

    bool parseArray(Value *out, int depth)
    {
        if (depth > kMaxDepth)
            return fail("嵌套层数超过上限");
        ++m_p;  // '['
        Value arr = Value::array();
        skipWs();
        if (m_p < m_end && *m_p == ']') {
            ++m_p;
            *out = std::move(arr);
            return true;
        }
        for (;;) {
            skipWs();
            Value v;
            if (!parseValue(&v, depth))
                return false;
            arr.push(std::move(v));
            skipWs();
            if (m_p >= m_end)
                return fail("数组未闭合，缺少 ]");
            if (*m_p == ',') {
                ++m_p;
                skipWs();
                if (m_p < m_end && *m_p == ']')
                    return fail("数组最后一个元素后面多了逗号");
                continue;
            }
            if (*m_p == ']') {
                ++m_p;
                *out = std::move(arr);
                return true;
            }
            return fail("数组元素之间缺少逗号");
        }
    }

    bool hex4(uint32_t *v)
    {
        if (m_end - m_p < 4)
            return fail("\\u 后面需要 4 位十六进制数");
        uint32_t r = 0;
        for (int i = 0; i < 4; ++i) {
            const char c = m_p[i];
            uint32_t d;
            if (c >= '0' && c <= '9')
                d = static_cast<uint32_t>(c - '0');
            else if (c >= 'a' && c <= 'f')
                d = static_cast<uint32_t>(c - 'a' + 10);
            else if (c >= 'A' && c <= 'F')
                d = static_cast<uint32_t>(c - 'A' + 10);
            else
                return fail("\\u 后面需要 4 位十六进制数");
            r = r * 16 + d;
        }
        m_p += 4;
        *v = r;
        return true;
    }

    // 校验一个 UTF-8 多字节字符（m_p 指向首字节，≥ 0x80），合法则追加并前移
    bool utf8Char(std::string *out)
    {
        const unsigned char c0 = static_cast<unsigned char>(*m_p);
        int len = 0;
        unsigned char lo = 0x80, hi = 0xBF;  // 第二字节的允许范围（排除超长编码和代理区）
        if (c0 >= 0xC2 && c0 <= 0xDF) {
            len = 2;
        } else if (c0 >= 0xE0 && c0 <= 0xEF) {
            len = 3;
            if (c0 == 0xE0)
                lo = 0xA0;
            else if (c0 == 0xED)
                hi = 0x9F;
        } else if (c0 >= 0xF0 && c0 <= 0xF4) {
            len = 4;
            if (c0 == 0xF0)
                lo = 0x90;
            else if (c0 == 0xF4)
                hi = 0x8F;
        } else {
            return fail("字符串不是合法的 UTF-8");
        }
        if (m_end - m_p < len)
            return fail("字符串不是合法的 UTF-8");
        for (int i = 1; i < len; ++i) {
            const unsigned char c = static_cast<unsigned char>(m_p[i]);
            const unsigned char l = i == 1 ? lo : 0x80;
            const unsigned char h = i == 1 ? hi : 0xBF;
            if (c < l || c > h)
                return fail("字符串不是合法的 UTF-8");
        }
        out->append(m_p, static_cast<size_t>(len));
        m_p += len;
        return true;
    }

    bool parseString(std::string *out)
    {
        ++m_p;  // '"'
        out->clear();
        for (;;) {
            if (m_p >= m_end)
                return fail("字符串未闭合，缺少 \"");
            const unsigned char c = static_cast<unsigned char>(*m_p);
            if (c == '"') {
                ++m_p;
                return true;
            }
            if (c < 0x20)
                return fail("字符串里有未转义的控制字符（换行等需写成 \\n）");
            if (c >= 0x80) {
                if (!utf8Char(out))
                    return false;
                continue;
            }
            if (c != '\\') {
                out->push_back(static_cast<char>(c));
                ++m_p;
                continue;
            }
            const char *escAt = m_p;
            ++m_p;
            if (m_p >= m_end)
                return fail("字符串未闭合，缺少 \"");
            const char e = *m_p++;
            switch (e) {
            case '"':
                out->push_back('"');
                break;
            case '\\':
                out->push_back('\\');
                break;
            case '/':
                out->push_back('/');
                break;
            case 'b':
                out->push_back('\b');
                break;
            case 'f':
                out->push_back('\f');
                break;
            case 'n':
                out->push_back('\n');
                break;
            case 'r':
                out->push_back('\r');
                break;
            case 't':
                out->push_back('\t');
                break;
            case 'u': {
                uint32_t cp = 0;
                if (!hex4(&cp))
                    return false;
                if (cp >= 0xDC00 && cp <= 0xDFFF)
                    return failAt(escAt, "孤立的低位代理 \\u" + std::string(escAt + 2, 4));
                if (cp >= 0xD800 && cp <= 0xDBFF) {
                    if (m_end - m_p < 2 || m_p[0] != '\\' || m_p[1] != 'u')
                        return failAt(escAt, "高位代理后面缺少低位代理");
                    m_p += 2;
                    uint32_t lo = 0;
                    if (!hex4(&lo))
                        return false;
                    if (lo < 0xDC00 || lo > 0xDFFF)
                        return failAt(escAt, "高位代理后面缺少低位代理");
                    cp = 0x10000 + ((cp - 0xD800) << 10) + (lo - 0xDC00);
                }
                appendUtf8(*out, cp);
                break;
            }
            default:
                return failAt(escAt, "无效的转义符");
            }
        }
    }

    bool parseNumber(Value *out)
    {
        const char *start = m_p;
        const char *q = m_p;
        if (*q == '-')
            ++q;
        if (q >= m_end || !(*q >= '0' && *q <= '9'))
            return fail("数字格式错误");
        // 有效数字前的位数估计（判断溢出还是下溢）
        long intDigits = 0;
        bool sawNonZero = false;
        long leadingFracZeros = 0;
        if (*q == '0') {
            ++q;
            if (q < m_end && *q >= '0' && *q <= '9')
                return fail("数字不能有前导零");
        } else {
            while (q < m_end && *q >= '0' && *q <= '9') {
                ++intDigits;
                ++q;
            }
            sawNonZero = true;
        }
        if (q < m_end && *q == '.') {
            ++q;
            if (q >= m_end || !(*q >= '0' && *q <= '9'))
                return fail("小数点后面缺少数字");
            while (q < m_end && *q >= '0' && *q <= '9') {
                if (!sawNonZero) {
                    if (*q == '0')
                        ++leadingFracZeros;
                    else
                        sawNonZero = true;
                }
                ++q;
            }
        }
        long exp10 = 0;
        if (q < m_end && (*q == 'e' || *q == 'E')) {
            ++q;
            bool neg = false;
            if (q < m_end && (*q == '+' || *q == '-')) {
                neg = *q == '-';
                ++q;
            }
            if (q >= m_end || !(*q >= '0' && *q <= '9'))
                return fail("指数部分缺少数字");
            while (q < m_end && *q >= '0' && *q <= '9') {
                if (exp10 < 100000)
                    exp10 = exp10 * 10 + (*q - '0');
                ++q;
            }
            if (neg)
                exp10 = -exp10;
        }
        double d = 0.0;
        const auto r = std::from_chars(start, q, d);  // 与区域设置无关
        if (r.ptr != q) {
            m_p = start;
            return fail("数字格式错误");
        }
        if (r.ec == std::errc::result_out_of_range) {
            // 十进制数量级：整数位数 − 1，或 −(小数前导零个数 + 1)，再加指数
            const long mag = (intDigits > 0 ? intDigits - 1 : -(leadingFracZeros + 1)) + exp10;
            if (sawNonZero && mag > 0) {
                m_p = start;
                return fail("数值超出范围");
            }
            d = *start == '-' ? -0.0 : 0.0;  // 下溢到 0
        } else if (r.ec != std::errc()) {
            m_p = start;
            return fail("数字格式错误");
        }
        if (!std::isfinite(d)) {
            m_p = start;
            return fail("数值超出范围");
        }
        m_p = q;
        *out = Value::number(d);
        return true;
    }

    const char *m_begin;
    const char *m_p;
    const char *m_end;
    std::string m_err;
};

void writeString(std::string &out, const std::string &s)
{
    out.push_back('"');
    for (const char ch : s) {
        const unsigned char c = static_cast<unsigned char>(ch);
        switch (c) {
        case '"':
            out += "\\\"";
            break;
        case '\\':
            out += "\\\\";
            break;
        case '\b':
            out += "\\b";
            break;
        case '\f':
            out += "\\f";
            break;
        case '\n':
            out += "\\n";
            break;
        case '\r':
            out += "\\r";
            break;
        case '\t':
            out += "\\t";
            break;
        default:
            if (c < 0x20) {
                char buf[8];
                std::snprintf(buf, sizeof buf, "\\u%04x", static_cast<unsigned>(c));
                out += buf;
            } else {
                out.push_back(ch);
            }
        }
    }
    out.push_back('"');
}

bool isScalar(const Value &v)
{
    return !v.isArray() && !v.isObject();
}

void writeValue(std::string &out, const Value &v, int indent, int level)
{
    auto newline = [&](int lv) {
        if (indent <= 0)
            return;
        out.push_back('\n');
        out.append(static_cast<size_t>(indent) * static_cast<size_t>(lv), ' ');
    };
    switch (v.type()) {
    case Value::Type::Null:
        out += "null";
        return;
    case Value::Type::Bool:
        out += v.asBool() ? "true" : "false";
        return;
    case Value::Type::Number:
        out += std::isfinite(v.asNumber()) ? formatNumber(v.asNumber()) : std::string("null");
        return;
    case Value::Type::String:
        writeString(out, v.asString());
        return;
    case Value::Type::Array: {
        if (v.items().empty()) {
            out += "[]";
            return;
        }
        // 只含标量的数组写在一行，例如 [296, 590.48]
        bool flat = true;
        for (const auto &it : v.items())
            flat = flat && isScalar(it);
        out.push_back('[');
        bool first = true;
        for (const auto &it : v.items()) {
            if (!first)
                out += (flat && indent > 0) ? ", " : ",";
            first = false;
            if (!flat)
                newline(level + 1);
            writeValue(out, it, indent, level + 1);
        }
        if (!flat)
            newline(level);
        out.push_back(']');
        return;
    }
    case Value::Type::Object: {
        if (v.members().empty()) {
            out += "{}";
            return;
        }
        out.push_back('{');
        bool first = true;
        for (const auto &m : v.members()) {
            if (!first)
                out.push_back(',');
            first = false;
            newline(level + 1);
            writeString(out, m.first);
            out += indent > 0 ? ": " : ":";
            writeValue(out, m.second, indent, level + 1);
        }
        newline(level);
        out.push_back('}');
        return;
    }
    }
}

} // namespace

bool parse(const std::string &text, Value *out, std::string *err)
{
    const char *b = text.data();
    const char *e = b + text.size();
    // 跳过 UTF-8 BOM（Windows 记事本保存的文件常带）
    if (e - b >= 3 && static_cast<unsigned char>(b[0]) == 0xEF && static_cast<unsigned char>(b[1]) == 0xBB
        && static_cast<unsigned char>(b[2]) == 0xBF)
        b += 3;
    Parser p(b, e);
    Value v;
    if (!p.run(&v)) {
        if (err)
            *err = p.error();
        return false;
    }
    if (out)
        *out = std::move(v);
    if (err)
        err->clear();
    return true;
}

std::string serialize(const Value &v, int indent)
{
    std::string out;
    writeValue(out, v, indent, 0);
    if (indent > 0)
        out.push_back('\n');
    return out;
}

std::string formatNumber(double d)
{
    if (!std::isfinite(d))
        return "null";
    char buf[64];
    const auto r = std::to_chars(buf, buf + sizeof buf, d);  // 最短往返表示，与区域设置无关
    if (r.ec != std::errc())
        return "null";
    return std::string(buf, r.ptr);
}

} // namespace json
} // namespace crds
