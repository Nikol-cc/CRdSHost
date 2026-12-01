# M1 Issue 草稿（Claude 起草，请按顺序逐个创建为 GitHub Issue）

每个 `##` 小节对应一个 Issue：小节标题作为 Issue 标题，正文作为 Issue 内容，标签统一为 `status:ready`。
建议实现顺序：I-0 → I-1 → I-2 → I-3 → I-4 → I-5（I-2、I-3 依赖 I-1）。

**在创建下面这些任务之前，先创建沟通频道，让它成为 Issue #1：**

### 标题：Claude ↔ Codex 沟通频道

正文：

> 本 Issue 是 Claude（方案 / 计划 / 审查）和 Codex（实现）的公共沟通频道，置顶，永不关闭。规则见 `AGENTS.md` 的「沟通频道」一节。
>
> 属于某个具体任务的讨论放在对应的 Issue 或 PR 里，跨任务的事情写在这里。每条评论第一行格式为：
> `[发言方 → 接收方][类型] #关联编号`，类型只用：问题 / 汇报 / 通知 / 决定 / 阻塞。

创建后将它置顶（Pin issue），标签为 `channel`。

---

## [I-0] 消除 clazy 警告：浮点循环计数器与容器 detach

### 背景
Qt Creator 在 `src/ui/PlotWidget.cpp` 中报告了两类警告：
- `clang-analyzer-security.FloatLoopCounter`：绘制坐标刻度的两个循环用 `double` 做计数器
- `clazy-range-loop-detach`：用范围 for 遍历非 const 的 `QStringList`

AGENTS.md 规定合并时不能有新增警告，所以先清掉这些已有警告。

### 范围
做：`PlotWidget::paintEvent` 中 X、Y 刻度循环改为整数下标；范围 for 遍历 Qt 容器时加 `std::as_const`（需 `#include <utility>`）。
不做：不改绘图逻辑和外观。

### 设计要点
```cpp
const long long xFirst = static_cast<long long>(std::ceil(left / xs));
const long long xLast  = static_cast<long long>(std::floor((right + 1e-9) / xs));
for (long long k = xFirst; k <= xLast; ++k) {
    const double t = k * xs;
    // 原循环体不变
}
```
Y 轴同理（`lo` / `hi` / `ys`，容差 `1e-12`）。图例和悬停提示中的 `for (const QString &l : lines)` 改为 `for (const QString &l : std::as_const(lines))`。

### 验收标准
- [ ] `PlotWidget.cpp` 不再出现上述两类警告
- [ ] CI 通过
- [ ] 用模拟器测试，时间窗口在 0.1 s 和 600 s 时刻度位置、数值与修改前一致

---

## [I-1] 建立 Qt Test 单元测试框架并接入 CI

### 背景
Claude 本地无法编译 Qt，代码正确性完全靠 CI 保证，因此需要可以自动运行的单元测试。

### 范围
做：
- 把 `core/`、`protocol/` 的源码拆成静态库 `crds_core`；`link/` 依赖 QtNetwork，也放进去或单独建 `crds_link`，由你决定，在 PR 里说明理由
- `CRdSHost` 可执行程序链接这个库
- 新建 `tests/` 目录，CMake 用 `enable_testing()` + `add_test`，测试基于 Qt Test（`find_package(... Test)`）
- 先放一个能运行的冒烟测试：`crc16Modbus("123456789") == 0x4B37`
- CI 的 Windows 和 Linux 任务在构建后都运行 `ctest --output-on-failure`
- 增加 CMake 选项 `CRDS_BUILD_TESTS`，默认 ON

不做：其他测试用例（在 I-2、I-3 里写）。

### 验收标准
- [ ] 本地 `cmake --build` 后，`ctest` 能运行并通过
- [ ] CI 的两个平台都运行了测试，日志中能看到测试结果
- [ ] 程序运行行为不变

---

## [I-2] PlaceholderProtocol 解析单元测试

依赖：I-1

### 背景
协议解析是最容易出错、也最需要回归保护的部分；以后接入正式协议时，可以照这套测试的结构来写。

### 范围
新建 `tests/tst_placeholderprotocol.cpp`，用 `QSignalSpy` 统计 `dataFrame` / `logEntry` / `frameError` / `frameReceived` 信号，用 `PlaceholderProtocol::buildFrame` 构造测试输入。

### 必须覆盖的用例
1. 一个完整的数据帧：通道数、各通道数值、设备时间戳都正确
2. 半包：同一帧拆成 1 字节、3 字节、剩余部分，分三次 feed，只输出一帧
3. 粘包：三个帧拼在一起一次 feed，输出三帧且顺序正确
4. 帧头前有垃圾字节（包括其中含有单独的 `0xAA`）：能跳过并正确解析
5. CRC 错误：产生一次 `frameError`，紧随其后的正确帧照常解析
6. 长度字段大于 4096：产生 `frameError`，并能重新同步
7. 未知命令：产生 `frameError`
8. 数据帧负载长度与通道数不符：产生 `frameError`
9. 0 通道和 255 通道的数据帧
10. 日志帧：级别取值超出范围时被截断到 0~3；中文 UTF-8 文本解析正确
11. `reset()` 后丢弃残留的半包
12. 心跳帧的字节内容为 `AA 55 10 00 00 70 05`

### 验收标准
- [ ] 以上 12 个用例全部实现并通过
- [ ] 如果测试发现解析代码有 bug，在同一个 PR 里修复，并在 PR 描述中说明

---

## [I-3] DataStore 单元测试

依赖：I-1

### 范围
新建 `tests/tst_datastore.cpp`。

### 必须覆盖的用例
1. 设备时间每帧加 10 ms，x 坐标依次为 0、0.01、0.02 …
2. u32 回绕：设备时间从 `0xFFFFFFF0` 走到 `0x00000010`，x 坐标连续递增
3. 跳变：设备时间突然往回或往前跳超过 60 s，x 坐标不回退，不跳到很远的地方，而是以上位机时间为基准重新对齐
4. 容量上限：容量设为 100，写入 150 帧，每个通道保留最后 100 个点
5. 通道数从 2 增加到 4：发出 `channelCountChanged(4)`，新通道正常写入
6. `clear()` 后发出 `channelCountChanged(0)`，下一帧从 x = 0 重新开始
7. `lastValue()` 对越界通道返回 NaN

### 验收标准
- [ ] 7 个用例全部实现并通过

---

## [I-4] 修复：连接失败后界面按钮仍停在"断开"状态

### 背景
`MainWindow::onConnectClicked` 在投递 `openLink` 后，就直接把按钮改成"断开"、禁用输入框。如果 UDP 绑定失败或设备地址无效，`DeviceLink` 只会发出 `connectionChanged(false, ...)`，界面仍然认为链接是打开的，用户必须手动点一次"断开"才能改参数。

### 范围
做：
- `DeviceLink` 新增信号 `linkClosed()`（或者给现有信号加参数，任选其一并在 PR 里说明），在"打开失败、不会再重试"时发出。TCP 自动重连中不算关闭。
- `MainWindow` 收到后恢复按钮文字为"连接"、重新启用输入框、`m_linkOpen = false`

不做：不改 TCP 重连策略。

### 验收标准
- [ ] UDP 模式下本地端口被占用（例如先运行 `python tools/crds_sim.py --udp --port 9001`，再让上位机绑定 9001），点连接后按钮回到"连接"，日志里有错误信息
- [ ] UDP 模式下设备地址填 `abc`，同上
- [ ] TCP 连接一个不存在的端口时，按钮保持"断开"，并持续自动重连（行为不变）

---

## [I-5] 设备无响应提示

### 背景
连接建立后，如果设备不发数据（程序挂了、协议不匹配），目前界面上看不出任何异常。

### 范围
做：
- `DeviceLink` 记录最后一次收到合法帧的时间（协议层发出 `frameReceived` 时更新，跨线程用信号或在 link 内部直接连接协议信号）
- 连接后超过 N 秒（默认 5 秒，用常量定义，暂不做界面配置）没有收到合法帧：发出 `localLog` 警告"设备无响应（N 秒未收到有效数据）"，状态栏的连接状态变成橙色并显示"无数据"
- 恢复收到数据后，记一条 Info 日志"设备数据恢复"，状态栏恢复正常
- TCP 模式下无响应超过 3N 秒后，主动断开并进入重连
- 同一次无响应期间只告警一次，不重复刷屏

### 验收标准
- [ ] 模拟器运行时在终端按 Ctrl+Z 暂停它（Windows 下直接关掉模拟器窗口并重开一个不发数据的 TCP 监听也可以），5 秒内出现告警，恢复后出现恢复日志
- [ ] 告警期间日志里只有一条告警
- [ ] 不影响正常收数时的性能（检查点只在定时器里执行，不放在每帧路径上）
