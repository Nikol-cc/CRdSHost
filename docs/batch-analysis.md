# 离线批量分析（S2.7a，核心库）

对应规格书 3.6-4（离线批量分析：导入 TDMS / TXT，批量拟合、统计、导出），方案 `docs/design/004-s2-ni-pxie.md` 第 5、6 节 S2.7。

| 子任务 | 内容 | 状态 |
|---|---|---|
| S2.7a | 核心库：文件导入、批量拟合、筛选、分组统计、取消与进度、导出 Excel（本文） | 本 PR |
| S2.7b | 界面：选文件 / 文件夹、参数、进度条和取消、结果表、导出按钮（工作线程里调用 `runBatch`） | 待开（依赖 PR #30 合并） |

代码在 `crds/src/engine/BatchAnalysis.{h,cpp}`（命名空间 `crds::batch`），纯 C++17，不依赖 Qt；测试为 ctest 里的 `crds_batch_tests`。

## 1. 支持的文件

按扩展名区分（不区分大小写），其他扩展名报“不支持的文件类型”：

| 扩展名 | 内容 | 处理 |
|---|---|---|
| `.tdms` | 原始波形（第 2 节的约定） | 叠加平均 → 去毛刺 → 拟合区间 → 指数拟合 → R² 筛选 → τ0 反演 → 分组统计 |
| `.txt` | 工作台录制的拟合结果 `fit_*.txt` / `rejected_*.txt`（`ResultWriter` 写的格式） | 按本次 R² 门限重新筛选；给了 τ0 时重新反演；分组统计 |

工作台的 TXT 只存拟合结果，不存波形，所以 TXT 不能重新拟合，只能重新筛选和统计。分组统计文件 `stats_*.txt` 会被识别出来并报错（它没有逐条 τ）。

TXT 导入时逐行检查数值，任何一行不合格整个文件报错（带行号和列名），不影响其他文件：

- 整数列 `host_time_ms`、`seq`、`scan_cycle`、`scan_index`、`spikes`、`iterations`：必须是有限值且在类型范围内（`seq`、`scan_cycle` 不能为负；`scan_index` 为 −1 ～ 10⁹；`spikes`、`iterations` 为 0 ～ 2 147 483 647）
- 参与筛选、统计、分组的列 `tau_us`（> 0）、`R2`（≤ 1）、`SNR`、`alpha_cm-1`、`conc_ppm`、`wavenumber_cm-1`：必须是有限值，NaN / Inf 会污染均值和标准差
- 只用于显示的列 `tau_stderr_us`、`A_mV`、`B_mV`、`conc_kalman_ppm`、`reflectivity`、`loss` 允许 NaN / Inf，导出 Excel 时为空单元格

## 2. TDMS 原始波形约定

工作台录制时可另存原始波形 TDMS（S2.4b，`docs/tdms.md` 第 5 节），写入按下面的约定，批量分析按同一约定读取。工作台写的文件：“平均后波形”模式（文件属性 `raw_mode = averaged`）分析时 `averages` 填 1；“每条原始波形”模式（`raw_mode = raw`）按需要的条数平均。文件属性 `averages_applied` 是文件里每条波形已平均的条数：

- 组 `raw`、通道 `signal`：各条波形首尾相接（float 或 double，单位 V），每条点数相同
- `signal` 的通道属性（LabVIEW 波形属性，`tdms::Writer::setWaveformProperties` 一次写好）：

| 属性 | 含义 | 缺少时 |
|---|---|---|
| `wf_samples` | 每条波形点数 | 报错，可用参数 `recordLengthOverride` 手动指定 |
| `wf_increment` | 采样间隔 s | 报错，可用参数 `dtOverride_s` 手动指定 |
| `wf_start_offset` | 第 0 点相对触发的时间 = −preTrigger × dt | 触发位置按 0；可用 `preTriggerOverride` 指定 |
| `wf_start_time` | 第一条的时间 | 时间按 0（Excel 里留空） |

- 组 `raw` 下可选的“每条一个值”元数据通道，与波形一一对应：

| 通道 | 类型建议 | 缺少时 |
|---|---|---|
| `seq` | uint64 | 文件内序号 0、1、2… |
| `host_time_ms` | int64，ms since epoch | `wf_start_time` |
| `wavenumber` | double，cm⁻¹ | 0 |
| `scan_index` | int32，−1 为固定波长 | −1 |
| `scan_cycle` | uint64 | 0 |
| `config_version` | uint64 | 0 |

推荐写法：每条波形写一段，`signal` 一条 + 每个元数据通道 1 个值（测试 `writeSimTdms` 就是这样写的）。组名、通道名可在参数里改（`group`、`channel`）。

读取时的检查：

- 每条点数 32 ～ 4 194 304；采样率 1 kSa/s ～ 80 MSa/s；触发位置在 0 ～ 点数−17 之间
- 数据点数不是每条点数的整数倍：最后一条不完整，忽略，并在文件说明里写明
- 文件最后一段被截断（写入时断电）：读出完整部分，文件标记“截断”
- 元数据通道个数与波形条数不一致：文件不完整时按较少的算并说明；文件完整时报错
- 元数据值为 NaN / Inf 时按缺省值处理；有限但超出类型范围（如 `seq` 为负或 ≥ 1.8×10¹⁹、`scan_index` 不在 −1 ～ 10⁹）时报错，指出通道和第几个值
- 一次读入整个文件（`tdms::readFile`），内存约为文件大小的 2 倍（读成 double）加上转换后的 float 波形；处理过的波形随即释放。GB 级单文件的流式读取以后再做

## 3. 处理流程

`runBatch(files, params, cancel, progress)` 在调用线程里同步执行，依次处理各文件：

1. 校验参数（`validate(BatchParams)`），不合法时 `paramError` 非空，不处理任何文件
2. 每个 TDMS 文件：读入 → 按 `averages` 条做叠加平均（`Averager`，扫描点、触发位置、点数变化时不跨组平均，凑不满的条数写进说明）→ 每条平均后的波形调用 `analyzeWaveform`
3. `analyzeWaveform` 与引擎在线处理用同一组函数：`hampelFilter`（去毛刺）→ `detectFitWindow`（拟合区间）→ `fitExponential`（LM 指数拟合）→ `R² ≥ r2Threshold` 判有效 → τ0 > 0 时算反射率、吸收系数、单程损耗、浓度（`optics::*`）
4. 分组统计与引擎规则相同：只统计有效拟合；扫描点（`scan_index`、`scan_cycle`）变化时结束一组；固定波长每 `repeatGroups` 个有效拟合结束一组；文件结束时结束最后一组。分组不跨文件。卡尔曼浓度每个文件从头开始
5. 单个文件出错（打不开、格式不对、缺通道、缺属性）只记在该文件的结果里，继续处理下一个文件

参数 `BatchParams`：

| 字段 | 说明 |
|---|---|
| `proc` | 与工作台相同的 `ProcParams`：拟合区间、去毛刺、R² 门限、物理参数（τ0、腔长、样品、kPeak、`repeatGroups`）、卡尔曼 |
| `averages` | 叠加平均条数 1～500；文件里存的已是平均后波形时填 1 |
| `group` / `channel` | 波形所在的组和通道，默认 `raw` / `signal` |
| `dtOverride_s`、`preTriggerOverride`、`recordLengthOverride` | 文件缺属性或属性不对时手动指定 |

### 取消和进度

- `cancel`（`std::atomic<bool>*`）置 true 后，在下一条处停止；已得到的结果保留，当前文件说明里写“已取消：只处理了前 N 条”，之后的文件标为“未处理”，`summary.cancelled = true`
- `progress` 在每个文件开始时调用一次（`done = 0`），之后每处理一条调用一次（`done` / `total` 为当前文件的条数）。回调在调用线程里执行；界面接入时由工作线程转发到界面线程

### 错误信息

- 文件级：`文件 “a.tdms”：缺少波形通道 raw/signal`、`文件 “fit_1.txt”：第 7 行：列 tau_us 不是数值` 等
- 单条拟合失败：结果行 `fitOk = false`，`why` 形如 `第 3 条：信号幅值过低（可能通道断路或光路失锁）`

## 4. 结果

`BatchResult`：

- `rows`：每条一行（文件序号、文件内序号、`FitRow` 全部字段、是否拟合成功、失败原因）
- `groups`：分组统计（文件序号 + `GroupRow`）
- `files`：每个文件的状态（完成 / 失败 / 未处理）、错误或说明、原始条数、分析条数、有效 / R² 剔除 / 拟合失败条数
- `summary`：文件和条数合计；有效拟合的 τ、α、浓度均值和标准差，R²、SNR 均值

## 5. 导出 Excel

`exportXlsx(result, params, path)` 用 `crds::xlsx` 写入器生成四张表：

| 表 | 内容 |
|---|---|
| 拟合结果 | 文件编号、文件（完整路径）、序号、波形序列号、时间、波数、扫描周期 / 点、τ、τ 标准误、A、B、R²、SNR、有效、α、浓度、卡尔曼浓度、反射率、单程损耗、去毛刺点数、迭代次数、说明；拟合失败的行数值留空、说明写原因 |
| 分组统计 | 文件编号、文件（完整路径）、时间、扫描周期 / 点、波数、n、τ 均值 / 标准差 / 方差、α 均值 / 标准差 |
| 文件 | 文件编号、路径、类型、状态、条数、说明或错误 |
| 汇总 | 合计、均值，以及本次使用的 R² 门限、τ0、腔长、kPeak、平均条数、分组大小 |

三张表的“文件编号”从 1 起、相互对应。结果文件按日期 / 样品分目录保存、文件名只有时分秒，不同目录下出现同名文件是正常情况，所以结果表写完整路径而不是文件名。

先在内存里完整生成并校验，失败时不碰目标文件；结果超过 Excel 单表 1 048 575 行时报错，提示分批导出。路径按 UTF-8 处理，Windows 中文路径可用。

## 6. 限制

- 所有路径参数（TDMS、TXT、导出的 Excel）都按 UTF-8 处理，Windows 下中文路径可用（TDMS 读写器的中文路径问题已在 #50 修复）。界面接入时用 `QString::toUtf8()` 传路径，不要用 `toLocal8Bit()`
- TXT 只能重新筛选和统计，不能重新拟合（TXT 不存波形）
- 波长扫描模式的 Voigt 拟合 / 积分面积浓度（`crds::voigt`）还没接进批量分析；等 S2.5b-2 把标定库接入引擎后，批量分析按同样方式接入
- 单文件一次读入内存，不支持流式读取 GB 级文件
- 不开线程，界面接入（S2.7b）时由调用方放到工作线程
