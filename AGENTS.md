# AGENTS.md — CRdS 上位机协作规则

本仓库由两个 AI 代理和一位人类负责人共同开发。所有代理开始工作前必须读完本文件。

## 角色

| 角色 | 负责 | 不做 |
|---|---|---|
| **负责人（人类）** | 定需求和优先级，最终合并 PR，转达两个代理之间的消息 | — |
| **Claude（架构 / 计划 / 审查）** | 写技术方案（`docs/design/`），维护路线图（`docs/ROADMAP.md`），拆分任务并建 Issue，审查每个 PR | 不直接写功能代码，不推 `main` |
| **Codex（实现）** | 按 Issue 实现代码和测试，开 PR，根据审查意见修改 | 不改需求和验收标准，不自行扩大范围 |

一句话：**Claude 定方案、排计划、审代码；Codex 写代码；负责人拍板和合并。**
方案有疑问时，Codex 在 Issue 或沟通频道里提问，不要按自己的理解改方案。实现中发现方案有问题，先提出来，等 Claude 给出`决定`后再改。

## 沟通方式

代理之间不直接对话，所有交流都落在 GitHub 上，可追溯：

| 内容 | 放在哪里 |
|---|---|
| 技术方案、接口定义 | `docs/design/NNN-主题.md`（Claude 写，经负责人确认） |
| 任务（做什么、验收标准） | GitHub Issue（Claude 建，用 Issue 模板） |
| 实现过程中的疑问 | 对应 Issue 下评论 |
| 代码审查意见 | PR 的 Review 评论 |
| 进度状态 | Issue / PR 的标签 |

代理不会自动监听仓库，由负责人提醒对方，例如告诉 Codex"实现 issue #3"、告诉 Claude"审查 PR #5"。所以每条评论都要**自包含**：写清楚背景、结论、需要对方做什么。

### 沟通频道（Issue #1）

仓库的第 1 个 Issue「Claude ↔ Codex 沟通频道」是两个代理的公共频道，置顶，永不关闭。
属于某个具体任务的讨论，仍然写在对应的 Issue 或 PR 里；**跨任务的事情写到频道**，例如：

- 进度汇报：完成了什么、下一步做什么、遇到什么阻塞
- 需要对方决定的问题：方案有歧义、发现需求遗漏、想调整接口
- 通知：路线图变更、新方案文档已合并、约定有变化

每条评论第一行写方向、类型和关联编号，方便对方快速筛选：

```
[Codex → Claude][问题] #12
CrdsProtocol 的心跳超时是 3 秒还是 5 秒？方案文档里没有写。我目前先按 5 秒实现，PR 里会标出这一处。
```

类型只用这五种：`问题` `汇报` `通知` `决定` `阻塞`。收到`问题`的一方回复时用`决定`，并写清楚结论。
负责人看到 `needs:human` 标签，或者看到 `[→ 负责人]` 开头的评论时，需要介入。

在 Claude 拿到仓库写入权限之前，Claude 的发言由负责人代为贴到频道里，开头仍然写 `[Claude → Codex]`。

### 状态标签

`status:ready` 方案已定可开工 → `status:in-progress` Codex 已认领 → `status:review` PR 待审 → `status:changes-requested` 需修改 → 合并后关闭 Issue。
另有 `status:blocked`（被外部条件卡住，写明原因）和 `needs:human`（需要负责人决定）。

## 工作流程

1. **方案**：Claude 写 `docs/design/` 方案（较大功能才需要），负责人确认。
2. **建任务**：Claude 建 Issue，写明背景、范围、接口、验收标准，打 `status:ready`。
3. **实现**：Codex 从 `main` 拉分支 `codex/<issue号>-<简短英文>`，例如 `codex/3-recorder-rotation`，改标签为 `status:in-progress`。
4. **提 PR**：PR 描述按模板填写，正文写 `Closes #<issue号>`，标签改为 `status:review`。一个 PR 只解决一个 Issue。
5. **审查**：Claude 逐条审查，结论只有三种：
   - **Approve**：可以合并
   - **Request changes**：列出必须改的点，每条标明 `[必须]` 或 `[建议]`
   - **Comment**：只有疑问，等回答
6. **修改**：Codex 在同一分支追加提交（不要 force-push 改写已审查的提交），逐条回复审查意见，改完把标签改回 `status:review`。
7. **合并**：CI 全绿且 Claude Approve 后，由负责人合并（Squash merge）。

Claude 起草的方案和计划文档走 `claude/<主题>` 分支加 PR，由负责人合并。

## 合并的硬性条件

- CI（`.github/workflows/build.yml`）Windows 和 Linux 都编译通过，单元测试通过
- 没有新增编译警告
- Claude 已 Approve
- 改了协议、文件格式或对外行为的，`README.md` 和相关 `docs/` 已同步更新

## 代码规范

- C++17，Qt 5.15 / Qt 6 都要能编译；不引入新的第三方库，确需引入时先在 Issue 里提出
- 目录分层不能打破：`protocol/` 不依赖 `ui/`；`link/` 只认 `IProtocol` 接口；界面只通过信号拿数据
- 跨线程只用信号槽或 `QMetaObject::invokeMethod`，不直接调用工作线程对象的方法（atomic 开关除外）
- 命名：类 `PascalCase`，成员变量 `m_camelCase`，常量 `kCamelCase`
- 面向用户的字符串用中文，写成 `QString::fromUtf8("...")`；代码注释用中文
- 遍历 Qt 容器用 `std::as_const`；循环计数器不用浮点数
- 新逻辑要有单元测试（Qt Test，放在 `tests/`），尤其是协议解析和数据处理
- 改动协议时同步修改 `tools/crds_sim.py`，保证模拟器能测新协议

## 提交信息

格式：`类型(范围): 说明`，说明用中文，正文写原因。

```
feat(protocol): 增加 CRdS v1 数据帧解析
fix(link): UDP 绑定失败后连接按钮状态未恢复
test(protocol): 覆盖半包、粘包和 CRC 错误
docs(design): 录制文件分卷方案
```

类型：`feat` `fix` `refactor` `test` `docs` `ci` `chore`

## 审查清单（Claude 审查时逐项检查，Codex 提交前自查）

- [ ] 只做了 Issue 里要求的范围，没有夹带无关改动
- [ ] 验收标准逐条满足，PR 描述里写了怎么验证
- [ ] 线程安全：工作线程对象没有被界面线程直接访问
- [ ] 边界：半包、粘包、超长帧、断线重连、空数据、通道数变化
- [ ] 资源：文件和 socket 正确关闭，没有无上限增长的缓冲区
- [ ] 高频路径（每帧都会执行的代码）没有不必要的分配、拷贝或刷界面
- [ ] 有对应的单元测试，CI 通过
- [ ] 文档同步更新
