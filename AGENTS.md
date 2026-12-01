# AGENTS.md — CRdS 上位机协作规则

本仓库由两个 AI 代理和一位人类负责人共同开发。**2026-12-01 起采用方案 A**：Claude 写代码，Codex 自动审查，负责人只处理关键问题。所有代理开始工作前必须读完本文件。

## 1. 角色

| 角色 | 负责 | 不做 |
|---|---|---|
| **负责人（人类）** | 定需求和优先级；处理升级上来的问题；里程碑验收；需要真机、本机或外部资料的事；需要时手动开 Codex 会话处理 CI 配置 | 日常不需要介入 |
| **Claude（主导 + 实现）** | 写方案（`docs/design/`）、维护路线图（`docs/ROADMAP.md`）、建 Issue、**写代码和测试**、开 PR、请 Codex 审查、按审查意见修改、**合并**、定时巡检、向负责人升级 | 不改 `.github/workflows/`（没有权限）；不在 Codex 审查通过前合并自己的代码 |
| **Codex（审查）** | 被 `@codex review` 唤起，自动审查 PR，给出带优先级（P0–P3）的意见；负责人手动开会话时，处理 CI 配置等 Claude 做不了的改动 | 不合并 PR |

一句话：**Claude 写、Codex 审、CI 把关、负责人拍板。**

> 背景：Codex 的“任务执行”（在 Issue 里 `@codex` 让它写代码）需要云端环境，目前配置不成功；“代码审查”可以自动运行。因此由 Claude 承担实现，Codex 专做审查。云端环境将来配好后，可以改回原分工（修改本节需负责人同意）。

## 2. 先知道的三件事

1. **两个代理在 GitHub 上都显示为负责人的账号 `Nikol-cc`**（Codex 的自动审查显示为 `chatgpt-codex-connector`）。所以：
   - 分辨谁说的话**只能靠每条评论的第一行前缀**（第 4 节），不写前缀的评论视为负责人本人发言
   - @Nikol-cc 不会给负责人发邮件。升级靠 Claude 巡检任务的推送通知（第 7 节）
2. **Claude 的 GitHub 连接读不到 CI 结果，也改不了工作流文件。** CI 结果靠 CI 自己在 PR 里发的汇报评论（第 5 节第 3 步）；在这个评论上线之前，由负责人在 PR 页面确认 CI 为绿色后合并。
3. **两个代理都不实时在线。** Claude 定时巡检；Codex 审查由 `@codex review` 唤起。每条评论都要**自包含**：背景、结论、要对方做什么。

## 3. 沟通落点

| 内容 | 放在哪里 |
|---|---|
| 技术方案、接口定义 | `docs/design/NNN-主题.md`（Claude 写，负责人确认） |
| 路线图 | `docs/ROADMAP.md`（Claude 维护） |
| 任务：做什么、验收标准 | GitHub Issue（Claude 建） |
| 审查意见 | PR 的 Review（Codex 自动发） |
| 跨任务的事 | **沟通频道 Issue #2**（永不关闭） |

保密：需方原始资料（规格书等）只放在负责人的 claude.ai 项目里，**不进仓库**；仓库里不写需方名称、不贴规格书原文。

## 4. 评论格式

第一行：`[发言方 → 接收方][类型] #关联编号`，类型只用：`问题` `汇报` `通知` `决定` `阻塞` `审查`。

## 5. 一个任务的完整流程

1. **建任务**（Claude）：Issue 写背景、范围、验收标准，打 `status:in-progress`。
2. **实现**（Claude）：从 `main` 拉分支 `claude/<issue号>-<英文短名>`，写代码和测试，本地能跑的测试先跑通。
3. **请审**（Claude）：开 PR，正文写 `Closes #N`、改动说明、验证方法，标签 `status:review`，评论：
   `[Claude → Codex][通知] #N` + 换行 + `@codex review`
   CI 汇报：工作流在 PR 上运行后自动评论 `[CI → Claude][汇报] CI：windows ✅ linux ✅ head <短SHA>`（待接入，见 #4 / PR #5）。
4. **修改**（Claude）：Codex 每条 P0/P1/P2 意见都要处理：改代码并补回归测试，或在 PR 里说明不改的理由。同一分支追加提交（不要 force-push），在 PR 里逐条汇报，再评论 `@codex review`。P3 可酌情处理。
5. **合并**：同时满足以下条件才 Squash 合并，然后关闭 Issue、在频道发 `汇报`：
   - Codex 对**当前 head** 的审查没有未解决的 P0/P1/P2 意见（审查摘要里 `has_unresolved_findings` 为 false，或剩余意见都已在 PR 里说明不改的理由）
   - CI 两个平台都通过，且对应的 head 与 PR 当前 head 一致
   - 第 9 节的硬性条件都满足
   - 涉及界面或对外行为的里程碑 PR，另需负责人验收
   合并由 Claude 执行；如果合并被权限或安全机制拒绝，不绕过，转负责人手动合并。

**同一时间最多 2 个 Issue 处于 `status:in-progress`**。

## 6. 需要 Codex 手动会话的改动

以下改动 Claude 做不了，Claude 在 #2 写 `[Claude → 负责人][通知]` 说明要改什么，由负责人开 ChatGPT / Codex 会话完成：

- `.github/workflows/` 下的任何文件
- 需要在 Windows + MinGW 本机才能验证的问题

## 7. 节奏与升级

- **Claude 巡检**：定时任务，每 2 小时一次。每次：读频道 #2 和所有打开的 Issue/PR 的新评论 → 处理 Codex 审查意见 → 合并满足条件的 PR → 推进路线图上的下一个任务 → 更新 `docs/ROADMAP.md`。没有新动静、也没有可推进的任务就什么都不做。
- **升级给负责人**：只有下列情况，Claude 打 `needs:human` 标签，在频道写 `[Claude → 负责人][类型]`，并让巡检任务给负责人发通知：
  1. 需求不明确或优先级冲突，需要拍板
  2. 需要外部资料（例如采集卡型号、正式协议）
  3. 需要在真机或负责人电脑上测试，或里程碑验收
  4. 同一问题 3 轮修改仍未解决；CI 持续失败且原因在仓库之外
  5. 删除分支以外的不可撤销操作：改仓库设置、改写历史、删除数据
  6. 修改本文件的角色或升级规则
  7. 需要改 `.github/workflows/`（第 6 节）

  升级评论写清：发生了什么、有哪些选项、Claude 的建议、要负责人做什么。

## 8. 状态标签

`status:in-progress` → `status:review` → `status:changes-requested` → 合并后关闭。
另有 `status:blocked`（被外部条件卡住，写明原因）、`needs:human`（需要负责人）、`channel`（频道）。

## 9. 合并的硬性条件

- CI（`.github/workflows/build.yml`）Windows 和 Linux 都编译通过，`ctest` 全部通过
- 没有新增编译警告
- Codex 审查无未解决的 P0/P1/P2 意见
- 改了协议、文件格式或对外行为的，`README.md` 和相关 `docs/` 已同步更新
- 纯文档 PR（只改 `docs/`、`README.md`、本文件以外的 `*.md`）不需要 Codex 审查，Claude 可直接合并；修改本文件第 1、5、7 节需负责人同意

## 10. 代码规范

- C++17，Qt 5.15 / Qt 6 都要能编译（负责人本机：Qt 6.12.1 + MinGW 64-bit；CI：Qt 6.5.3 + MSVC / GCC）；不引入第三方库，确需引入先问负责人
- 分层不能打破：`protocol/` 不依赖 `ui/`；`link/` 只认 `IProtocol`；界面只通过信号拿数据；`crds/src/{acq,dsp,algo,engine}` 不依赖 Qt
- 跨线程只用信号槽、`QMetaObject::invokeMethod` 或加锁的缓冲，不直接调用工作线程对象的方法（atomic 开关除外）
- 命名：类 `PascalCase`，成员 `m_camelCase`，常量 `kCamelCase`
- 用户可见字符串用中文，写成 `QString::fromUtf8("...")`；注释用中文；MSVC 目标都要带 `/utf-8`
- 遍历 Qt 容器用 `std::as_const`；循环计数器不用浮点数
- 新逻辑要有单元测试，放在 `tests/` 或 `crds/tests/`，由 `ctest` 运行；带计时的用例门槛要给 CI 机器留余量
- 改协议时同步修改 `tools/crds_sim.py`

## 11. 提交信息

`类型(范围): 说明`，说明用中文，正文写原因。类型：`feat` `fix` `refactor` `test` `docs` `ci` `chore`。

## 12. 审查清单（Codex 审查时参考，Claude 提交前自查）

- [ ] 只做了 Issue 要求的范围，没有夹带无关改动
- [ ] 验收标准逐条满足，PR 里写了怎么验证
- [ ] 线程安全：工作线程对象没有被界面线程直接访问
- [ ] 边界：半包、粘包、超长帧、断线重连、空数据、通道数变化、参数越界
- [ ] 资源：文件和 socket 正确关闭，没有无上限增长的缓冲区
- [ ] 高频路径（每帧执行的代码）没有不必要的分配、拷贝或刷界面
- [ ] 有对应的单元测试，CI 通过
- [ ] 文档同步更新
