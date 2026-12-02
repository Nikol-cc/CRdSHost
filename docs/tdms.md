# TDMS 文件读写（S2.4a）

代码：`crds/src/engine/Tdms.{h,cpp}`（命名空间 `crds::tdms`），纯 C++17，不依赖 Qt 和 NI 库。
测试：`crds/tests/tdms_tests.cpp`（`ctest` 里的 `crds_tdms_tests`）；中文路径：`crds/tests/tdms_path_tests.cpp`（`crds_tdms_path_tests`）。
规格书 3.8-1 要求原始波形存 TDMS；方案 004 第 5 节决定按 NI 公开的文件格式自写读写器。

## 1. 文件布局

TDMS 文件由若干**段**顺序组成，每段 = 28 字节段头 + 元数据（可省略）+ 原始数据。全部小端。

| 段头字段 | 字节 | 说明 |
|---|---|---|
| 标识 | 4 | `TDSm` |
| ToC | 4 | 位标志：`0x02` 有元数据，`0x04` 新对象列表，`0x08` 有原始数据，`0x20` 交错，`0x40` 大端，`0x80` DAQmx 原始格式 |
| 版本 | 4 | 4713 |
| 段剩余长度 | 8 | 元数据 + 原始数据的字节数；写入未完成时为 `0xFFFFFFFFFFFFFFFF` |
| 原始数据偏移 | 8 | 元数据的字节数 |

元数据：对象个数，然后每个对象依次为路径、原始数据索引、属性。

- 路径：根 `/`，组 `/'组名'`，通道 `/'组名'/'通道名'`；名字里的单引号写成两个单引号
- 原始数据索引：`0xFFFFFFFF` 本段没有数据；`0x00000000` 与上一段相同；否则为索引长度（数值类型 20），后跟数据类型、维度（固定为 1）、个数（uint64）
- 属性：名字、数据类型、值（字符串为 uint32 长度 + UTF-8 字节）

原始数据：按对象列表顺序，每个有数据的通道连续存放 `个数` 个值（非交错）；段剩余空间是这一块长度的整数倍时，表示重复了多块。

数据类型代码：int8 1、int16 2、int32 3、int64 4、uint8 5、uint16 6、uint32 7、uint64 8、float 9、double 10、字符串 0x20、bool 0x21、时间戳 0x44（16 字节：uint64 小数部分，单位 2⁻⁶⁴ 秒，再 int64 秒，自 1904-01-01 00:00:00 UTC 起）。

## 2. 写入器 `tdms::Writer`

```cpp
crds::tdms::Writer w;
w.open("run.tdms", &err);
w.setFileProperty("sample_id", std::string("S001"));
w.setWaveformProperties("raw", "signal", crds::tdms::Timestamp::fromUnixMs(t0Ms), dt, -preTrigger * dt, n);
w.writeSegment({{"raw", "signal", crds::tdms::DataType::Float, sig.data(), sig.size()},
                {"raw", "ttl",    crds::tdms::DataType::Float, ttl.data(), ttl.size()}}, &err);
w.close();
```

- 文件路径是 **UTF-8**（`Writer::open`、`readFile` 相同）：内部转成 `std::filesystem::path` 再打开，Windows 下中文目录和文件名可用（#50）。Qt 界面里用 `QString::toUtf8()` 传入，不要用 `toLocal8Bit()`
- 每次 `writeSegment` 写一个完整的段，段头里的长度一次写对，写完立即 `flush`；程序崩溃最多丢正在写的那一段
- 第一段写根、组、通道三级对象；之后通道列表、类型、个数与上一段相同且没有待写属性时，只写原始数据（ToC 只有 `0x08`），每条波形只多 28 字节开销
- 属性用 `setFileProperty / setGroupProperty / setChannelProperty` 设置，在下一段写入；`close()` 时还没写的属性补一个只有元数据的段
- 属性类型：int32、int64、uint32、uint64、double、string（UTF-8）、bool、时间戳
- 通道数据类型：int8–uint64、float、double（不写字符串通道）
- 通道第一次写入原始数据后数据类型固定（NI 格式规范 Raw Data 一节的要求）：之后用另一种类型写同一通道（包括隔了几段再出现），`writeSegment` 返回 false，整段不写任何字节。只设过属性、还没写过数据的通道不受限制；重新 `open` 新文件后重新计
- 元数据里带原始数据的通道严格按 `writeSegment` 传入的顺序排列（与原始数据的实际存放顺序一致），不受属性设置顺序影响
- 不写 `.tdms_index` 索引文件；LabVIEW / DIAdem 打开时会自动重建

### 属性约定

| 对象 | 属性 | 说明 |
|---|---|---|
| 通道 | `wf_start_time`（时间戳）、`wf_increment`（double，秒）、`wf_start_offset`（double，秒）、`wf_samples`（int32） | LabVIEW 波形属性，`setWaveformProperties` 一次设好；LabVIEW / DIAdem 据此显示时间轴 |
| 通道 | `unit_string` | 单位，例如 `V` |
| 文件 / 组 | 采集参数、腔长、平均次数、R² 阈值、温压流速等 | S2.4b 接引擎时按 `ResultWriter` 的元数据逐项写入 |

## 3. 读取器 `tdms::readFile`

```cpp
crds::tdms::File f;
if (!crds::tdms::readFile("run.tdms", &f, &err)) { /* err 说明原因 */ }
const crds::tdms::Channel *c = f.channel("raw", "signal");  // c->data 为 double
```

- 路径为 UTF-8，Windows 下中文路径可用；打不开时错误信息里是 UTF-8 原路径
- 支持：新对象列表和增量元数据、“与上一段相同”索引、无数据对象、交错 / 非交错、一段内多块、版本 4712 / 4713
- 数值通道统一转成 `double` 返回（int64 / uint64 超过 2⁵³ 会丢精度）
- 最后一段不完整（写入时断电，或段长为 `0xFFFFFFFFFFFFFFFF`）：读出其中完整的数据块，`File::truncated = true`
- 不支持时返回错误：大端、DAQmx 原始格式（`0x80`）、字符串通道数据、维度不为 1
- 坏文件（标识不对、长度越界、个数超出段长）返回错误，不崩溃，不会按坏的个数分配内存
- 一次读入整个文件；单个超大文件（GB 级）的流式读取留给 S2.7 离线批量分析

## 4. 与 NI 工具互通的验证

CI 里没有 NI 软件和 npTDMS，格式正确性在 CI 里靠“与按规范手工拼出的字节逐字节一致”和往返测试保证。和第三方工具的互通需要在装了它们的电脑上验证：

```bash
pip install npTDMS
build-crds/crds_tdms_example crds_example.tdms     # 写 3 段：raw/signal（float）、adc/codes（int16）
python3 crds/tools/tdms_check.py crds_example.tdms  # 最后一行打印 OK 即互通
```

有 LabVIEW / DIAdem / Excel TDM 插件的话，直接打开 `crds_example.tdms`，应看到组 `raw`、`adc`，`signal` 3000 点、时间轴间隔 0.1 µs。

## 5. 后续

- **S2.4b**：录制时把原始波形（和平均后波形）写成 TDMS，参数页加开关，元数据写进文件 / 组属性；文件关闭后设为只读（与 TXT 一致）
- **S2.7**：离线批量分析导入 TDMS
