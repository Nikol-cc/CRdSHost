# Excel（.xlsx）写入器

`crds/src/engine/Xlsx.{h,cpp}`（命名空间 `crds::xlsx`），对应规格书 3.11-3“Excel 导出（自写 xlsx 写入，不引入第三方库）”，路线图 S2.8a。纯 C++17，不依赖 Qt 和第三方库。

**当前只是核心库能力，还没接入界面**（结果表 / 分析看板的“导出 Excel”在后续子任务里接）。

## 1. 用法

```cpp
#include "engine/Xlsx.h"
using namespace crds::xlsx;

Workbook wb;
Sheet &s = wb.addSheet("浓度");
s.addHeader({"时间", "τ (µs)", "浓度 (ppm)"});   // 表头，加粗
s.setFrozenRows(1);                               // 冻结表头
s.setColumnWidth(0, 22);                          // 第 A 列宽 22 个字符
s.addRow({Cell::dateTime(unixSeconds), Cell::num(tau_us), Cell::num(ppm)});

std::string err;
if (!wb.save(u8"D:/数据/导出.xlsx", &err))       // UTF-8 路径
    /* 显示 err */;
```

`Workbook::serialize` 只生成字节不写文件，测试和以后的“导出到内存再上传”可用。

## 2. 文件结构

输出是 ECMA-376（Office Open XML）规定的最小合法包，ZIP 条目按下面的顺序写入：

| 条目 | 内容 |
|---|---|
| `[Content_Types].xml` | 各部件的内容类型 |
| `_rels/.rels` | 指向 `xl/workbook.xml` |
| `xl/workbook.xml` | 工作表列表（名称、`sheetId`、关系号 `rId1…rIdN`） |
| `xl/_rels/workbook.xml.rels` | `rId1…rIdN` → 各工作表，`rId(N+1)` → 样式，`rId(N+2)` → 共享字符串 |
| `xl/styles.xml` | 固定 3 种单元格格式（见下） |
| `xl/sharedStrings.xml` | 所有文本，相同文本只存一次 |
| `xl/worksheets/sheetK.xml` | 第 K 张工作表 |

样式（`Style` 枚举值就是 `cellXfs` 下标）：

| 值 | 名称 | 格式 |
|---|---|---|
| 0 | `Default` | 常规 |
| 1 | `Header` | 加粗 |
| 2 | `DateTime` | `yyyy-mm-dd hh:mm:ss.000`（自定义数字格式 164） |

ZIP：只用“存储”方式（不压缩），每个条目带 CRC-32；时间戳固定为 1980-01-01 00:00，同样内容生成的文件逐字节相同。条目名都是 ASCII，不需要 UTF-8 标志位。

## 3. 数据约定

- **数值**：用 `std::to_chars` 输出最短往返表示，与系统区域设置无关（德语等用逗号做小数点的系统也写成 `0.5`）
- **NaN / ±Inf**：Excel 没有对应的数值，写成**空单元格**（不是文本 "NaN"），在 Excel 里求平均等统计时会被自然跳过
- **日期时间**：`Cell::dateTime(unix 秒)` 存 Excel 序列日期（1900 日期系统，1970-01-01 = 25569，小数部分为一天内的时刻），显示到毫秒。按 UTC 存，需要本地时间的话调用方先加时区偏移
- **布尔**：`t="b"`，Excel 显示 TRUE / FALSE
- **文本**：必须是合法 UTF-8。XML 特殊字符转实体；XML 1.0 不允许的控制字符、回车（`\r`，否则会被 XML 解析归一成换行）、U+FFFE / U+FFFF 写成 OOXML 的 `_xHHHH_`；原文里本身就形如 `_xHHHH_` 的片段，把开头的下划线写成 `_x005F_`，Excel / LibreOffice 读回时得到原文。首尾有空白或含换行的文本带 `xml:space="preserve"`
- **空单元格**：不写；带非默认样式的空单元格写成 `<c r=".." s=".."/>`。整行为空的行不写 `<row>`
- **表名**：1～31 个字符（按 Unicode 字符计，汉字算 1 个），不含 `: \ / ? * [ ]` 和控制字符，不以单引号开头或结尾，不能是保留名 `History`；同一工作簿内不区分大小写不能重复（只对 ASCII 字母做大小写折叠）
- 第 1 张表默认选中；冻结行用 `pane ySplit`

## 4. 上限与错误

| 项目 | 上限 | 超出时 |
|---|---|---|
| 每张表行数 | 1 048 576 | 报错，指出表名和行数 |
| 每行列数 | 16 384（XFD） | 报错，指出表名和行号 |
| 单元格文本 | 32 767 个 UTF-16 码元（表情符号算 2 个） | 报错，指出表名和单元格（如 `B2`） |
| 列宽 | 0～255 个字符 | 报错 |
| 冻结行数 | 0 ≤ n < 1 048 576 | 报错 |
| 整个文件 | 4 GiB、65 535 个 ZIP 条目（不做 ZIP64） | 报错“请拆分导出” |

错误信息格式例：`工作表 "浓度"（第 1 个），单元格 C1：文本不是合法的 UTF-8`。

`save` 先在内存里完整生成并校验，**任何校验失败都不会打开目标文件**，已有文件保持不变（错误信息末尾带“未保存，原文件保持不变”）。写盘过程中出错（磁盘满等）时目标文件可能不完整，返回“写入文件失败”。

内存：整张表在内存里组装，峰值约为输出文件大小的 2～3 倍加上单元格数据本身。十万行级别的结果表没有问题；百万行级别的原始波形不应导出 Excel，原始数据用 TDMS（`docs/tdms.md`）。

## 5. 不支持

读取 xlsx、压缩（deflate）、公式、合并单元格、条件格式、图表、超链接、多种字体 / 颜色、1904 日期系统。需要时再加。

## 6. 验证

- ctest `crds_xlsx_tests`：列名、CRC-32 标准值、XML 转义、UTF-8 校验、表名规则、ZIP 结构（测试里自带与被测代码独立的 ZIP 解析器和逐位 CRC，核对本地头、中央目录、CRC）、工作表 XML 内容、共享字符串去重、各项上限与错误信息、中文路径保存、失败时原文件不变、输出可重复
- 本机核对（CI 不跑）：设置环境变量 `CRDS_XLSX_KEEP=1` 运行 `crds_xlsx_tests`，测试会保留示例文件并打印路径，然后：
  - 用 Excel 或 WPS 打开，确认两张表、表头加粗并冻结、日期时间显示到毫秒、NaN 处为空
  - 或用 Python：`python3 -c "import openpyxl; wb = openpyxl.load_workbook('路径'); print([list(r) for r in wb.active.iter_rows(values_only=True)])"`
  - 或 LibreOffice：`soffice --headless --convert-to csv 路径`
