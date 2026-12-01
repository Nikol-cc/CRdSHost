# CRDS 仿真闭环（S1）接入说明

对应方案 `docs/design/003-sim-loop.md`。这个目录是自成一体的 CMake 子工程，放进仓库根目录，加一行 `add_subdirectory(crds)` 就能用。

## 1. 目录

```
crds/
  CMakeLists.txt          三个目标：crds_core（纯 C++）、crds_ui（Qt）、CRdSWorkbench（独立程序）
  src/acq/                采集驱动适配层：IDigitizer 接口、AcqConfig/Record、仿真模型、仿真采集卡、
                          NI-DAQmx 采集卡（样机 PCIe-6363）、采集卡工厂 DigitizerFactory
  src/dsp/                预处理层：有界队列、叠加平均、去毛刺、拟合区间检测
  src/algo/               算法层：LM 指数拟合、统计、反射率/吸收系数/损耗反演、浓度、卡尔曼
  src/engine/             处理引擎（采集线程 → 队列 → 处理线程 → 回调）、TXT 存储
  src/ui/                 Qt 界面：帧图控件、虚拟示波器、分析看板、参数页、工作台
  tests/core_tests.cpp    核心测试（ctest 运行，不依赖 Qt）
  tests/daqmx_tests.cpp   NI-DAQmx 采集卡测试（假驱动函数表，无需真卡）
  tests/factory_tests.cpp 采集卡工厂测试（切换类型、按序列号选卡、驱动缺失、换卡时的 τ0 与录制保护、τ0 与采集卡关联）
  tools/dump_example.cpp  导出一帧数据和一条吸收谱为 CSV，用来离线核对算法
```

`src/acq`、`src/dsp`、`src/algo`、`src/engine` 都**不依赖 Qt**，只用 C++17 标准库，以后接 NI 卡、写离线批量分析工具都能直接复用。

## 2. 编译（Qt 6.12.1 + MinGW 64-bit）

### 方式 A：先单独跑起来（推荐先这样验证）

Qt Creator →「打开项目」→ 选 `crds/CMakeLists.txt` → 套件选 *Desktop Qt 6.12.1 MinGW 64-bit* → 运行目标选 **CRdSWorkbench**。

命令行：

```bash
cmake -S crds -B build-crds -G "MinGW Makefiles" -DCMAKE_PREFIX_PATH=C:/Qt/6.12.1/mingw_64 -DCMAKE_BUILD_TYPE=Release
cmake --build build-crds -j
cd build-crds && ctest --output-on-failure
windeployqt CRdSWorkbench.exe
```

### 方式 B：随主工程一起编译（仓库里已经接好）

顶层 `CMakeLists.txt` 末尾已加 `enable_testing()` 和 `add_subdirectory(crds)`，打开顶层工程就会同时编出 `CRdSHost`、`CRdSWorkbench` 和 `crds_core_tests`。CI 现有的编译步骤会把新代码一起编译；要让 CI 跑 `ctest` 并把 `CRdSWorkbench.exe` 打进产物，需要按 PR 说明改 `.github/workflows/build.yml`。

以后要把工作台嵌进 `MainWindow` 当一个标签页：

```cmake
target_link_libraries(CRdSHost PRIVATE crds_ui)
```

```cpp
#include "ui/CrdsWorkbench.h"
auto *crdsPage = new CrdsWorkbench(this);
m_tabs->addTab(crdsPage, QString::fromUtf8("CRDS 分析"));   // m_tabs 按 MainWindow 实际结构改
connect(crdsPage, &CrdsWorkbench::logMessage, this, [this](int level, const QString &text) {
    // 转成 LogEntry 加到 LogModel，来源写"CRDS"
});
```

这一步留到 S1 界面验收之后再做（单独开 Issue）。

## 3. 使用（不接硬件）

1. **开始采集**：会先做硬件自检，检查通道连通性、TTL 触发、采样时钟三项；自检不通过时弹窗并写日志
2. **虚拟示波器**：四个窗口分别是原始波形、TTL、降噪平均、拟合对比，顶部显示幅值、SNR、τ、R²，右上角是仿真真值 τ 用来对照。在图上右键可以选自动缩放、锁定区间、对数 Y 轴、导出 PNG；双击恢复自动缩放
3. **分析看板**：七个视图都能拖动、浮出、关闭，布局下次启动时自动恢复；工具栏有"导出全部 PNG"
4. **参数设置**：
   - 改完点"应用参数"。采集参数要停止后重新开始才生效；仿真参数和故障注入是立即生效的
   - **采集卡**：类型选"仿真卡"或"NI-DAQmx（PCIe-6363 样机）"。NI 卡可填序列号（按 NI MAX 显示的十六进制，加 `0x` 前缀；空 = 第一张卡），"查找设备"列出本机所有 NI-DAQmx 设备的型号和序列号；"同时采 TTL 波形"勾选后 TTL 另用 ai1 采样显示，两路平分采样率（每路最高 0.5 MS/s）。更换采集卡在下一次"硬件自检""开始采集"或"录制"时生效；切换失败（例如没装 NI-DAQmx 驱动、序列号不存在、正在录制）会弹窗说明原因，并继续使用原来的采集卡
   - 勾选"波长扫描模式"后，看板里的"吸收谱"每完成一个扫描周期刷新一次，浓度按周期更新
   - 故障注入：勾选"通道断路 / 触发丢失 / 采集卡掉线"，用来测试告警（蜂鸣 + 非模态弹窗，同一种告警 5 秒内只弹一次）
   - "保存为模板 / 调取模板"存取整页参数（JSON），包括采集卡类型和序列号，以及 τ0 所属采集卡的标识
5. **空腔标定**：采集中点击，取 50 次有效拟合的平均值作为 τ0。
   - 真实采集卡：标定值写回参数页并保存，同时记下标定所用采集卡的标识。参数页的"空腔 τ0"**只保存真实空腔的标定值，且只用于标定时的那张采集卡**；为 0（未标定）时不计算吸收系数、损耗和浓度，日志会提示先做空腔标定
   - 仿真卡：标定期间临时把浓度设为 0，结束后恢复原浓度；标定值只在本次运行的仿真卡上使用，**不写入参数页**。没有标定值时自动使用仿真腔参数算出的理论值（同样不写入参数页），开箱即可看到浓度
   - 采集卡标识：仿真卡记为 `sim`；NI 卡记为 `daqmx:<序列号>`，序列号不区分 `0x` 前缀、大小写和前导零（`0x1a2b` 与 `1A2B` 是同一张卡），序列号留空（第一张卡）单独记为 `daqmx:first`。通道、TTL 波形开关不影响标识。手动修改参数页 τ0 时，视为参数页当前所选采集卡的标定值
   - 更换采集卡时引擎清除当前 τ0。切到真卡时，参数页 τ0 不是在这张卡上标定的（另一张 NI 卡、仿真卡，或旧版本保存、没有记录采集卡的值）会清零并在日志里说明，需要在新卡上重新做空腔标定；"应用参数"也只下发属于当前采集卡的 τ0
6. **录制**：数据存到 `根目录/日期/样品编号/`，包括 `fit_*.txt`（有效拟合）、`rejected_*.txt`（R² 不达标，单独归档）、`stats_*.txt`（分组统计）。`%` 开头的行是元数据（含 `digitizer` 采集卡型号）。点"录制"时会先切换到参数页选的采集卡；录制中不能更换采集卡，需先停止录制。停止录制后文件设为只读。Matlab 读取：
   ```matlab
   T = readtable('fit_101530.txt','FileType','text','Delimiter','\t','CommentStyle','%');
   ```

## 4. 已验证 / 未验证

**已验证**（Linux，GCC 13，`ctest` 49 项检查全部通过，连跑 3 次稳定；ThreadSanitizer 下无数据竞争）：

| 项目 | 结果 | 方案要求 |
|---|---|---|
| 无噪声 τ = 5/33/100 µs | 相对误差 < 1e-4 | < 1e-4 |
| SNR=100，1000 次 | 均值偏差 0.000%；经验标准差/理论标准误 = 0.955 | < 0.2%；±20% |
| 叠加平均 16 次 | 噪声降为 σ/4（±10% 内） | σ/√N |
| 拟合起点 | t_off + guard ± 2 点内 | 同左 |
| 去毛刺后 τ | 误差 0.014%（不去毛刺 0.27%） | < 0.5% |
| 处理链 80 MSa/s × 24000 点 | 约 470–590 次/秒 | ≥ 200 次/秒 |
| 端到端 200 次拟合/秒 × 3 秒 | 丢包 0，浓度 419.9 ppm（真值 420）；CI 门槛放宽为 ≥ 300 次拟合 | 不丢包，< 1% |
| 波长扫描 21 点 | 峰位于线中心，浓度 419.6 ppm | < 2% |
| 故障注入 | 采样率超限、断路、触发丢失、掉线都能告警 | — |

**未验证**：`src/ui/` 下的 Qt 代码在作者本机没有 Qt 环境，是按 Qt 6 / Qt 5.15 的 API 写好后逐行人工检查的，以 CI 首次编译结果为准；界面行为需要负责人在 Qt 6.12.1 MinGW 下按第 3 节走一遍。

## 5. 和方案 003 的出入

- **目录**：放在仓库下的 `crds/` 子工程，而不是直接拆进 `src/acq` 等目录。这样不用改现有工程的结构，接入只要加一行；四层分目录不变
- **去毛刺阈值**：方案写的是窗口内 3·MAD，实测在 7 点窗口内误判率约 4.5%，而且慢（80 MSa/s 时每条 5 ms）。改成"全局稳健 σ × 5"判断候选点、再用窗口中位数替换：误判为 0，每条约 0.4 ms
- **性能用例**：方案写的是"80 MSa/s × 4000 点"，但 4000 点在 80 MSa/s 下只有 50 µs，不到 2 个 τ0，基线没法估。改成 24000 点（300 µs ≈ 9τ0）
- **测试框架**：核心测试是纯 C++ 程序，用 `add_test` 注册，没有用 Qt Test。核心库本身不依赖 Qt，这样更简单；M1.1 建 Qt Test 框架时可以包一层
- **时序曲线**：看板里的时序图用的是新写的 `FramePlotWidget`，没有复用现有的 `PlotWidget`/`DataStore`，两者是否统一，S1 验收后再评估
- **固定波长下的浓度**：等于 α / kPeak，前提是激光停在谱线中心。扫描模式用整个周期的最大 α 计算。S2 改为 Voigt 拟合后用积分面积

## 6. 下一步（S2）

Voigt 拟合、积分面积浓度、气体标定库、TDMS 原始波形、元数据全量记录（温压流速、气象）、离线批量分析、反射率/透过率/散射系数的拆分测量。
