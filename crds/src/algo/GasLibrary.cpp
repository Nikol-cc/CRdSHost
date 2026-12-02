#include "GasLibrary.h"

#include "Json.h"
#include "Voigt.h"

#include <cmath>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <initializer_list>
#include <iterator>
#include <set>
#include <sstream>

namespace crds {
namespace gas {

namespace {

constexpr double kAtm_Pa = 101325.0;
constexpr std::uintmax_t kMaxFileBytes = 16u * 1024u * 1024u;

// ---- 比较 ----
bool sameNumber(double a, double b)
{
    return a == b || (std::isnan(a) && std::isnan(b));
}

std::string inQuotes(const std::string &s)
{
    return "\"" + s + "\"";
}

// 错误位置前缀，例如：气体 "CH4"（第 1 种）谱线 "R3"（第 2 条）
std::string speciesWhere(size_t i, const std::string &name)
{
    std::string w = "气体";
    if (!name.empty())
        w += " " + inQuotes(name);
    w += "（第 " + std::to_string(i + 1) + " 种）";
    return w;
}

std::string lineWhere(size_t i, const std::string &id)
{
    std::string w = "谱线";
    if (!id.empty())
        w += " " + inQuotes(id);
    w += "（第 " + std::to_string(i + 1) + " 条）";
    return w;
}

// ---- JSON → 结构 ----
class Reader {
public:
    Reader(std::string *err, std::vector<std::string> *warnings) : m_err(err), m_warn(warnings) {}

    bool fail(const std::string &where, const std::string &why)
    {
        if (m_err)
            *m_err = where.empty() ? why : where + "：" + why;
        return false;
    }

    void warnUnknown(const std::string &where, const json::Value &obj, std::initializer_list<const char *> known)
    {
        if (!m_warn)
            return;
        for (const auto &m : obj.members()) {
            bool ok = false;
            for (const char *k : known)
                ok = ok || m.first == k;
            if (!ok)
                m_warn->push_back((where.empty() ? std::string() : where + "：") + "未知字段 " + inQuotes(m.first)
                                  + "（已忽略）");
        }
    }

    // 必填数字
    bool number(const std::string &where, const json::Value &obj, const char *key, double *out)
    {
        const json::Value *v = obj.find(key);
        if (!v)
            return fail(where, std::string("缺少字段 ") + key);
        if (!v->isNumber())
            return fail(where, std::string("字段 ") + key + " 必须是数字，实际是" + json::typeName(v->type()));
        *out = v->asNumber();
        return true;
    }

    // 选填数字：缺省时保持 *out 不变
    bool optNumber(const std::string &where, const json::Value &obj, const char *key, double *out)
    {
        const json::Value *v = obj.find(key);
        if (!v)
            return true;
        if (!v->isNumber())
            return fail(where, std::string("字段 ") + key + " 必须是数字，实际是" + json::typeName(v->type()));
        *out = v->asNumber();
        return true;
    }

    bool string(const std::string &where, const json::Value &obj, const char *key, std::string *out, bool required)
    {
        const json::Value *v = obj.find(key);
        if (!v) {
            if (required)
                return fail(where, std::string("缺少字段 ") + key);
            return true;
        }
        if (!v->isString())
            return fail(where, std::string("字段 ") + key + " 必须是字符串，实际是" + json::typeName(v->type()));
        *out = v->asString();
        return true;
    }

    bool partition(const std::string &where, const json::Value &obj, Partition *out)
    {
        const json::Value *p = obj.find("partition");
        if (!p)
            return fail(where, "缺少字段 partition");
        if (!p->isObject())
            return fail(where, std::string("字段 partition 必须是对象，实际是") + json::typeName(p->type()));
        const std::string pw = where + " partition";
        std::string type;
        if (!string(pw, *p, "type", &type, true))
            return false;
        if (type == "power") {
            warnUnknown(pw, *p, {"type", "exponent"});
            out->kind = Partition::Kind::PowerLaw;
            return number(pw, *p, "exponent", &out->exponent);
        }
        if (type == "table") {
            warnUnknown(pw, *p, {"type", "points"});
            out->kind = Partition::Kind::Table;
            const json::Value *pts = p->find("points");
            if (!pts)
                return fail(pw, "缺少字段 points");
            if (!pts->isArray())
                return fail(pw, std::string("字段 points 必须是数组，实际是") + json::typeName(pts->type()));
            out->points.clear();
            for (size_t i = 0; i < pts->items().size(); ++i) {
                const json::Value &pt = pts->items()[i];
                if (!pt.isArray() || pt.items().size() != 2 || !pt.items()[0].isNumber() || !pt.items()[1].isNumber())
                    return fail(pw, "points 第 " + std::to_string(i + 1) + " 项必须是 [温度, Q] 两个数字");
                out->points.emplace_back(pt.items()[0].asNumber(), pt.items()[1].asNumber());
            }
            return true;
        }
        return fail(pw, "type 只能是 \"power\" 或 \"table\"，实际是 " + inQuotes(type));
    }

    bool line(const std::string &where, const json::Value &v, Line *out)
    {
        if (!v.isObject())
            return fail(where, std::string("必须是对象，实际是") + json::typeName(v.type()));
        warnUnknown(where, v,
                    {"id", "center_cm", "strength_296", "lower_energy_cm", "gamma_air", "n_air", "gamma_self",
                     "n_self", "shift_air", "note"});
        if (!string(where, v, "id", &out->id, true))
            return false;
        const std::string &w = where;
        if (!number(w, v, "center_cm", &out->center) || !number(w, v, "strength_296", &out->strength296)
            || !number(w, v, "lower_energy_cm", &out->lowerEnergy) || !number(w, v, "gamma_air", &out->gammaAir)
            || !number(w, v, "n_air", &out->nAir))
            return false;
        // 自展宽缺省时取空气展宽的值；频移缺省为 0
        out->gammaSelf = out->gammaAir;
        out->nSelf = out->nAir;
        out->shiftAir = 0.0;
        return optNumber(w, v, "gamma_self", &out->gammaSelf) && optNumber(w, v, "n_self", &out->nSelf)
            && optNumber(w, v, "shift_air", &out->shiftAir) && string(w, v, "note", &out->note, false);
    }

    bool species(size_t index, const json::Value &v, Species *out)
    {
        std::string where = speciesWhere(index, std::string());
        if (!v.isObject())
            return fail(where, std::string("必须是对象，实际是") + json::typeName(v.type()));
        if (!string(where, v, "name", &out->name, true))
            return false;
        where = speciesWhere(index, out->name);
        warnUnknown(where, v, {"name", "mass_amu", "partition", "lines", "note"});
        if (!number(where, v, "mass_amu", &out->massAmu) || !partition(where, v, &out->partition)
            || !string(where, v, "note", &out->note, false))
            return false;
        const json::Value *ls = v.find("lines");
        if (!ls)
            return fail(where, "缺少字段 lines");
        if (!ls->isArray())
            return fail(where, std::string("字段 lines 必须是数组，实际是") + json::typeName(ls->type()));
        out->lines.clear();
        for (size_t i = 0; i < ls->items().size(); ++i) {
            const json::Value &lv = ls->items()[i];
            std::string id;
            if (lv.isObject()) {
                const json::Value *idv = lv.find("id");
                if (idv && idv->isString())
                    id = idv->asString();
            }
            Line ln;
            if (!line(where + lineWhere(i, id), lv, &ln))
                return false;
            out->lines.push_back(std::move(ln));
        }
        return true;
    }

    bool library(const json::Value &root, Library *out)
    {
        if (!root.isObject())
            return fail("", std::string("顶层必须是对象，实际是") + json::typeName(root.type()));
        warnUnknown("", root, {"format", "version", "note", "species"});
        std::string format;
        if (!string("", root, "format", &format, false))
            return false;
        if (root.find("format") && format != kFormatName)
            return fail("", "format 必须是 " + inQuotes(kFormatName) + "，实际是 " + inQuotes(format));
        double ver = 0.0;
        if (!number("", root, "version", &ver))
            return false;
        if (ver != static_cast<double>(kFormatVersion))
            return fail("", "不支持的版本 " + json::formatNumber(ver) + "（本程序支持版本 "
                                + std::to_string(kFormatVersion) + "）");
        out->version = kFormatVersion;
        if (!string("", root, "note", &out->note, false))
            return false;
        const json::Value *sp = root.find("species");
        if (!sp)
            return fail("", "缺少字段 species");
        if (!sp->isArray())
            return fail("", std::string("字段 species 必须是数组，实际是") + json::typeName(sp->type()));
        out->species.clear();
        for (size_t i = 0; i < sp->items().size(); ++i) {
            Species s;
            if (!species(i, sp->items()[i], &s))
                return false;
            out->species.push_back(std::move(s));
        }
        return true;
    }

private:
    std::string *m_err;
    std::vector<std::string> *m_warn;
};

bool setErr(std::string *err, const std::string &why)
{
    if (err)
        *err = why;
    return false;
}

bool finiteIn(double v, double lo, bool loOpen)
{
    return std::isfinite(v) && (loOpen ? v > lo : v >= lo);
}

// ---- 结构 → JSON ----
json::Value lineToJson(const Line &l)
{
    json::Value o = json::Value::object();
    o.set("id", json::Value::string(l.id));
    o.set("center_cm", json::Value::number(l.center));
    o.set("strength_296", json::Value::number(l.strength296));
    o.set("lower_energy_cm", json::Value::number(l.lowerEnergy));
    o.set("gamma_air", json::Value::number(l.gammaAir));
    o.set("n_air", json::Value::number(l.nAir));
    o.set("gamma_self", json::Value::number(l.gammaSelf));
    o.set("n_self", json::Value::number(l.nSelf));
    o.set("shift_air", json::Value::number(l.shiftAir));
    if (!l.note.empty())
        o.set("note", json::Value::string(l.note));
    return o;
}

json::Value speciesToJson(const Species &s)
{
    json::Value o = json::Value::object();
    o.set("name", json::Value::string(s.name));
    o.set("mass_amu", json::Value::number(s.massAmu));
    json::Value p = json::Value::object();
    if (s.partition.kind == Partition::Kind::PowerLaw) {
        p.set("type", json::Value::string("power"));
        p.set("exponent", json::Value::number(s.partition.exponent));
    } else {
        p.set("type", json::Value::string("table"));
        json::Value pts = json::Value::array();
        for (const auto &pt : s.partition.points) {
            json::Value pair = json::Value::array();
            pair.push(json::Value::number(pt.first));
            pair.push(json::Value::number(pt.second));
            pts.push(std::move(pair));
        }
        p.set("points", std::move(pts));
    }
    o.set("partition", std::move(p));
    if (!s.note.empty())
        o.set("note", json::Value::string(s.note));
    json::Value ls = json::Value::array();
    for (const auto &l : s.lines)
        ls.push(lineToJson(l));
    o.set("lines", std::move(ls));
    return o;
}

} // namespace

// ---- 比较与查找 ----

bool Partition::operator==(const Partition &o) const
{
    if (kind != o.kind)
        return false;
    if (kind == Kind::PowerLaw)
        return sameNumber(exponent, o.exponent);
    if (points.size() != o.points.size())
        return false;
    for (size_t i = 0; i < points.size(); ++i)
        if (!sameNumber(points[i].first, o.points[i].first) || !sameNumber(points[i].second, o.points[i].second))
            return false;
    return true;
}

bool Line::operator==(const Line &o) const
{
    return id == o.id && sameNumber(center, o.center) && sameNumber(strength296, o.strength296)
        && sameNumber(lowerEnergy, o.lowerEnergy) && sameNumber(gammaAir, o.gammaAir) && sameNumber(nAir, o.nAir)
        && sameNumber(gammaSelf, o.gammaSelf) && sameNumber(nSelf, o.nSelf) && sameNumber(shiftAir, o.shiftAir)
        && note == o.note;
}

const Line *Species::line(const std::string &lineId) const
{
    for (const auto &l : lines)
        if (l.id == lineId)
            return &l;
    return nullptr;
}

bool Species::operator==(const Species &o) const
{
    return name == o.name && sameNumber(massAmu, o.massAmu) && partition == o.partition && lines == o.lines
        && note == o.note;
}

const Species *Library::find(const std::string &speciesName) const
{
    for (const auto &s : species)
        if (s.name == speciesName)
            return &s;
    return nullptr;
}

bool Library::operator==(const Library &o) const
{
    return version == o.version && note == o.note && species == o.species;
}

// ---- 校验 ----

bool validateLibrary(const Library &lib, std::string *err)
{
    if (lib.version != kFormatVersion)
        return setErr(err, "不支持的版本 " + std::to_string(lib.version));
    if (lib.species.empty())
        return setErr(err, "标定库里没有任何气体");
    std::set<std::string> names;
    for (size_t i = 0; i < lib.species.size(); ++i) {
        const Species &s = lib.species[i];
        const std::string w = speciesWhere(i, s.name) + "：";
        if (s.name.empty())
            return setErr(err, w + "name 不能为空");
        if (!names.insert(s.name).second)
            return setErr(err, w + "气体名与前面的重复");
        if (!finiteIn(s.massAmu, 0.0, true))
            return setErr(err, w + "mass_amu 必须是大于 0 的有限数");
        const Partition &q = s.partition;
        if (q.kind == Partition::Kind::PowerLaw) {
            if (!std::isfinite(q.exponent) || q.exponent < 0.0 || q.exponent > 10.0)
                return setErr(err, w + "partition.exponent 必须在 0～10 之间");
        } else {
            if (q.points.size() < 2)
                return setErr(err, w + "partition.points 至少要有 2 个点");
            for (size_t k = 0; k < q.points.size(); ++k) {
                const std::string pk = "partition.points 第 " + std::to_string(k + 1) + " 项";
                if (!finiteIn(q.points[k].first, 0.0, true))
                    return setErr(err, w + pk + "的温度必须大于 0");
                if (!finiteIn(q.points[k].second, 0.0, true))
                    return setErr(err, w + pk + "的 Q 必须大于 0");
                if (k > 0 && !(q.points[k].first > q.points[k - 1].first))
                    return setErr(err, w + pk + "：温度必须严格递增");
            }
            if (!(q.points.front().first <= kTref_K && q.points.back().first >= kTref_K))
                return setErr(err, w + "partition.points 的温度范围必须包含 296 K");
        }
        if (s.lines.empty())
            return setErr(err, w + "没有任何谱线");
        std::set<std::string> ids;
        for (size_t k = 0; k < s.lines.size(); ++k) {
            const Line &l = s.lines[k];
            const std::string lw = speciesWhere(i, s.name) + lineWhere(k, l.id) + "：";
            if (l.id.empty())
                return setErr(err, lw + "id 不能为空");
            if (!ids.insert(l.id).second)
                return setErr(err, lw + "谱线编号与同一气体前面的重复");
            if (!finiteIn(l.center, 0.0, true))
                return setErr(err, lw + "center_cm 必须是大于 0 的有限数");
            if (!finiteIn(l.strength296, 0.0, true))
                return setErr(err, lw + "strength_296 必须是大于 0 的有限数");
            if (!finiteIn(l.lowerEnergy, 0.0, false))
                return setErr(err, lw + "lower_energy_cm 必须是不小于 0 的有限数");
            if (!finiteIn(l.gammaAir, 0.0, false))
                return setErr(err, lw + "gamma_air 必须是不小于 0 的有限数");
            if (!finiteIn(l.gammaSelf, 0.0, false))
                return setErr(err, lw + "gamma_self 必须是不小于 0 的有限数");
            if (!std::isfinite(l.nAir) || std::fabs(l.nAir) > 5.0)
                return setErr(err, lw + "n_air 必须在 −5～5 之间");
            if (!std::isfinite(l.nSelf) || std::fabs(l.nSelf) > 5.0)
                return setErr(err, lw + "n_self 必须在 −5～5 之间");
            if (!std::isfinite(l.shiftAir) || std::fabs(l.shiftAir) > 1.0)
                return setErr(err, lw + "shift_air 必须在 −1～1 cm⁻¹/atm 之间");
        }
    }
    if (err)
        err->clear();
    return true;
}

// ---- 读写 ----

bool parseLibrary(const std::string &text, Library *out, std::string *err, std::vector<std::string> *warnings)
{
    json::Value root;
    std::string jerr;
    if (!json::parse(text, &root, &jerr))
        return setErr(err, "JSON 格式错误，" + jerr);
    std::vector<std::string> warn;
    Library lib;
    Reader rd(err, &warn);
    if (!rd.library(root, &lib))
        return false;
    if (!validateLibrary(lib, err))
        return false;
    if (warnings)
        *warnings = std::move(warn);
    if (out)
        *out = std::move(lib);
    return true;
}

std::string toJson(const Library &lib)
{
    json::Value root = json::Value::object();
    root.set("format", json::Value::string(kFormatName));
    root.set("version", json::Value::number(lib.version));
    if (!lib.note.empty())
        root.set("note", json::Value::string(lib.note));
    json::Value sp = json::Value::array();
    for (const auto &s : lib.species)
        sp.push(speciesToJson(s));
    root.set("species", std::move(sp));
    return json::serialize(root, 2);
}

bool loadLibrary(const std::string &path, Library *out, std::string *err, std::vector<std::string> *warnings)
{
    namespace fs = std::filesystem;
    const fs::path p = fs::u8path(path);
    std::error_code ec;
    const std::uintmax_t size = fs::file_size(p, ec);
    if (ec)
        return setErr(err, "无法打开标定库文件 " + path);
    if (size > kMaxFileBytes)
        return setErr(err, "标定库文件过大（超过 16 MiB）：" + path);
    std::ifstream in(p, std::ios::binary);
    if (!in)
        return setErr(err, "无法打开标定库文件 " + path);
    std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    if (in.bad())
        return setErr(err, "读取标定库文件失败 " + path);
    std::string why;
    if (!parseLibrary(text, out, &why, warnings))
        return setErr(err, path + "：" + why);
    return true;
}

bool saveLibrary(const std::string &path, const Library &lib, std::string *err)
{
    std::string why;
    if (!validateLibrary(lib, &why))
        return setErr(err, "标定库无效，未保存：" + why);
    // 先序列化并检查大小，再以 trunc 打开目标文件：格式化输出（带缩进）比紧凑输入大得多，
    // 超过读取上限时如果照常写入，原文件被覆盖、新文件又读不回来（PR #39 审查）
    const std::string text = toJson(lib);
    if (text.size() > kMaxFileBytes)
        return setErr(err, "标定库序列化后超过 16 MiB，未保存（原文件保持不变）：" + path);
    std::ofstream out(std::filesystem::u8path(path), std::ios::binary | std::ios::trunc);
    if (!out)
        return setErr(err, "无法写入标定库文件 " + path);
    out.write(text.data(), static_cast<std::streamsize>(text.size()));
    out.close();
    if (!out)
        return setErr(err, "写入标定库文件失败 " + path);
    if (err)
        err->clear();
    return true;
}

// ---- 计算 ----

double partitionRatio(const Partition &q, double temperature_K, std::string *err)
{
    if (!(temperature_K > 0.0) || !std::isfinite(temperature_K)) {
        setErr(err, "温度必须大于 0");
        return 0.0;
    }
    if (q.kind == Partition::Kind::PowerLaw) {
        if (!std::isfinite(q.exponent)) {
            setErr(err, "配分函数指数无效");
            return 0.0;
        }
        return std::pow(kTref_K / temperature_K, q.exponent);
    }
    const auto &pts = q.points;
    auto interp = [&](double t, double *v) {
        if (pts.size() < 2 || t < pts.front().first || t > pts.back().first)
            return false;
        for (size_t i = 1; i < pts.size(); ++i) {
            if (t <= pts[i].first) {
                const double t0 = pts[i - 1].first, t1 = pts[i].first;
                const double f = (t - t0) / (t1 - t0);
                *v = pts[i - 1].second + f * (pts[i].second - pts[i - 1].second);
                return std::isfinite(*v) && *v > 0.0;
            }
        }
        return false;
    };
    double qRef = 0.0, qT = 0.0;
    if (!interp(kTref_K, &qRef)) {
        setErr(err, "配分函数表不包含 296 K");
        return 0.0;
    }
    if (!interp(temperature_K, &qT)) {
        std::ostringstream os;
        os.imbue(std::locale::classic());
        os << "温度 " << temperature_K << " K 超出配分函数表范围（" << pts.front().first << "～" << pts.back().first
           << " K）";
        setErr(err, os.str());
        return 0.0;
    }
    return qRef / qT;
}

double lineStrengthAt(const Species &sp, const Line &line, double temperature_K, std::string *err)
{
    const double qr = partitionRatio(sp.partition, temperature_K, err);
    if (!(qr > 0.0))
        return 0.0;
    if (!(line.strength296 > 0.0) || !std::isfinite(line.strength296) || !(line.center > 0.0)
        || !(line.lowerEnergy >= 0.0)) {
        setErr(err, "谱线参数无效");
        return 0.0;
    }
    const double T = temperature_K;
    // 玻尔兹曼因子比值写成一个指数，避免两个很小的数相除
    const double boltz = std::exp(-kC2_cmK * line.lowerEnergy * (1.0 / T - 1.0 / kTref_K));
    // 受激辐射修正：1 − exp(−c2ν/T)，用 expm1 保持小量精度
    const double stim = std::expm1(-kC2_cmK * line.center / T) / std::expm1(-kC2_cmK * line.center / kTref_K);
    const double s = line.strength296 * qr * boltz * stim;
    if (!(s > 0.0) || !std::isfinite(s)) {
        setErr(err, "线强温度修正结果无效");
        return 0.0;
    }
    if (err)
        err->clear();
    return s;
}

LineParams lineParamsAt(const Species &sp, const Line &line, const Conditions &c)
{
    LineParams r;
    if (!(c.temperature_K > 0.0) || !std::isfinite(c.temperature_K)) {
        r.why = "温度必须大于 0";
        return r;
    }
    if (!(c.pressure_Pa > 0.0) || !std::isfinite(c.pressure_Pa)) {
        r.why = "压力必须大于 0";
        return r;
    }
    if (!(c.selfFraction >= 0.0 && c.selfFraction <= 1.0)) {
        r.why = "自身摩尔分数必须在 0～1 之间";
        return r;
    }
    r.strength = lineStrengthAt(sp, line, c.temperature_K, &r.why);
    if (!(r.strength > 0.0))
        return r;
    const double x = c.selfFraction;
    r.center = line.center + line.shiftAir * (c.pressure_Pa / kAtm_Pa);
    r.gammaD = voigt::dopplerHwhm(r.center, c.temperature_K, sp.massAmu);
    r.gammaL = voigt::lorentzHwhm(line.gammaAir, line.nAir, c.pressure_Pa * (1.0 - x), c.temperature_K)
        + voigt::lorentzHwhm(line.gammaSelf, line.nSelf, c.pressure_Pa * x, c.temperature_K);
    if (!(r.gammaD > 0.0) || !std::isfinite(r.gammaL)) {
        r.why = "多普勒或洛伦兹宽度无效（检查分子质量和展宽系数）";
        return r;
    }
    r.ok = true;
    return r;
}

double concentrationPpm(const Species &sp, const Line &line, double area_cm2, const Conditions &c, std::string *err)
{
    if (!std::isfinite(area_cm2)) {
        setErr(err, "积分面积无效");
        return 0.0;
    }
    const LineParams lp = lineParamsAt(sp, line, c);
    if (!lp.ok) {
        setErr(err, lp.why);
        return 0.0;
    }
    if (err)
        err->clear();
    return voigt::concentrationPpmFromArea(area_cm2, lp.strength, c.temperature_K, c.pressure_Pa);
}

} // namespace gas
} // namespace crds
