# 气体标定库（S2.5b-1）

规格书 3.6-3 要求内置气体标定库（JSON：谱线中心、线强、展宽系数），用积分面积算浓度。代码在 `crds/src/algo/GasLibrary.{h,cpp}`（命名空间 `crds::gas`），JSON 读写在 `crds/src/algo/Json.{h,cpp}`（命名空间 `crds::json`）。纯 C++17，不依赖 Qt 和第三方库。

**当前只是核心库能力，还没接入引擎和界面**（S2.5b-2 接入：参数页选气体和谱线、导入标定库文件）。仓库里的 `crds/data/gas_library.example.json` 只是格式示例，**数值不是标定值，不能用于测量**；正式谱线参数等需方提供（方案 004 第 7 节第 5 项）。

## 1. 文件格式

UTF-8 编码的 JSON（可以带 BOM），参数取 HITRAN 约定：

```json
{
  "format": "crds-gas-library",
  "version": 1,
  "note": "说明文字（可选）",
  "species": [
    {
      "name": "CH4",
      "mass_amu": 16.0313,
      "partition": {"type": "power", "exponent": 1.5},
      "note": "（可选）",
      "lines": [
        {
          "id": "L1",
          "center_cm": 6046.9636,
          "strength_296": 1.5e-21,
          "lower_energy_cm": 104.77,
          "gamma_air": 0.06,
          "n_air": 0.75,
          "gamma_self": 0.078,
          "n_self": 0.75,
          "shift_air": -0.008,
          "note": "（可选）"
        }
      ]
    }
  ]
}
```

| 位置 | 字段 | 必填 | 单位 / 取值 | 说明 |
|---|---|---|---|---|
| 顶层 | `format` | 否 | `"crds-gas-library"` | 写了就必须是这个值 |
| 顶层 | `version` | 是 | `1` | 文件格式版本 |
| 顶层 | `species` | 是 | 数组，至少 1 种 | 气体列表 |
| 气体 | `name` | 是 | 非空，库内唯一 | 气体名 |
| 气体 | `mass_amu` | 是 | amu，> 0 | 分子质量（算多普勒宽度；用主同位素体的质量） |
| 气体 | `partition` | 是 | 见下 | 配分函数 Q(T) |
| 气体 | `lines` | 是 | 数组，至少 1 条 | 谱线 |
| 谱线 | `id` | 是 | 非空，同一气体内唯一 | 谱线编号（不同气体可以同名） |
| 谱线 | `center_cm` | 是 | cm⁻¹，> 0 | 线中心 ν0（零压） |
| 谱线 | `strength_296` | 是 | cm/molecule，> 0 | 296 K 线强 S0 |
| 谱线 | `lower_energy_cm` | 是 | cm⁻¹，≥ 0 | 低态能量 E'' |
| 谱线 | `gamma_air` | 是 | cm⁻¹/atm，≥ 0 | 空气展宽 HWHM 系数（296 K） |
| 谱线 | `n_air` | 是 | −5～5 | 空气展宽温度指数 |
| 谱线 | `gamma_self` | 否 | cm⁻¹/atm，≥ 0 | 自展宽 HWHM 系数，缺省等于 `gamma_air` |
| 谱线 | `n_self` | 否 | −5～5 | 自展宽温度指数，缺省等于 `n_air` |
| 谱线 | `shift_air` | 否 | cm⁻¹/atm，−1～1 | 空气压力频移，缺省 0 |

配分函数两种写法：

- 幂律 `{"type": "power", "exponent": q}`：Q(T) ∝ T^q，q 在 0～10 之间。线形分子约 1，非线形分子约 1.5（只计转动，忽略振动激发；温度偏离 296 K 越远误差越大）
- 查表 `{"type": "table", "points": [[T1, Q1], [T2, Q2], ...]}`：至少 2 个点，温度严格递增，Q > 0，温度范围必须包含 296 K；按温度线性插值。可以填 HITRAN TIPS 的值，精度更高。超出表格温度范围时计算报错，不外推

读入时逐项校验，出错信息指出位置，例如 `气体 "CH4"（第 1 种）谱线 "L1"（第 2 条）：strength_296 必须是大于 0 的有限数`；JSON 语法错误给出行号和列号。**不认识的字段不报错**，作为警告返回（方便新版本的文件在旧程序里打开）。

## 2. 公式

T 为测量温度（K），p 为压力，T0 = 296 K，c2 = hc/kB = 1.438776877 cm·K，x 为待测气体自身的摩尔分数（ppm 级时取 0）。

线强温度修正（HITRAN）：

S(T) = S0 · Q(T0)/Q(T) · exp(−c2·E''/T) / exp(−c2·E''/T0) · [1 − exp(−c2·ν0/T)] / [1 − exp(−c2·ν0/T0)]

谱线参数（`gas::lineParamsAt`）：

- 线中心：ν = ν0 + δair · p/atm
- 多普勒 HWHM：γD = `voigt::dopplerHwhm(ν, T, mass_amu)`
- 洛伦兹 HWHM：γL = p/atm · [(1 − x)·γair·(T0/T)^nair + x·γself·(T0/T)^nself]

浓度（`gas::concentrationPpm`）：先算 S(T)，再调 `voigt::concentrationPpmFromArea(A, S(T), T, p)`，即 N = A / S(T)，ppm = N / (p/kBT) × 10⁶。

典型用法：

```cpp
gas::Library lib;
std::string err;
std::vector<std::string> warnings;
if (!gas::loadLibrary(path, &lib, &err, &warnings)) { /* 显示 err */ }
const gas::Species *sp = lib.find("CH4");
const gas::Line *ln = sp ? sp->line("L1") : nullptr;
gas::Conditions c;
c.temperature_K = 310.0;
c.pressure_Pa = 50662.5;
const gas::LineParams lp = gas::lineParamsAt(*sp, *ln, c);   // γD 可直接作为拟合的固定值
voigt::VoigtFitOptions o;
o.fixGammaD = true;
o.gammaD = lp.gammaD;
const voigt::VoigtFitResult r = voigt::fitVoigt(nu, alpha, n, o);
const double ppm = gas::concentrationPpm(*sp, *ln, r.area, c, &err);
```

## 3. JSON 解析器

`crds::json` 是为配置文件写的最小实现：

- RFC 8259 语法；字符串必须是合法 UTF-8，支持全部转义和 `\uXXXX`（含代理对）
- 数字按 JSON 语法严格检查（不允许前导零、`+1`、`.5`、`NaN`、`Infinity`）；溢出报错，下溢为 0
- 数字的读写用 `std::from_chars` / `std::to_chars`，**与系统区域设置无关**（德语等以逗号作小数点的系统上结果不变）；输出为能精确往返的最短表示
- 对象里的键重复视为错误；成员保持文件中的顺序；嵌套深度上限 64；跳过开头的 UTF-8 BOM
- 错误信息：`第 L 行第 C 列：原因`（列按 UTF-8 字符计）

## 4. 限制

- 每种气体只有一个分子质量和一个配分函数（不区分同位素体）；同位素丰度请折算进线强
- 压力频移不做温度修正
- 线强温度修正只用于单条谱线；多条谱线同时拟合不在本任务范围
- 文件上限 16 MiB（读写都检查）：保存时先序列化，带缩进的输出超过上限就报错、不覆盖原文件

## 5. 测试

ctest 里的 `crds_gas_tests`（`crds/tests/gas_tests.cpp`）：

- JSON：合法文档、转义与代理对、数字极值与下溢、38 种非法输入（每种检查错误原因和行列号）、嵌套深度、序列化往返（2000 个随机数精确往返）、区域设置无关
- 标定库：示例文件读入、`toJson` → `parseLibrary` 往返、中文路径读写、BOM、覆盖写、序列化后超过 16 MiB 时拒绝保存且原文件不变；22 种字段错误逐一检查错误位置；未知字段给警告
- 线强：296 K 等于库里的值；与 Python 按同一公式算出的参考值对照（相对误差 ≤ 1e-12）；幂律与查表两种配分函数；超出表格范围报错
- 谱线参数：频移、γD、γL（含自展宽加权）与 Voigt 模块一致；非法条件报错
- 端到端：按示例库在 310 K、0.5 atm 合成 2 ppm 吸收谱（加 0.5% 噪声）→ 固定 γD 拟合 → `concentrationPpm`，误差 < 1%；不做线强温度修正时误差 > 3%（证明修正生效）
