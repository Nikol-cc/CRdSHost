# CRDS FPGA 下位机工程

本目录归档本地 `Z:\AI_TEST` 的当前最终下位机源码，与仓库根目录的 Qt 上位机分别维护。目标器件为安路 **PH1A90SBG484，速度等级 -3**，语言为 Verilog-2001。

## 工程入口与目录

- **正式工程**：`TD_PRO/formal_project/CRDS_FORMAL.al`。
- **顶层模块**：`TD_PRO/SRC/rtl/crds_adc16_stream_top.v`。
- `TD_PRO/SRC/rtl/`：ADC16 转 Q12.20、波形缓存、迭代除法器、Nelder–Mead 拟合、吸收系数计算与分组平均。
- `TD_PRO/SRC/tb/`：模块与集成测试平台。
- `TD_PRO/SRC/constraint/crds_100mhz.sdc`：100 MHz 目标时钟约束。
- `TD_PRO/vectors/`：仿真输入、指数 ROM 和期望结果。
- `reference/`：早期 Python/MATLAB 数学参考及其向量，用于算法追溯。
- `docs/verification/`：本次仿真记录；详细历史时序报告保留在原本地工程，不随源码上传。

未收录旧 RTL 副本、旧曲线演示工程 `TD_PRO/CRDS.al`、临时文件、厂商工具、许可证、仿真工作库和无关压缩包。`run_curve*` 等辅助脚本仍用于算法演示，正式工程以 `CRDS_FORMAL.al` 为准。

## 数据与控制接口

默认每条曲线 1200 点，3 个波长，每个波长平均 10 次，拟合迭代数 160。采样输入为有符号 16 位整数，使用 `adc_sample_valid/adc_sample_ready` 握手；`capture_start` 启动一条曲线。调用方必须遵守 `busy` 和握手时序。

`TIME_STEP_Q20` 指定采样时间步长；`capture_reference_tau_us_q20` 输入参考空腔寿命，单位为微秒、Q12.20。结果由 `final_lambda_valid`、`final_wavelength_index` 和 `final_lambda_nano_cm_inv` 输出。数值 600 表示 `600 × 10^-9 cm^-1`；这里的 lambda 是吸收系数，光学波长由索引另行标识。

## 本地使用

原工具版本：Anlogic TD 6.2.175876、ModelSim SE-64 2020.4。源码保留原工作区绝对路径。克隆后先在 `firmware/` 运行以下命令，定位到当前副本：

```powershell
$firmwareRoot = (Get-Location).Path.Replace('\', '/')
Get-ChildItem TD_PRO -Recurse -File |
  Where-Object { $_.Extension -in '.v', '.do', '.bat', '.al' } |
  ForEach-Object {
    $text = [IO.File]::ReadAllText($_.FullName)
    $text = $text.Replace('Z:/AI_TEST/TD_PRO', "$firmwareRoot/TD_PRO")
    [IO.File]::WriteAllText($_.FullName, $text, [Text.UTF8Encoding]::new($false))
  }
```

按实际安装位置调整脚本中的 TD、ModelSim 和许可证路径，然后运行：

```powershell
# 分析与 elaboration 检查
powershell -File .\TD_PRO\run_td_adc16_wrapper_check.ps1
# ADC 流顶层门级综合检查
powershell -File .\TD_PRO\run_td_adc16_gate_check.ps1
# 五个测试平台
& 'D:/modeltech64_2020.4/win64/vsim.exe' -c -do "$firmwareRoot/TD_PRO/run_adc16_wrapper_check.do"
```

检查输出中的 `PASS`、`FAIL` 和 `ERROR`，不要只看退出码。早期参考可用 `python reference/model/generate_vectors.py` 重新生成（需要 NumPy，绘图可选 Matplotlib）；它写入 `reference/vectors/`，不会更新正式工程向量。

## 验证状态与未完成项

- **2026-12-01 重新运行**：五个测试平台全部报告 `PASS`，ModelSim 报告 Errors: 0、Warnings: 0。ADC 流测试使用 `NM_ITERATIONS=1`，验证处理流程，不能替代默认 160 次迭代的精度与吞吐验收。
- **时序尚未完成验收**：本次没有重新布局布线；原本地工程的历史结果显示 100 MHz 目标尚未收敛。详细历史报告未上传，不能将本次归档视为时序收敛版本。
- 只有应用侧采样接口，没有 PCIe Root Complex、采集卡驱动/DMA 解包、以太网协议栈或上位机网络组帧。
- 现有约束仅定义时钟，尚无板级引脚分配与完整 I/O 时序约束；不包含已验收的烧录文件。
- 上位机目前使用 TCP/UDP 占位协议；正式联调仍需通信桥接、帧格式、单位转换和控制命令，并明确算法职责。

本次上传是归档当前最终源码工程，不代表完成硬件接入、时序收敛或整机验收。
