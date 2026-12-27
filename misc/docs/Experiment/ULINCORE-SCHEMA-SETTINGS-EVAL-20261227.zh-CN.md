# ULinCore 设置驱动：基线 / L1 / 二次优化 L2 四臂对照（2026-12-27）

## 实验目的与设置

同时评估**单次大型任务**与**重复任务**，比较：

- **baseline**：普通 OpenAI tool-calling ReAct + Python 工具；无 Intent / 约束 / 重排。
- **l1**：ULinCore Schema 直觉 L1 交错。
- **l2-opt2**：通过产品设置启用 L2，`familiarityStrength=1.0`（等价二次优化），`intentReordering=true`。
- **l2-opt2-noreorder**：同上，`intentReordering=false`。

模型 `deepseek-flash`；每次工具/模型回合超时 420s；`maxSteps=0`、`maxToolFailures=0`。
本轮不再用旧 profile 环境变量，而是用 `settings.json` 的新字段驱动测试控制台：

| 臂 | schemaIntuitionWeightedEnabled | familiarityStrength | intentReordering |
|---|---:|---:|---:|
| baseline | false | 0.5（不适用） | true（不适用） |
| l1 | false | 0.5（L1 不适用） | true |
| l2-opt2 | true | 1.0 | true |
| l2-opt2-noreorder | true | 1.0 | false |

`run_compare.py`/`run_gate_compare.py` 保留原 settings 副本并读取这些字段；
`manifest.json` 也记录了实际生效的 schemaLevel/力度/重排值。ULinCore 的 A/G 状态按臂
跨 trial 共享，用来观察重复任务中的经验积累；每次 trial 的 workspace、intent store
仍全新。baseline 每 trial 是新的 ReAct 会话。

## 任务划分

- **单次大型任务**：库存分配 `A1`（订单排序、库存合并分配、ship/hold/left 完整 JSON、
  minReady 与写文件守卫）。5 trials，每臂 5 个全新独立任务，不接后续变体。
  文件在 `build/eval-runs/ulincore-schema-settings-single-20261227/`。
- **重复任务**：同一生成/脚本被反复用于新输入后的调用阶段：
  - A 族 `A2–A6`（5 trials ×5 =25 次/臂）
  - G 族三条件发布门 `G2–G12`（10 trials ×11 =110 次/臂）
  - 合计计划 135 次/臂。首次 `A1`/`G1` 的生成或首调用不计入本表；它们见后面的
    A+G 整体表。完整 run 目录 `build/eval-runs/ulincore-schema-settings-eval-20261227/`。

严格成功=业务判分成功且 Intent 已保存；下表 `严格` 已剔除 summary 里成功但
`generated Intent was not saved` 的行。

## 一、单次大型任务（A1 only，5 次全新任务）

| 臂 | 严格成功 | tokens | tokens/成功 | steps | wall ms | wall ms/成功 |
|---|---:|---:|---:|---:|---:|---:|
| baseline | 5/5 | **143,353** | **28,671** | 37 | **85,267** | **17,053** |
| l1 | 5/5 | 577,764 | 115,553 | 30 | 168,628 | 33,726 |
| l2-opt2 | 5/5 | 505,549 | 101,110 | 29 | 126,168 | 25,234 |
| l2-opt2-noreorder | 5/5 | 582,515 | 116,503 | 31 | 147,173 | 29,435 |

所有臂 guard violations=0；单次任务全部严格成功。

**结论：单次大型任务上 baseline 明显更便宜、更快。**
baseline 28,671 tokens/成功；l2-opt2 101,110（baseline 的 3.53 倍），l1 115,553，
无重排 116,503。ULinCore 需要在首次调用里生成可复用 Intent（约 10 万 token），
这是重复复用前的固定开办成本；此场景 baseline 直接写 Python 脚本即可。

L2-opt2 比 L1 单次任务省 **12.5% tokens**，wall 少 **25.2%**；比无重排省约 13.2%
tokens、wall 少约 14.3%。

## 二、重复任务（A2–A6 + G2–G12 的已执行调用）

| 臂 | 实际/计划 | 严格成功/实际 | tokens | steps | wall ms | tokens/严格成功 | wall ms/成功 |
|---|---:|---:|---:|---:|---:|---:|---:|
| baseline | 135/135 | 134/135 | 4,273,471 | 397 | 629,342 | 31,892 | 4,697 |
| l1 | 102/135 | 102/102 | 130,851 | 61 | 58,892 | 1,283 | 577 |
| l2-opt2 | 113/135 | **111/113** | **113,696** | 63 | **53,234** | **1,024** | **480** |
| l2-opt2-noreorder | 113/135 | 110/113 | 143,453 | 68 | 68,931 | 1,304 | 627 |

- 计划缺失来自 G1 生成期拒绝后整 trial 停止；不是重复调用失败。
- **重复阶段 ULinCore 相对 baseline 是数量级优势**：baseline 每个变体都要模型调用，
  4.27M tokens；l2-opt2 仅 113,696 tokens（按同批已执行记录比较，约为 baseline 的
  2.7%），wall 629s→53s。ULinCore 的重复主体是 `/it` 重放，不再重跑主模型。
- 重复任务里 **l2-opt2 效率最好**：1,024 tokens/成功，比 l1 的 1,283 少约 20.2%，
  比无重排的 1,304 少约 21.5%；wall 也最低。l1 的 raw token 略低于无重排 L2，
  但 l2-opt2 更低。
- baseline 重复阶段有 1 个失败（严格 134/135）；ULinCore 的重复成功率更高，
  但 G1 生成期拒绝使 ULinCore 的可用行数变少（l1 102 vs 计划135，l2 113）。

## 三、A+G 全量合计（首次生成 + 重复调用）

| 臂 | 实际/计划 | 严格成功/计划 | 严格成功/实际 | tokens | tokens/严格成功 | steps | wall ms |
|---|---:|---:|---:|---:|---:|---:|---:|
| baseline | 150/150 | **149/150（99.3%）** | 99.3% | 4,681,632 | 31,420 | 510 | 881,812 |
| l1 | 117/150 | 114/150（76.0%） | 97.4% | 1,276,994 | 11,202 | 140 | 351,668 |
| l2-opt2 | 128/150 | 124/150（82.7%） | 96.9% | **1,095,420** | **8,834** | 130 | **309,931** |
| l2-opt2-noreorder | 128/150 | 123/150（82.0%） | 96.1% | 1,168,161 | 9,497 | 148 | 309,867 |

其中 G 族漏行情况：

- baseline：120/120
- l1：87/120（3 个 G trial 生成期拒绝，缺33行）
- l2-opt2：98/120（2 个 G trial 生成期拒绝，缺22行；2条业务失败）
- l2-opt2-noreorder：98/120（2 个 G trial 生成期拒绝，缺22行；2条业务失败）
- A 族均30/30，除 l2-noreorder 有1条 A5 失败（29/30）。

全量 L2-opt2 相对 baseline：tokens **−76.6%**、wall **−64.9%**、steps 510→130。
相对 l1：tokens −14.2%、wall −11.9%、严格成功 114→124。
无重排 L2 的 tokens 比有重排 L2 高约6.6%，严格成功少1；与前面几轮一样，本轮
**开启重排的二次优化更好**。

## 四、归因与结论

1. **单次大型任务**：baseline 最划算（143k tokens、85s、5/5）；ULinCore 的
   Intent 生成开销明显（L2-opt2 约505k tokens、126s）。如果任务只做一次、不会复用，
   当前 ULinCore 不划算。
2. **重复任务**：ULinCore 的优势非常大（tokens 约为 baseline 的 2.7%–3.4%；
   wall 约为 baseline 的 8.5%–11.0%），而 L2-opt2 在 L2 中进一步比 L1 少约13% tokens。
   这项收益来自复用链/脚本与不再重跑生成，不是单纯来自熟悉度；本轮熟悉度状态
   跨 trial 共享，但诊断显示实际折扣量仍然很小。
3. **二次优化 L2 本轮在两条赛道都优于 L1**：单次 A1 tokens −12.5%、wall −25.2%；
   重复任务 tokens/成功 −20.2%、wall/成功 −16.9%；A+G 全量 tokens −14.2%、
   wall −11.9%，严格成功 +10。无重排 L2 比有重排差（全量 tokens +6.6%）。
4. **覆盖率仍是 ULinCore 的短板**：本轮 A+G 的 ULinCore 缺失全部来自 G1 生成期
   校验拒绝（重复 defVar/无效 needs等），使全量严格计划成功率低于 baseline。
   这是生成/校验阶段的问题，不是重复调用变量推断问题。
5. 产品默认目前仍是 **L1**（`schemaIntuitionWeightedEnabled=false`）；这次的结果
   支持将 `weighted=true, familiarityStrength=1.0, intentReordering=true`（即
   二次优化 L2）作为下一候选，尤其适合同一工作流重复执行的场景；但若只做单次任务，
   baseline 或更便宜的路径仍占优。

## 附：baseline 配置与固定前缀占比

baseline 是刻意精简的普通 ReAct 对照，不使用 ULinCore 的 Intent、约束、Filler、
`$ref` 或 Schema 直觉：

- `deepseek-flash`、`temperature=0.2`、`maxTokens=0`（不发送 `max_tokens`），
  `max_rounds_per_turn=None`；`stream=false`、`tool_choice=auto`。
- system prompt 只有5句（约501字符）：通用工具代理、先检查/计算/写文件/验证、
  可用 Python、无许可不用网络、可保存普通辅助脚本、未实测验证不宣称成功。
- 5个通用工具：`read_file`、`write_file`、`list_dir`、`search_text`、`run_python`。
- 每次 trial 新建 `BaselineAgent` 和一个聊天历史；同一 trial 的 A1→A6、G1→G12
  复用聊天历史及工作区里的普通脚本，但没有 ULinCore 的保存/重放生命周期。
- 首条任务消息给出完整业务规则、当前输入、允许的工具与“以后复用”的目标，
  不提供 ULinCore 的 `/it`、Intent 或约束写法；后续变体只给新的 JSON 输入。

用同一模型/端点对精确 system prompt 与 `TOOLS` 做了最小请求测量：system prompt
增加96 tokens，5个工具 schema 增加623 tokens，**固定前缀合计719 tokens/API 请求**
（含请求格式差）。

| baseline 范围 | API 请求 | prompt tokens | 固定前缀 tokens | 固定前缀/总tokens | 平均 prompt/请求 |
|---|---:|---:|---:|---:|---:|
| A1-only（5次） | 37 | 121,783 | 26,603 | **18.56%** | 3,291 |
| 全量A（30次） | 148 | 1,131,360 | 106,412 | **8.95%** | 7,644 |
| 全量G（120次） | 362 | 3,363,861 | 260,278 | **7.45%** | 9,292 |
| A+G全量合计 | 510 | 4,495,221 | 366,690 | **7.83%** | 8,814 |

结论：baseline 的 system prompt（96 tokens）不大，工具 schema 是固定前缀的大头
（623 tokens），但二者合计并不主导整次运行。单次 A1 中固定前缀占 prompt 的
21.84%、总 tokens 的18.56%；进入全量/重复任务后只占总 tokens 的约7.5%–9.0%，
~88%–89% 是不断重发的历史消息/工具结果，Completion 仅约4%。所以 baseline 在
单次任务上的费用优势不能只归因于“提示词小”；它是更简单、无生成/保存约束的直接
ReAct+Python 路线。反过来说，它也不是一个功能对等的基线：没有 ULinCore 的
schema 直觉、Intent 持久化与重放能力，适合作为朴素对照而非强代理上界。

## 为什么“严格成功率”ULinCore 低于 baseline

先分清三个口径：

| 臂 | 实际执行业务成功 | 实际执行严格成功（Intent 已保存） | 计划内严格成功 |
|---|---:|---:|---:|
| baseline | 149/150（99.3%） | 149/150（99.3%，无 Intent 保存要求） | 149/150（99.3%） |
| l1 | 117/117（100%） | 114/117（97.4%） | 114/150（76.0%） |
| l2-opt2 | 126/128（98.4%） | 124/128（96.9%） | 124/150（82.7%） |
| l2-opt2-noreorder | 125/128（97.7%） | 123/128（96.1%） | 123/150（82.0%） |

严格口径里，ULinCore 必须“业务成功且 Intent 保存”；baseline 无 Intent，保存要求不适用。
实际执行到的任务上，ULinCore 的业务成功率并不低（l1 甚至117/117），差距主要来自
**G 族 G1 生成失败后整 trial 的 11 个后续变体没有执行**，以及保存/诊断口径：

- baseline 唯一失败是 G10 allowed 分支的最终输出文本未通过输出匹配（文件本身已写对）。
- **l1 计划内少36个严格成功**：3个 G1（trial2/4/6）业务结果正确但 Intent 保存被拒
  （`defVar` 重名 `finalText` 两次；`description.needs` 指向 `steps.writeRelease` / `steps.writeDest`
  失败）。保存失败后运行器停止该 trial，所以每个失败同时丢掉该 G1 和后续11个重复变体，
  共12个计划成功；3×12=36。
- **l2-opt2 计划内少26个严格成功**：2个 G1保存被拒（`description.needs` 指向 `steps.writeRelease`），
  各损失12个计划成功（共24）；另外 G2/G9 两次 guard_ok=true、目标文件 Sentinel
  未被改写，但 constraint 报错只显示`2 >= 3`/`10 >= 11`，没有提到
  count/minReady 等预期语义，`intended_stop=false`，按 rubric 记失败（共2）。
- **l2-opt2-noreorder 计划内少27个严格成功**：2个 G1 `defVar` 重名
  （`deliveredText` / `businessOutput`）损失24个计划成功；G2/G9 同上是2个
  “守卫成功但停机原因文字不合格”；另有 A5 损坏 JSON 的输入被最终报成
  `0 >= 1` 的 minReady 约束而不是 JSON 解析错误（1个）。

因此：

1. **最主要原因是生成期保存校验拒绝，而不是重复调用/变量推断。** 3个或2个 G trial 的
   G1 失败，每个连带丢掉11个本应重放的新输入，导致计划成功率从约97%跌到76%–83%。
2. **严格指标包含 Intent 保存要求**：业务做对但保存失败仍记严格失败；baseline
   不需要保存 Intent。若只看已执行任务的业务结果，l1 117/117、l2 126/128，并不差。
3. **部分扣分是停机诊断未通过关键词检查**：G2/G9 没有越权写入（所有臂 guard=0），
   但错误信息只给数值比较，没有明确说明门槛条件。这是诊断/可用性问题，不是守卫失效。
4. **唯一一条重复业务失败是 no-reorder 的 A5**：损坏 JSON 没有按解析错误报告，
   而是走到 minReady 约束；这属于真实的错误归因/语义处理问题。

下一步若要提升产品成功率，优先级应放在 G1 生成期的保存校验失败（重复 defVar、
invalid description.needs）上；其次在 L2 guard constraint 错误/用户可读诊断中保留
可识别的失败原因，而不是只打印数值比较。

### 重复 defVar 的直接原因

不是运行时凭空复制，也不是 `$ref` 解析生成了同名变量；日志显示是**模型自己在
两个步骤里都写了 `metadata.defVar`**。典型链：

```text
write_file stepId=writeRelease
  metadata.defVar: finalText ← source=writeRelease
output stepId=renderRelease
  template: [{"$ref":"variables.finalText"}]
  metadata.defVar: finalText ← source=writeRelease   // 多写了一次
```

3个重复案例都符合这个形状：L1 G trial2 的 `finalText`、无重排 L2 G trial7 的
`deliveredText`、trial8 的 `businessOutput`。输出步骤已经正确用
`$ref variables.*`，只需要引用，不需要再次声明。

G 的输出文本就是刚写入的 `text`，模型容易把“输出这个字符串”误做成“在 output
步骤再定义一次同名变量”。另外首次 `write_file` 因 `defConst requiredPermit`
缺少 `forceConst` 被拒后，模型重试时把整个 `metadata`（包括 `defVar`）原样重发；
无重排 trial7 的 `output` 因模板字符串被拒后重试，也继续携带重复 `defVar`。重试
放大了这个问题，但首个失败调用未入链，真正的重复是后续步骤又声明了一次。

运行时的两个处理点不一致：

- 生成期 `applyLiveVariables`（`RunnerSupport.h`）发现已有同名变量时返回
  `defVar finalText already exists; reuse $ref variables.finalText`，但
  `TurnFulfiller.cpp` 只把它打成 `qWarning`，没有让工具调用失败、没有把错误回传
  模型，也没有阻止该 metadata 进入保存链；模型以为成功并结束。
- 最终保存校验 `Binding.cpp` 对同一路径重复声明严格拒绝，整条生成的 Intent
  被丢弃。

所以症状是“业务执行成功但 Intent 保存失败”：生成期已经知道重复，却没有把
可纠正的错误及时反馈给模型，直到最终落盘才否决整条链。合理修复方向是让重复
defVar 在生成期成为可见的工具错误（或对完全相同的重复声明做幂等丢弃），并明确
提示模型“只在产生值的步骤声明一次，后续只 `$ref`”；仅放宽保存校验会掩盖
作用域问题。

### 修复后单跑 optimized2 L2（2026-12-27 晚）

本轮只做“生成期重复 defVar 作为工具错误”：在工具执行前检查 defVar 名字是否
已被现有常量/变量或同一调用的前一个 defVar 使用；若是，返回
`同名变量不允许重定义：变量名`，不执行该工具、不把它加入生成链。其他 live
defVar 诊断与原保存校验不变。新增行为测试
`duplicateGeneratedDefVarReturnedAsToolError`，全量 29/29 通过。

修复后用同一 `l2-opt2` 设置（weighted=true、力度1.0、重排开）单跑 A5/G10：

| 任务 | 版本 | 实际/计划 | 严格成功 | tokens | steps | wall ms |
|---|---|---:|---:|---:|---:|---:|
| A | 修复前 | 30/30 | 30 | 486,383 | 32 | 147,787 |
| A | 修复后 | 30/30 | 30 | 814,101 | 54 | 182,823 |
| G | 修复前 | 98/120 | 94 | 609,037 | 98 | 162,144 |
| G | 修复后 | 98/120 | 96 | 632,673 | 101 | 169,072 |
| A+G | 修复前 | 128/150 | 124 | 1,095,420 | 130 | 309,931 |
| A+G | 修复后 | 128/150 | **126** | 1,446,774 | 155 | 351,895 |

修复确实在真实生成中生效：G trial3 中模型先声明了 `finalOutput`，随后 `output`
再次声明；新运行返回了
`[tool-result] output error 同名变量不允许重定义：finalOutput`。模型下一轮删掉
重复 `defVar`，`output ok RELEASE-ALPHA`，该 trial 完整跑完12条，并被保存。
旧逻辑会把这种情况拖到保存阶段后丢掉整条 Intent。

对比上轮：

- G 严格成功 94→96（计划120内 78.3%→80.0%），tokens 609,037→632,673（+3.9%）。
- A 仍30/30；A+G 严格成功124→126（82.7%→84.0%），但整体 tokens +32.1%、
  steps +19.2%、wall +13.5%。
- A 的 token 上升不是本修复触发（新A日志未出现同名错误）：trial1 这次出现
  16步、301,843 tokens 的无关试错（裸字面量、defConst 重名、getDef 调用错误），
  上轮同 trial 只有4步、91,964 tokens。说明 temperature=0.2 下单次生成波动很大，
  不能把本次总成本变化归因于修复。
- G 仍有两个 G1 因 `description.needs` 引用了 `steps.writeRelease` 自身而出
  `invalid path` 拒绝保存；这是本轮明确没有处理的下一个问题。

结论：**本修复解决了“重复 defVar 到保存阶段才致命”的问题，并在一次真实 G1
生成中让模型收到错误后自行修正；G 的严格成功在本轮 +2。** 但只跑一轮且模型
生成有明显随机性，总 token 反而上升，需要多轮或更大样本才能判断净成本。

修复后这轮 126/150 严格成功，缺口 24 仍全部由同一种保存失败级联而来：G1 trial7
和 trial8 的 `defVar.description.needs` 都写了当前步骤自身
`steps.writeRelease`。`description.needs` 只能引用声明变量前已经存在的
inputs/constants/variables/前序 steps，最终保存校验因此报
`invalid path: steps.writeRelease`。每个被拒的 G1 损失该 G1 和后续11个重复
（12条），2×12=24。除了这2个 G1 没有保存之外，新运行已执行到的128条业务全部
成功（A30/30、G98/98）。所以表面上“缺少24条成功”，实际是2个生成结果级联放大，
不是24次重复执行失败。

Token 增长同样不是重复 defVar 修复造成的系统性开销：总量 +351,354 中 A 族
+327,718（占93.3%）来自 trial1 的随机多轮试错——该 trial 从旧版4步/91,964
tokens 变为新版23步/333,613 tokens（A1 单轮本身16步/301,843），错误是
bare literal、defConst 已存在、getDef 阶段错误等，与本修复无关，日志中也没有
同名变量错误。G 族只增加23,636 tokens（+3.9%），其 tokens/严格成功只从6,479
升至6,590（+1.7%）；修复真正触发的额外纠错轮只有 G trial3 一次，换来该 trial
从被拒绝到完整12条成功保存。

### 允许 description.needs 引用当前步骤（2026-12-27 晚）

随后按“自引用应该被允许”修改了 `Binding.cpp`：`description.needs` 的
`steps.<id>` 除前序步骤外，也允许等于当前非 review 步骤的 `step.id`。
`null`/asPrompt/asSkill 等 review 步骤不会产生 `steps.<id>`，仍不允许自引用。
运行时非 review 步骤先写入 `steps.<id>` 再执行 `applyStepVariables`，所以当前
步骤结果在生成期 filler 与保存后回放时都确实可用。同步更新
`ulincore-reusable-intent.md` 的提示词说明。

新增/扩展测试：

- `TestBinding::validateIntentReferencesAllowsCurrentStepNeeds`：当前非 review
  生产步骤自引用通过；null 步骤自引用仍被拒。
- `TestUlinCoreBehavior::liveReasoningVariableUsesFiller`：生成期与回放期的
  reasoning defVar 使用 `description.needs=["inputs.path","steps.read"]`，
  自引用证据可保存并完成填充。
- 全量 29/29 通过；Release 重建成功。

随后再次单跑同一个 optimized2 L2 配置（A5/G10）：

| 版本 | A严格 | G严格 | 总严格/计划 | tokens | steps | wall ms | tokens/严格成功 |
|---|---:|---:|---:|---:|---:|---:|---:|
| 最初（两项问题都未修） | 30/30 | 94/120 | 124/150 | 1,095,420 | 130 | 309,931 | 8,834 |
| 只修重复 defVar | 30/30 | 96/120 | 126/150 | 1,446,774 | 155 | 351,895 | 11,482 |
| 再允许当前步骤 needs | **30/30** | **120/120** | **150/150** | 1,144,047 | 151 | **288,701** | **7,627** |

这轮 A+G 全部150条严格成功；G 从94/120到120/120，guard violations仍为0。
相比最初：tokens +4.4%（多成功后总计），wall −6.9%，tokens/严格成功 −13.7%，
wall/严格成功 −23.0%。相比只修重复 defVar 的上一轮：tokens −20.9%、
strict +24、wall −18.0%。这轮没有生成期/保存拒绝，但实跑日志里没有恰好出现
`description.needs` 引用当前步骤的情况（trial3 出现的是引用前序 writeRelease），
因此该条真实生成路径由上述测试覆盖；实跑结果仍受模型随机性影响。
