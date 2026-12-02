// 气体标定库：谱线参数（JSON）、线强温度修正、按温压换算谱线参数与浓度
// （规格书 3.6-3；方案 004 S2.5b）。纯 C++17，不依赖 Qt 和第三方库。
// 文件格式、公式、单位和限制见 docs/gas-library.md。
//
// 单位约定（与 Voigt.h 一致，参数取 HITRAN 约定）：
// 波数 cm⁻¹；线强 S 为 cm/molecule，参考温度 296 K；低态能量 E'' 为 cm⁻¹；
// 展宽系数 γ 为 cm⁻¹/atm（HWHM，296 K）；压力频移 δ 为 cm⁻¹/atm；温度 K；压力 Pa
#pragma once

#include <string>
#include <utility>
#include <vector>

namespace crds {
namespace gas {

constexpr double kTref_K = 296.0;                  // 线强、展宽系数的参考温度（HITRAN）
constexpr double kC2_cmK = 1.438776877;           // 第二辐射常数 c2 = hc/kB，cm·K（CODATA 2018）
constexpr int kFormatVersion = 1;
constexpr const char *kFormatName = "crds-gas-library";

// 配分函数 Q(T)：线强温度修正只用到比值 Q(Tref)/Q(T)
struct Partition {
    enum class Kind { PowerLaw, Table };
    Kind kind = Kind::PowerLaw;
    double exponent = 1.0;                            // PowerLaw：Q ∝ T^exponent（线形分子约 1，非线形约 1.5）
    std::vector<std::pair<double, double>> points;    // Table：(T/K, Q)，T 严格递增，按 T 线性插值

    bool operator==(const Partition &o) const;
    bool operator!=(const Partition &o) const { return !(*this == o); }
};

struct Line {
    std::string id;               // 谱线编号（同一气体内唯一）
    double center = 0.0;          // 线中心 ν0，cm⁻¹（真空、零压）
    double strength296 = 0.0;     // 296 K 线强 S0，cm/molecule
    double lowerEnergy = 0.0;     // 低态能量 E''，cm⁻¹
    double gammaAir = 0.0;        // 空气展宽 HWHM 系数，cm⁻¹/atm
    double nAir = 0.75;           // 空气展宽温度指数
    double gammaSelf = 0.0;       // 自展宽 HWHM 系数，cm⁻¹/atm
    double nSelf = 0.75;          // 自展宽温度指数
    double shiftAir = 0.0;        // 空气压力频移，cm⁻¹/atm
    std::string note;

    bool operator==(const Line &o) const;
    bool operator!=(const Line &o) const { return !(*this == o); }
};

struct Species {
    std::string name;             // 气体名（库内唯一），例如 "CH4"
    double massAmu = 0.0;         // 分子质量，amu（算多普勒宽度）
    Partition partition;
    std::vector<Line> lines;
    std::string note;

    const Line *line(const std::string &id) const;
    bool operator==(const Species &o) const;
    bool operator!=(const Species &o) const { return !(*this == o); }
};

struct Library {
    int version = kFormatVersion;
    std::string note;
    std::vector<Species> species;

    const Species *find(const std::string &name) const;
    bool operator==(const Library &o) const;
    bool operator!=(const Library &o) const { return !(*this == o); }
};

// ---- 读写 ----

// 解析 JSON 文本并逐项校验。失败返回 false，err 指出位置（第几种气体、第几条谱线、哪个字段）。
// 不认识的字段不报错，写入 warnings（可为 nullptr），方便新版本文件在旧程序里打开
bool parseLibrary(const std::string &text, Library *out, std::string *err,
                  std::vector<std::string> *warnings = nullptr);

// 校验内存中的库（parseLibrary 内部也调用）
bool validateLibrary(const Library &lib, std::string *err);

// 序列化为 JSON（缩进 2 格，所有字段都写出）
std::string toJson(const Library &lib);

// 文件读写，path 为 UTF-8（Windows 上可含中文）。文件上限 16 MiB
bool loadLibrary(const std::string &path, Library *out, std::string *err,
                 std::vector<std::string> *warnings = nullptr);
bool saveLibrary(const std::string &path, const Library &lib, std::string *err);

// ---- 计算 ----

// 配分函数比值 Q(296 K)/Q(T)。T 非法或超出表格范围返回 0 并写 err
double partitionRatio(const Partition &q, double temperature_K, std::string *err = nullptr);

// 线强温度修正（HITRAN）：
// S(T) = S0 · Q(T0)/Q(T) · exp(−c2·E''/T) / exp(−c2·E''/T0) · [1 − exp(−c2·ν0/T)] / [1 − exp(−c2·ν0/T0)]
// 失败返回 0 并写 err
double lineStrengthAt(const Species &sp, const Line &line, double temperature_K, std::string *err = nullptr);

// 测量条件
struct Conditions {
    double temperature_K = kTref_K;
    double pressure_Pa = 101325.0;
    double selfFraction = 0.0;  // 待测气体自身的摩尔分数（0～1）；ppm 级可取 0
};

// 某条谱线在给定条件下的 Voigt 参数
struct LineParams {
    bool ok = false;
    double center = 0.0;      // 压力频移后的线中心 ν0 + δ·p/atm
    double strength = 0.0;    // S(T)，cm/molecule
    double gammaD = 0.0;      // 多普勒 HWHM
    double gammaL = 0.0;      // 洛伦兹 HWHM：p/atm · [(1−x)·γair·(T0/T)^nair + x·γself·(T0/T)^nself]
    std::string why;
};

LineParams lineParamsAt(const Species &sp, const Line &line, const Conditions &c);

// 积分面积（cm⁻²）→ 浓度（ppm）：用 S(T) 调 voigt::concentrationPpmFromArea。失败返回 0 并写 err
double concentrationPpm(const Species &sp, const Line &line, double area_cm2, const Conditions &c,
                        std::string *err = nullptr);

} // namespace gas
} // namespace crds
