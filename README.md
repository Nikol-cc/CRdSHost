# CRdS 上位机（CRdSHost）

基于 C++ / Qt 的 CRdS 设备上位机，走以太网 TCP/UDP，第一版做两件事：**实时数据监控曲线**和**日志采集与导出**。

CRdS 正式协议还没定，现在用的是一个**占位协议 v0**（格式见下文），通信、界面、录制都已经和协议解耦，协议定了只需要换掉解析层。

## 编译

需要 Qt 5.15+ 或 Qt 6.x（Widgets、Network 模块），CMake 3.16+，支持 C++17 的编译器。

```bash
cmake -B build -DCMAKE_PREFIX_PATH=/path/to/Qt/6.x/gcc_64     # Windows 例: C:/Qt/6.7.2/msvc2019_64
cmake --build build --config Release
```

也可以直接用 Qt Creator 打开 `CMakeLists.txt`。Windows 下发布时用 `windeployqt CRdSHost.exe` 拷贝依赖。

### 单元测试

`core/`、`protocol/` 编成静态库 `host_core`（只依赖 QtCore），`link/` 编成 `host_link`（依赖 QtNetwork），主程序链接它们。`tests/` 下是基于 Qt Test 的单元测试（需要 Qt 的 Test 模块，Qt 安装默认自带），和 `crds/tests` 的核心测试一起由 ctest 运行：

```bash
cmake --build build
ctest --test-dir build --output-on-failure
```

CMake 选项 `CRDS_BUILD_TESTS`（默认 ON）关闭后不编译测试，也不需要 Test 模块。

### 本机没装 Qt：用 GitHub Actions 出可执行文件

工程自带 `.github/workflows/build.yml`，推到 GitHub 后自动编译：

- 每次 push：在仓库 **Actions** 页面对应运行的 **Artifacts** 里下载 `CRdSHost-windows-x64`，解压后双击 `CRdSHost.exe` 即可运行（Qt 库和 VC 运行库已打包，无需安装 Qt）
- 推送 `v*` 标签（如 `git tag v0.1.0 && git push --tags`）：额外在 **Releases** 里发布 `CRdSHost-windows-x64.zip`
- Linux 任务同时编译一次，可作为编译检查

## 不接设备先跑起来

`tools/crds_sim.py` 是一个设备模拟器，只依赖 Python 标准库：

```bash
python3 tools/crds_sim.py                       # TCP 服务端，端口 9000，5 通道 200Hz
python3 tools/crds_sim.py --rate 1000 --channels 8 --garbage 0.02   # 加垃圾字节/坏 CRC，测重同步
python3 tools/crds_sim.py --udp --port 9000 --host 127.0.0.1 --host-port 9001
```

上位机里选"TCP 客户端"，地址 `127.0.0.1`，端口 `9000`，点连接即可看到曲线和日志。

## 功能

- **连接**：TCP 客户端（断线 2 秒自动重连、3 秒连接超时）或 UDP（绑定本地端口 ⇄ 设备 IP:端口）；每秒发一次心跳
  - 连接失败时的界面行为：UDP 设备地址不是 IP、本地端口被占用等“打开即失败、不会再重试”的情况，按钮自动恢复为“连接”、输入框重新可编辑，状态栏红字显示原因，日志里有错误详情；TCP 连不上（拒绝、超时）或中途断开时，按钮保持“断开”，后台持续自动重连，点“断开”才停止
  - 设备无响应：连接后 5 秒没有收到任何合法帧（数据、日志、心跳都算），日志记一条警告“设备无响应（5 秒未收到有效数据）”，状态栏连接状态变橙色并显示“（无数据）”；同一次无响应只告警一次；恢复收数后记一条“设备数据恢复”，状态栏恢复。TCP 下持续 15 秒无数据会主动断开，并按上面的规则自动重连；UDP 只提示不断开
- **实时曲线**：多通道、勾选显示、通道改名；滚轮缩放时间窗口，拖动平移（自动暂停），双击回到实时；悬停显示十字线和各通道数值；Y 轴可自动或手动；点数多时按像素列做 min/max 抽稀，长窗口也流畅
- **日志**：设备日志和上位机自身事件（连接、协议错误等）放在同一张表里，按级别 / 来源 / 关键字过滤，导出当前筛选结果为 CSV 或 TXT
- **录制**：一键开始/停止，数据存 `data_时间.csv`，日志存 `log_时间.txt`（UTF-8 带 BOM，Excel 打开中文不乱码），每秒刷盘
- **原始报文**：收发十六进制视图，可手动发送十六进制数据，方便和下位机联调
- 状态栏：连接状态、接收字节数、帧率、错误帧数、录制状态；常用设置保存在 QSettings

## CRdS 采集与分析工作台（crds/）

`crds/` 是 CRDS 采集与分析子工程，随主工程一起编译出独立程序 `CRdSWorkbench`：硬件自检、虚拟示波器、分析看板、离线分析、参数设置、空腔标定、录制、报警。不接硬件时用内置的仿真采集卡即可运行。

- **采集卡**：参数页“采集卡”一组选“仿真卡”或“NI-DAQmx（PCIe-6363 样机）”。NI 卡按序列号选卡（空 = 第一张卡），“查找设备”列出本机的 NI-DAQmx 设备；更换在下一次“硬件自检”“开始采集”或“录制”时生效，失败时弹窗说明原因并继续用原来的卡；录制中不能更换采集卡
- **驱动要求**：使用 NI 卡需要本机安装 NI-DAQmx 驱动。驱动库（Windows `nicaiu.dll`，Linux `libnidaqmx.so`）在运行时按需加载，编译时不需要；没装驱动时只能用仿真卡，选 NI 卡会提示无法加载驱动库
- **空腔 τ0**：真实采集卡的标定值与标定时的那张卡绑定，换到另一张卡会清零，需要重新做空腔标定；未标定时不计算吸收系数、损耗和浓度
- **报警（S2.8b-2a）**：浓度超限、光路失锁、采集中断三类，工具栏有报警灯（未确认时闪烁并每秒响一次）、“确认报警”“复位报警”按钮，每类报警一个弹窗，报警和恢复写进系统日志；参数页“报警（声光 + 弹窗）”一组设置，点“应用参数”生效。见下文“报警判定与定时备份”

编译方式、界面使用步骤和各项行为的详细说明见 [`crds/INTEGRATION.md`](crds/INTEGRATION.md)。

## 代码结构

```
src/
  core/Types.h                数据帧 DataFrame、日志 LogEntry（与协议无关）
  core/DataStore.*            曲线数据环形缓存（每通道默认 20 万点）
  core/Recorder.*             CSV / TXT 录制
  protocol/IProtocol.h        协议接口：feed(字节) -> dataFrame / logEntry / frameError 信号
  protocol/PlaceholderProtocol.*  占位协议 v0 实现（拆包、粘包、CRC 校验）
  protocol/Crc16.h            CRC16-Modbus
  link/DeviceLink.*           TCP/UDP 收发、重连、心跳、设备无响应检测（dataStall），运行在独立线程；打开失败且不再重试时发 linkClosed
  ui/MainWindow.*             主界面，界面刷新按 30fps 批量进行
  ui/PlotWidget.*             纯 QPainter 实时曲线控件（不依赖 Qt Charts / QCustomPlot）
  ui/LogModel.*               日志表模型与过滤
tests/tst_*.cpp               Qt Test 单元测试（ctest 运行）
tools/crds_sim.py             设备模拟器
```

构建目标：`host_core`（core + protocol，静态库）→ `host_link`（link，静态库）→ `CRdSHost`（ui + main）。

线程模型：`DeviceLink` 和协议对象都在工作线程里，收到数据后直接解析，解析结果通过队列信号进入界面线程；界面线程把日志、报文先缓存，再由 33ms 定时器批量刷新，高频数据不会卡住界面。

## 占位协议 v0

```
AA 55 | CMD(1) | LEN(2, 小端) | PAYLOAD(LEN) | CRC16(2, 小端)
```

- CRC16-Modbus（多项式 0xA001，初值 0xFFFF），覆盖 CMD、LEN、PAYLOAD
- LEN 最大 4096；所有多字节字段小端

| CMD | 方向 | 负载 |
|---|---|---|
| 0x01 数据 | 设备→上位机 | `u32 设备时间(ms)` + `u8 通道数 N` + `N × float32` |
| 0x02 日志 | 设备→上位机 | `u8 级别(0 DEBUG / 1 INFO / 2 WARN / 3 ERROR)` + UTF-8 文本 |
| 0x10 心跳 | 双向 | 无，例: `AA 55 10 00 00 70 05` |

曲线横轴用设备时间戳的增量（点间距真实，不受 TCP 批量到达影响）；设备时间跳变超过 60 秒（如设备重启）时以本机时间重新对齐。

## 换成 CRdS 正式协议

1. 新建 `src/protocol/CrdsProtocol.h/.cpp`，继承 `IProtocol`，实现 `feed()` / `reset()` / `name()`，需要心跳就实现 `encodeHeartbeat()`
2. 在 `feed()` 里把报文解析成 `DataFrame`（数据）或 `LogEntry`（日志）后 `emit`，每个合法帧还要 `emit frameReceived(cmd)`（设备无响应检测靠它），异常时 `emit frameError(...)`
3. 在 `MainWindow.cpp` 里把 `new PlaceholderProtocol` 换成 `new CrdsProtocol`，并加到 `CMakeLists.txt` 的 `host_core` 源文件列表
4. 同步修改 `tools/crds_sim.py` 的组帧函数，继续用模拟器测试

如果正式协议的数据不是"一帧多通道浮点"，比如不同命令带不同数据项，可以在协议层把各数据项映射到固定通道号，界面不用改。

## TDMS 文件读写（crds 核心库）

`crds/src/engine/Tdms.{h,cpp}`（命名空间 `crds::tdms`）按 NI 公开的 TDMS 文件格式自写了写入器 `tdms::Writer` 和读取器 `tdms::readFile`，纯 C++17，不依赖 Qt 和 NI 库，用于按规格要求把原始波形存成 TDMS。

- 写入：按段追加，每段写完立即刷盘；支持文件 / 组 / 通道属性、LabVIEW 波形属性（`wf_start_time` 等）、int8–uint64 / float / double 通道
- 读取：数值通道统一读成 `double`；截断文件读出完整部分；坏文件返回错误不崩溃
- **录制原始波形（S2.4b）**：参数页“数据存储”里选“原始波形 TDMS”（不保存 / 平均后波形 / 每条原始波形）后，录制时在 TXT 结果同目录另写 `raw_<时间>.tdms`（`crds/src/engine/RawTdms.{h,cpp}`），按离线批量分析的约定写入，可直接导入重新分析；波形形状或平均次数变化、超过单文件上限时自动分卷，停止录制后设为只读。见 `docs/tdms.md` 第 5 节，测试为 `crds_rawtdms_tests`
- 格式说明、属性约定、限制和与 npTDMS / LabVIEW 的互通验证方法见 [`docs/tdms.md`](docs/tdms.md)；测试为 ctest 里的 `crds_tdms_tests`

## Voigt 拟合与积分面积浓度（crds 核心库）

`crds/src/algo/Voigt.{h,cpp}`（命名空间 `crds::voigt`）是波长扫描模式下的谱线分析算法，纯 C++17，不依赖 Qt 和第三方库：

- Voigt 线型：Humliček W4 近似（相对精度约 1e-4），面积归一化；多普勒 / 压力展宽半宽由温度、分子质量、压力算出
- Voigt 拟合：Levenberg–Marquardt 拟合积分面积、线中心、多普勒和洛伦兹半宽（可固定）、常数或线性基线，给出面积和线中心的标准误
- 多周期谱线拼接：多个扫描周期的 (ν, α) 按等宽频率格合并平均
- 积分面积算浓度：N = A / S，浓度 = N / N_总 × 10⁶（ppm），S 取测量温度下的线强
- **当前只是核心库能力，还没接入引擎和界面**；测量温度下的线强由下面的气体标定库给出
- 公式、单位和限制见 [`docs/voigt.md`](docs/voigt.md)；测试为 ctest 里的 `crds_voigt_tests`

## 气体标定库（crds 核心库）

`crds/src/algo/GasLibrary.{h,cpp}`（命名空间 `crds::gas`）读写 JSON 格式的气体标定库，并把谱线参数换算到测量条件，纯 C++17，不依赖 Qt 和第三方库（JSON 解析器自写，在 `crds/src/algo/Json.{h,cpp}`）：

- 标定库：气体（名称、分子质量、配分函数）→ 谱线（中心、296 K 线强、低态能量、空气 / 自展宽及温度指数、压力频移），参数取 HITRAN 约定；读入时逐项校验，错误信息指出第几种气体、第几条谱线、哪个字段，JSON 语法错误给出行列号；支持 UTF-8 BOM 和中文路径
- 线强温度修正：S(T) 按 HITRAN 公式（配分函数比、低态玻尔兹曼因子、受激辐射项），配分函数可用幂律或温度表
- 按温度、压力、自身摩尔分数算线中心（含压力频移）、多普勒和洛伦兹半宽，可直接作为 Voigt 拟合的固定值或初值；积分面积直接算 ppm
- `crds/data/gas_library.example.json` 只是格式示例，**数值不是标定值，不能用于测量**；正式谱线参数等需方提供
- **当前只是核心库能力，还没接入引擎和界面**（S2.5b-2 接入）
- 文件格式、公式和限制见 [`docs/gas-library.md`](docs/gas-library.md)；测试为 ctest 里的 `crds_gas_tests`

## Excel 导出（crds 核心库）

`crds/src/engine/Xlsx.{h,cpp}`（命名空间 `crds::xlsx`）自写 .xlsx 写入器（ZIP 存储方式 + SpreadsheetML），纯 C++17，不依赖 Qt 和第三方库：

- 工作簿 → 工作表（表名、列宽、冻结表头）→ 单元格（数值、文本、布尔、日期时间；表头加粗）；相同文本只存一次
- 数值输出与区域设置无关；NaN / ±Inf 写成空单元格；日期时间显示到毫秒
- 表名规则、行列上限（1048576 × 16384）、单元格文本长度、UTF-8 合法性都先校验，错误信息指出哪张表、哪个单元格；校验失败不碰目标文件；支持中文路径
- 同样内容生成的文件逐字节相同；不支持读取、压缩、公式、合并单元格、图表
- **当前只是核心库能力，还没接入界面**（结果表 / 分析看板的“导出 Excel”在后续子任务里接）
- 格式约定、上限和本机用 Excel / openpyxl / LibreOffice 核对的方法见 [`docs/xlsx.md`](docs/xlsx.md)；测试为 ctest 里的 `crds_xlsx_tests`

## 外部辅助设备：辅助传感器与激光扫描（crds 核心库）

`crds/src/acq/AuxDevices.{h,cpp}`（命名空间 `crds`）定义温压流速、气象等辅助测量和激光扫描电压、激光关断的接口，并给出仿真实现，纯 C++17，不依赖 Qt 和 NI 库：

- `IAuxSensor`：按通道配置（名称、物理量、单位、换算系数、合理范围）读一次快照；设备掉线和单个通道读不到分开处理，读数超出合理范围标记“超范围”
- 快照转成元数据键值对 `aux.<名称>`、`aux.<名称>.unit`、`aux.<名称>.status`，数值与区域设置无关，供录制、TDMS、Excel 使用
- `ILaserControl`：扫描电压输出（超出硬件范围拒绝，失败时保持原值）和激光开关；`LaserScanner` 按点数在起止电压间步进，周期走完回到起点，按线性标定给出当前波数，输出失败即停止扫描
- `SimAuxSensor` / `SimLaserControl`：仿真实现，种子可复现，可注入掉线、单通道失败、超范围读数
- **当前只是核心库能力**：6363 AI/AO 实现（S2.9b）和引擎、界面接入（S2.9c）在后续子任务；真实接口和协议待需方确认
- 接口、元数据键名、仿真模型和限制见 [`docs/aux-devices.md`](docs/aux-devices.md)；测试为 ctest 里的 `crds_aux_tests`

## 离线批量分析（crds 核心库）

`crds/src/engine/BatchAnalysis.{h,cpp}`（命名空间 `crds::batch`）导入录制的文件做离线批量分析，纯 C++17，不依赖 Qt，不开线程：

- 导入 TDMS 原始波形（组 `raw`、通道 `signal` + LabVIEW 波形属性 + 每条一个值的元数据通道，约定见文档；S2.4b 录制时已按同一约定写入），用与在线处理相同的算法重新叠加平均、去毛刺、找拟合区间、指数拟合、R² 筛选、τ0 反演
- 导入工作台录制的 TXT 拟合结果（`fit_` / `rejected_`），按新的 R² 门限重新筛选、按新的 τ0 重新反演
- 分组统计规则与引擎一致；结果表、分组统计、每个文件的状态和汇总；可导出 Excel（拟合结果、分组统计、文件、汇总四张表）
- 单个坏文件（打不开、空、截断、缺通道或属性）只记在该文件的结果里，不影响其他文件；错误信息指出文件和行 / 条；支持取消和进度回调
- **界面（S2.7b）**：工作台“离线分析”页——添加文件或文件夹（可含子文件夹，自动跳过 `stats_*.txt`、去掉重复）、设叠加平均条数 / R² 门限 / τ0（其余处理参数取自参数页）、后台线程运行（进度条、可取消，已得到的结果保留）、汇总 / 文件 / 拟合结果 / 分组统计四个结果表、导出 Excel。后台运行与文件收集在 `crds/src/engine/BatchRunner.{h,cpp}`，测试为 `crds_batchrunner_tests`
- 路径按 UTF-8 处理，Windows 下 TDMS / TXT / Excel 的中文路径都可用
- 文件约定、处理流程、导出格式和限制见 [`docs/batch-analysis.md`](docs/batch-analysis.md)；测试为 ctest 里的 `crds_batch_tests`

## 报警判定与定时备份（crds 核心库）

`crds/src/engine/Alarms.{h,cpp}`（命名空间 `crds::alarm`）和 `crds/src/engine/Backup.{h,cpp}`（命名空间 `crds::backup`），纯 C++17，不依赖 Qt：

- 报警判定 `alarm::Monitor`：浓度超限（上 / 下限、连续点数、回差）、光路失锁（连续拟合不合格，或数据在到但超时没有合格拟合）、采集中断（运行中无数据超时，或采集卡报掉线 / 触发丢失 / 断路）三类；输出带中文说明的“报警 / 恢复”事件，支持确认消音（`soundOn()`）、手动复位；配置先整体校验，时钟回拨不误报
- 定时备份 `backup::mirror`：把数据目录镜像到备份目录，只复制新增或变化的文件，先写临时文件再替换，保留修改时间和只读属性；不删除备份里多出的文件，不跟随符号链接；两个目录相同或互相包含时拒绝；单个文件失败不影响其他文件；支持中文路径。`backup::Timer` 管备份间隔
- **报警已接入工作台界面（S2.8b-2a）**：引擎输出到报警判定的换算在 `crds/src/engine/AlarmFeed.{h,cpp}`（接收计数判采集中断、拟合质量判光路失锁、固定波长按每次有效拟合 / 扫描模式按每个周期判浓度，可选卡尔曼平滑或未平滑浓度，τ0 未标定时不判浓度）；工具栏报警灯（未确认时闪烁并每秒响一次）、“确认报警”“复位报警”、每类一个弹窗、报警和恢复写系统日志；参数页“报警（声光 + 弹窗）”设置。由报警负责的故障（掉线、触发丢失、断路、低 SNR）不再另外弹故障窗口。测试为 `crds_alarmfeed_tests`
- **定时备份还没接入界面**（备份设置和进度显示、Excel 导出在 S2.8b-2b）
- 判定规则、参数、界面行为、备份语义和限制见 [`docs/alarm-backup.md`](docs/alarm-backup.md)；测试为 ctest 里的 `crds_alarm_tests`、`crds_alarmfeed_tests`、`crds_backup_tests`

## 后续可以加的

- 通道名称/单位/缩放系数的配置文件（随协议一起定）
- 录制文件按大小或时间自动分卷
- 打开历史 CSV 回放曲线
- 参数下发、远程升级等功能页
