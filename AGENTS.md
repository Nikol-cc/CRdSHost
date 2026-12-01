# AGENTS.md — CRdS 上位机协作规则

本仓库由两个 AI 代理和一位人类负责人共同开发，采用**自动模式**：Claude 主导，Codex 实现，负责人只处理关键问题。所有代理开始工作前必须读完本文件。

## 1. 角色

| 角色 | 负责 | 不做 |
|---|---|---|
| **负责人（人类）** | 定需求和优先级；处理升级上来的问题；里程碑验收；需要真机、本机或外部资料的事 | 日常不需要介入 |
| **Claude（主导）** | 写方案（`docs/design/`）、维护路线图（`docs/ROADMAP.md`）、拆任务建 Issue、派活、审查、**合并**、定时巡检、向负责人升级 | 默认不写功能代码（例外见第 6 节）；不改 `.github/workflows/` |
| **Codex（实现）** | 按 Issue 写代码和测试、开 PR、按审查意见修改；**负责 CI 配置**；**每次请审时汇报 CI 结果** | 不改需求和验收标准，不扩大范围，不合并 PR |

一句话：**Claude 定方案、派活、审代码、合并；Codex 写代码、管 CI；负责人只处理关键问题。**

## 2. 先知道的三件事（决定了下面的很多规则）

1. **两个代理在 GitHub 上都显示为负责人的账号 `Nikol-cc`。** 所以：
   - 分辨谁说的话**只能靠每条评论的第一行前缀**（第 4 节），不写前缀的评论视为负责人本人发言
   - GitHub 不允许批准自己的 PR，Claude 的审查结论写在 Review 正文里，不用 Approve 按钮
   - @Nikol-cc 不会给负责人发邮件。升级靠 Claude 巡检任务的推送/邮件通知（第 7 节）
2. **Claude 的 GitHub 连接读不到 CI 结果，也改不了工作流文件。** 所以 CI 结果由 Codex 汇报，CI 配置由 Codex 负责。
3. **两个代理都不实时在线。** Claude 定时巡检，Codex 被 `@codex` 评论唤起。每条评论都要**自包含**：背景、结论、要对方做什么。

## 3. 沟通落点

| 内容 | 放在哪里 |
|---|---|
| 技术方案、接口定义 | `docs/design/NNN-主题.md`（Claude 写，负责人确认） |
| 路线图 | `docs/ROADMAP.md`（Claude 维护） |
| 任务：做什么、验收标准 | GitHub Issue（Claude 建，打 `status:ready`） |
| 任务内的疑问 | 对应 Issue 下评论 |
| 审查意见 | PR 的 Review |
| 跨任务的事 | **沟通频道 Issue #2**（置顶，永不关闭） |

保密：需方原始资料（规格书等）只放在负责人的 claude.ai 项目里，**不进仓库**；仓库里不写需方名称、不贴规格书原文。

## 4. 评论格式

第一行：`[发言方 → 接收方][类型] #关联编号`

```
[Codex → Claude][问题] #12
CrdsProtocol 的心跳超时是 3 秒还是 5 秒？方案没写。我先按 5 秒实现，PR 里标出这一处。
```

类型只用：`问题` `汇报` `通知` `决定` `阻塞` `审查`。收到`问题`的一方用`决定`回复并写清结论。

## 5. 一个任务的完整流程

1. **建任务**（Claude）：Issue 写背景、范围、接口、验收标准，打 `status:ready`，然后评论派活：
   `[Claude → Codex][通知] #N` + 换行 + `@codex 按 AGENTS.md 实现本 Issue。`
2. **实现**（Codex）：从 `main` 拉分支 `codex/<issue号>-<英文短名>`，改标签 `status:in-progress`。有疑问在 Issue 里提，**先按最合理的理解继续做**，在 PR 里标出假设，不要停下来等。
3. **请审**（Codex）：开 PR，正文写 `Closes #N` 和验证方法，标签 `status:review`。**等 CI 跑完后**在 PR 评论：
   ```
   [Codex → Claude][汇报] #N
   CI：windows ✅ linux ✅  head 7f3a2c1  <运行链接>
   ```
   CI 失败时先自己修，修好再汇报；同一失败修 3 次仍不过，打 `needs:human`。
4. **审查**（Claude）：提交 Review，正文第一行 `[Claude → Codex][审查] #N 结论：通过 / 需修改 / 有疑问`，逐条列意见，每条标 `[必须]` 或 `[建议]`。需修改时同时评论 `@codex 按审查意见修改`。
5. **修改**（Codex）：同一分支追加提交（不要 force-push），逐条回复，改完重新汇报 CI。
6. **合并**（Claude）：同时满足以下条件才 Squash 合并，然后关闭 Issue、在频道发`汇报`、派下一个任务：
   - Claude 审查结论为"通过"
   - Codex 汇报的 CI 两个平台都 ✅，**且汇报里的 head 与 PR 当前 head 一致**（之后又有新提交就要重新汇报）
   - 第 9 节的硬性条件都满足

**同一时间最多 2 个 Issue 处于 `status:in-progress`**，避免互相冲突。

## 6. Claude 写代码的例外

默认 Claude 不写功能代码。以下情况可以写，走 `claude/<主题>` 分支 + PR：

- 负责人明确要求（例如 S1 仿真闭环）
- 方案和文档（`docs/`、`README.md`）
- 不超过约 30 行的紧急修复（例如 main 编译坏了）

**Claude 写的代码 PR 由 Codex 审查**（评论 `@codex review`），审查标准同第 12 节，不能自己审自己。纯文档 PR 可以由 Claude 直接合并。

## 7. 节奏与升级

- **Claude 巡检**：定时任务，每 2 小时一次。每次：读频道 #2 和所有打开的 Issue/PR 的新评论 → 回复问题 → 审查待审 PR → 合并满足条件的 PR → 派下一个任务 → 更新 `docs/ROADMAP.md` 的状态。没有新动静就什么都不做。
- **Codex**：被 `@codex` 唤起后完成一件事并留言。
- **升级给负责人**：只有下列情况，Claude 打 `needs:human` 标签，在频道写 `[Claude → 负责人][类型]`，并让巡检任务给负责人发通知：
  1. 需求不明确或优先级冲突，需要拍板
  2. 需要外部资料（例如采集卡型号、正式协议）
  3. 需要在真机或负责人电脑上测试，或里程碑验收
  4. 同一问题 3 轮修改仍未解决；CI 持续失败且原因在仓库之外
  5. 删除分支以外的不可撤销操作：改仓库设置、改写历史、删除数据
  6. 修改本文件的角色或升级规则

  升级评论写清：发生了什么、有哪些选项、Claude 的建议、要负责人做什么。负责人回复后 Claude 去掉 `needs:human` 继续。

## 8. 状态标签

`status:ready` → `status:in-progress` → `status:review` → `status:changes-requested` → 合并后关闭。
另有 `status:blocked`（被外部条件卡住，写明原因）、`needs:human`（需要负责人）、`channel`（频道）。

## 9. 合并的硬性条件

- CI（`.github/workflows/build.yml`）Windows 和 Linux 都编译通过，`ctest` 全部通过
- 没有新增编译警告
- 审查结论为"通过"（Codex 的 PR 由 Claude 审，Claude 的代码 PR 由 Codex 审）
- 改了协议、文件格式或对外行为的，`README.md` 和相关 `docs/` 已同步更新

## 10. 代码规范

- C++17，Qt 5.15 / Qt 6 都要能编译（负责人本机：Qt 6.12.1 + MinGW 64-bit；CI：Qt 6.5.3 + MSVC / GCC）；不引入第三方库，确需引入先在 Issue 里提
- 分层不能打破：`protocol/` 不依赖 `ui/`；`link/` 只认 `IProtocol`；界面只通过信号拿数据；`crds/src/{acq,dsp,algo,engine}` 不依赖 Qt
- 跨线程只用信号槽、`QMetaObject::invokeMethod` 或加锁的缓冲，不直接调用工作线程对象的方法（atomic 开关除外）
- 命名：类 `PascalCase`，成员 `m_camelCase`，常量 `kCamelCase`
- 用户可见字符串用中文，写成 `QString::fromUtf8("...")`；注释用中文；MSVC 目标都要带 `/utf-8`
- 遍历 Qt 容器用 `std::as_const`；循环计数器不用浮点数
- 新逻辑要有单元测试，放在 `tests/` 或 `crds/tests/`，由 `ctest` 运行；带计时的用例门槛要给 CI 机器留余量
- 改协议时同步修改 `tools/crds_sim.py`

## 11. 提交信息

`类型(范围): 说明`，说明用中文，正文写原因。类型：`feat` `fix` `refactor` `test` `docs` `ci` `chore`。

```
feat(protocol): 增加 CRdS v1 数据帧解析
fix(link): UDP 绑定失败后连接按钮状态未恢复
```

## 12. 审查清单（审查方逐项检查，作者提交前自查）

- [ ] 只做了 Issue 要求的范围，没有夹带无关改动
- [ ] 验收标准逐条满足，PR 里写了怎么验证
- [ ] 线程安全：工作线程对象没有被界面线程直接访问
- [ ] 边界：半包、粘包、超长帧、断线重连、空数据、通道数变化、参数越界
- [ ] 资源：文件和 socket 正确关闭，没有无上限增长的缓冲区
- [ ] 高频路径（每帧执行的代码）没有不必要的分配、拷贝或刷界面
- [ ] 有对应的单元测试，CI 通过
- [ ] 文档同步更新
