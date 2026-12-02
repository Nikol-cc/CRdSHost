// 最小 JSON 解析 / 序列化（气体标定库等配置文件用；方案 004 S2.5b）
// 纯 C++17，不依赖 Qt 和第三方库。语法按 RFC 8259：
// - 字符串必须是合法 UTF-8，转义支持 \" \\ \/ \b \f \n \r \t 和 \uXXXX（含代理对）
// - 数字按 JSON 语法严格检查（不允许前导零、正号、NaN、Infinity），解析和输出都与系统区域设置无关
// - 对象里键不能重复（重复视为错误，避免“后一个悄悄覆盖前一个”）；成员保持文件中的顺序
// - 嵌套深度上限 kMaxDepth；文件开头的 UTF-8 BOM 跳过
#pragma once

#include <cstddef>
#include <string>
#include <utility>
#include <vector>

namespace crds {
namespace json {

constexpr int kMaxDepth = 64;

class Value {
public:
    enum class Type { Null, Bool, Number, String, Array, Object };
    using Member = std::pair<std::string, Value>;

    Value() = default;
    static Value null() { return Value(); }
    static Value boolean(bool b);
    static Value number(double d);
    static Value string(std::string s);
    static Value array();
    static Value object();

    Type type() const { return m_type; }
    bool isNull() const { return m_type == Type::Null; }
    bool isBool() const { return m_type == Type::Bool; }
    bool isNumber() const { return m_type == Type::Number; }
    bool isString() const { return m_type == Type::String; }
    bool isArray() const { return m_type == Type::Array; }
    bool isObject() const { return m_type == Type::Object; }

    bool asBool() const { return m_bool; }
    double asNumber() const { return m_number; }
    const std::string &asString() const { return m_string; }

    // 数组
    const std::vector<Value> &items() const { return m_items; }
    void push(Value v);
    size_t size() const { return m_type == Type::Object ? m_members.size() : m_items.size(); }

    // 对象（保持插入顺序）
    const std::vector<Member> &members() const { return m_members; }
    const Value *find(const std::string &key) const;  // 没有该键返回 nullptr
    // 设置成员：已有同名键时替换其值（位置不变），否则追加
    void set(const std::string &key, Value v);

    bool operator==(const Value &o) const;
    bool operator!=(const Value &o) const { return !(*this == o); }

private:
    Type m_type = Type::Null;
    bool m_bool = false;
    double m_number = 0.0;
    std::string m_string;
    std::vector<Value> m_items;
    std::vector<Member> m_members;
};

// 解析整个文本。失败返回 false，err 写“第 L 行第 C 列：原因”（列按 UTF-8 字符计）
bool parse(const std::string &text, Value *out, std::string *err);

// 序列化。indent > 0 时换行缩进；非有限数字写成 null（JSON 不能表示）
std::string serialize(const Value &v, int indent = 2);

// 与区域设置无关的数字格式化：能精确往返的最短十进制表示（最多 17 位有效数字）
std::string formatNumber(double d);

// 类型名（中文，用于错误信息）
const char *typeName(Value::Type t);

} // namespace json
} // namespace crds
