# 外部辅助设备：辅助传感器与激光扫描（S2.9a，核心库）

对应规格书 3.9（温压流速、气象、激光 DAC、激光关断）和 3.8-2（元数据全量记录），方案 `docs/design/004-s2-ni-pxie.md` 第 4 节。

接口方式（6363 的 AI/AO、串口、网口）还要等需方确认（方案 004 第 7 节第 4 条），所以先做**接口和仿真实现**：

| 子任务 | 内容 | 状态 |
|---|---|---|
| S2.9a | 接口、仿真实现、扫描步进器、元数据格式（本文） | 本 PR |
| S2.9b | NI-DAQmx 实现：6363 AO 输出扫描电压，AI 采温压流速 | 待开（依赖 PR #30） |
| S2.9c | 接入引擎和界面：扫描模式按实际电压给 `Record.wavenumber`；录制 / TDMS 写辅助量元数据；参数页配置通道 | 待开 |

代码在 `crds/src/acq/AuxDevices.{h,cpp}`（命名空间 `crds`），纯 C++17，不依赖 Qt 和 NI 库；测试为 ctest 里的 `crds_aux_tests`。

## 1. 辅助传感器 `IAuxSensor`

### 1.1 通道配置 `AuxChannelConfig`

| 字段 | 说明 |
|---|---|
| `name` | 元数据键名。只能用英文字母、数字、下划线，以字母开头，最长 64 字符，同一设备内不能重名 |
| `quantity` | 温度 / 压力 / 流速 / 湿度 / 风速 / 风向 / 其他 |
| `unit` | 为空时用默认单位：°C、kPa、L/min、%RH、m/s、°；“其他”没有默认单位 |
| `source` | 物理来源，例如 `Dev1/ai2`、`COM3`，由具体实现解释；仿真可为空 |
| `gain`、`offset` | 电压输入时的线性换算：值 = gain × 电压 + offset；gain 不能为 0 |
| `minValid`、`maxValid` | 合理范围（含端点），下限必须小于上限；读数超出时状态为“超范围” |

最多 64 个通道。校验错误会指出第几个通道、哪个字段，例如 `第 2 个辅助通道：通道 “p1”：合理范围下限必须小于上限`。

### 1.2 读取

`read()` 一次读全部通道，得到 `AuxSnapshot`（时间戳 + 每通道一条 `AuxReading`，顺序与配置一致）。两类失败分开：

- **设备层失败**（未打开、掉线）：`read()` 返回 false，`err` 写原因，输出不变。后续接入时按“采集中断”报警（规格书 3.11-3）
- **单个通道读不到**：`read()` 仍返回 true，该通道状态为“读取失败”、值为 NaN，其他通道照常

每条读数的状态：

| 状态 | 条件 |
|---|---|
| 正常 | 有限值，在合理范围内 |
| 超范围 | 有限值，超出 `[minValid, maxValid]`；`detail` 写读数和范围 |
| 读取失败 | NaN / Inf 或通道故障；值为 NaN |

### 1.3 元数据格式

`auxMetadata(snapshot)` 把快照转成键值对，供录制文件头、TDMS 属性、Excel 使用（S2.9c 接入）。每个通道 3 项：

| 键 | 值 |
|---|---|
| `aux.<name>` | 数值，`%.10g` 格式，小数点固定为 `.`（与区域设置无关）；读取失败时为空字符串 |
| `aux.<name>.unit` | 单位 |
| `aux.<name>.status` | `正常` / `超范围` / `读取失败` |

例：`aux.cell_temp = 25.5`、`aux.cell_temp.unit = °C`、`aux.cell_temp.status = 正常`。

### 1.4 仿真实现 `SimAuxSensor`

- 读数 = 名义值 + 正弦慢漂移 + 高斯噪声。名义值：温度 25 °C、压力 101.325 kPa、流速 1 L/min、湿度 45 %RH、风速 2 m/s、风向 180°（风向折到 [0, 360)）
- 漂移周期 600 s 起、各通道错开 37 s；同一种子、同一时间序列读数相同
- `setSimTime(t)` 固定仿真时间；不设置时每次读取前进 1 秒；时间戳 = 仿真时间 × 1000 ms
- 故障注入：`setFaultDeviceLost`（打开和读取都失败）、`setChannelFault(name)`（单通道读取失败）、`setForcedValue(name, v)`（固定读数，用于测超范围）

## 2. 激光控制 `ILaserControl` 与扫描 `LaserScanner`

### 2.1 激光控制

- `setVoltage(V)`：立即输出扫描电压。未打开、非有限值、超出硬件范围（`minVoltage()`～`maxVoltage()`，6363 AO 为 ±10 V）或设备失败时返回 false，**输出保持原值**
- `setEmission(on)`：激光出光开关（规格书 3.9-2 激光关断）
- `SimLaserControl`：仿真实现，`close()` 时自动关断激光；记录成功输出过的电压（最多 10 万条，超出丢最早的一半），故障注入 `setFaultDeviceLost`

### 2.2 扫描配置 `LaserScanConfig`

| 字段 | 说明 |
|---|---|
| `startVoltage`、`stopVoltage` | 起止电压，不能相同，可以反向（高 → 低） |
| `steps` | 点数 2～100000，等间隔，**第 0 点等于起点、最后一点精确等于终点** |
| `dwell_ms` | 每点停留时间 (0, 60000] ms，由调用方的定时器使用 |
| `wavenumberAt0V`、`wavenumberPerVolt` | 电压 → 波数线性标定：ν = ν₀ + k × V（cm⁻¹），k 不能为 0 |

### 2.3 扫描步进器

`LaserScanner` 不开线程，由调用方（S2.9c 接入引擎时为采集线程或定时器）每隔 `dwell_ms` 调一次 `next()`：

- `start(cfg)`：校验配置，检查起止电压都在设备输出范围内，再输出第 0 点；任何一步失败都不改变激光输出
- `next()`：前进一点；走完最后一点回到第 0 点，`cycle()` 加 1（对应 `Record.scanCycle`）；`index()` 对应 `Record.scanIndex`，`currentWavenumber()` 对应 `Record.wavenumber`
- 输出失败时**停止扫描**并返回 false，错误信息写明第几点和原因

## 3. 限制

- 只有仿真实现；6363 AI/AO 的实现（S2.9b）和引擎、界面接入（S2.9c）在后续子任务
- 电压 → 波数只支持线性标定；需要多项式或查表时再扩展
- 串口 / 网口设备（气象站、PLC、DG645）的协议等需方确认后再定
