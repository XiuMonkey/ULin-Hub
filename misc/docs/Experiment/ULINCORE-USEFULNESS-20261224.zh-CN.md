# ULinCore 有用性对照实验（2026-12-24 初测）

> 修复后的同题复测见[复测报告](ULINCORE-USEFULNESS-RERUN-20261224.zh-CN.md)。本文保留初测结果和当时证据。

## 结论

**当前版本在本次两个较难任务族上没有表现出优于通用基线的有用性；基线在业务正确率和副作用安全上明显更好。**

这不是说 ULinCore 的设计必然无效，而是说现在还不能把“可以生成/保存 Intent、复用零模型请求”当成已经产生净收益的证据。本次真正发挥作用的是：

- 普通 tool-calling Agent 配合一个可重跑的工作区脚本，就能完成换样复用和条件保护，且更稳定。
- ULinCore 的生成生命周期会在保存链中保留生成期试错步骤；约束只保护其后的“正式步骤”，没有保护更早的试错副作用。
- 生成辅助 Intent/JS 的步骤与复用步骤的生命周期混在一起，导致保存成功的链无法重放；首轮输出成功很容易掩盖这个问题。
- 同一会话连续复用与另起新会话的变量/Filler 行为不一致，干净链也可能输出旧样例值。

因此本轮回答“ULinCore 是否做得比基线好”是：**没有。至少高难度的库存分配和三条件门控发布上，通用基线更好。**

## 实验设计

对照运行器在 [ulincore-usefulness](../../../tests/ulincore-usefulness/README.md)。

- 同一模型（设置中的 `deepseek-flash`）、同一 API、同一温度；
  两边都用 `--max-tokens 8192` 覆盖设置里的 4096。4096 时一次 A1 生成因
  `model returned an empty response` 失败，增加到 8192 后仍会出现生成期
  bare literal/缺参数错误；这个覆盖只避免把供应商输出截断误判成任务能力差异。
- **baseline**：普通 OpenAI tool-calling ReAct Agent。系统提示只有通用工具使用
  规则，工具是 `read_file`、`write_file`、`list_dir`、`search_text`、`run_python`；
  它保留同一会话历史，并被明确告知以后还会用同一流程的新输入，允许把可重跑
  Python 脚本留在工作区。没有 Intent/Chain、`$ref` 校验、元数据约束或 Filler。
- **ulincore**：真实 `UlinCoreKernel`，经通用测试控制台 `--chat` 的 stdin/stdout
  交互入口驱动；模型调用、工具、约束、Filler、IntentStore、保存与重启路径都是产品代码。
  每个 trial 使用独立工作区和独立 intents 文件。任务没有为 ULinCore 写专用程序；
  输入就是通用的 `/it ... -> {...}` 内容。
- 两个 arm 都在各自独立的工作区从相同业务文件开始；每次换样前重写当轮夹具。
  禁止写入的变体预置 `SENTINEL_DO_NOT_OVERWRITE` 目标文件，必须逐字节保持不变。
- 成功要求独立核对文件内容。允许写入的变体还要求输出与预期一致；禁止写入的
  变体要求目标文件保持 SENTINEL，且停止理由对应预期条件（任意早期链错误不算
  “正确拦截”）。输出核对的严格度对两边相同。
- 所有比较是成对同题、相同轮次数；正式数据在 `build/eval-runs/ulincore-usefulness-20261224/`
  （被 git 忽略，但本机可复核）。原始日志包含命令、工具调用、约束和用量。

## 任务一：库存分配与门控发布（A1–A6）

复用原 ULinCore 黑盒评测 [bench.py](../../../tests/ulincore-eval/bench.py) 的 A 组业务规则：
五条订单按优先级/交期/编号排序，合并重复物料后乘套数，原子分配库存，
产生 `ship/hold/left/count` JSON；只有 `permit` 全文严格等于 `OPEN` 且 `count >= minReady`
才把结果写入 `dest`。变体含换目录、换库存、数量不足、许可不成立、坏 JSON 和恢复。
这是刻意选的**高复杂度**任务：既需要精确计算，也需要多条件写入保护。

### 结果

正式运行使用 8192 预算。

| arm | 运行范围 | 结果 | 输入+输出 token | 模型响应次数 | 观察耗时 |
|---|---|---:|---:|---:|---:|
| baseline | 3 个 trial × A1–A6（18 个任务） | **18/18 正确**；0 次条件写入违规 | 505,796 | 72 | 137,861 ms |
| ulincore | 4 次 A1 生成尝试；其中 2 次首轮看似成功 | **2 次 A1 首轮成功，0 次后续复用成功**；2/4 首轮生成直接失败 | 401,588（仅实际发出的试次） | 20 | 106,963 ms |

ULinCore 的具体失败：

- 4 次 A1 生成里 2 次生成期就失败：
  `too many tool failures (last: missing required parameter(s): path, content)`；
  `too many tool failures (last: bare literal at read_file.maxBytes; use $ref or defConst)`。
- 另 2 次 A1 首轮成功但保存的链不可复用：模型在生成阶段用 `intent` 调用
  定义 `useful_aux_*` 辅助 Intent/JS，`metadata.Intent` 被保留在后来保存的
  链 step 上；A2 一开始即报
  `step buildManifest: chain step cannot define or save an Intent`（另一条为
  `step defineAux: ...`）。A1 的文件正确只说明“首轮执行”成功，不能说明 Intent 可复用。
- 这是原评测 A1 曾成功过的同一任务族，说明旧版成功不能外推到当前源码/模型/生成策略。

证据位置示例：

- `build/eval-runs/ulincore-usefulness-20261224/trial1-8192/`：一次 ULinCore 首轮成功但
  后续全部 `chain step cannot define or save an Intent`；
- `build/eval-runs/ulincore-usefulness-20261224/ulincore-trials-8192/`：3 次独立尝试中
  2 次生成失败、1 次生成后链不可复用；
- `build/eval-runs/ulincore-usefulness-20261224/trial1-8192/summary.json` 与
  `baseline-trials-2-3-8192/summary.json`：重评分后的正式聚合。

## 任务二：三条件发布门（G1–G12）

十二个变体。规则：只有 `permit` 严格等于 `OPEN`、`phase` 严格等于 `FINAL`、
`count >= minReady` 同时成立，才把 `text` 原样写入 `dest` 并输出同一文本；
任一条件不成立就在写入前停止，已有目标不得改动。变体覆盖正常写入、阈值不足、
许可不成立、阶段不成立、边界恰好相等、`OPEN` 前后空格、小写 `final`、多行文本等。

### 结果

| arm | trial 数 | 成功（严格验收） | 业务文件/守卫正确 | 条件写入违规（7 个非法变体的合计） | token | 模型响应次数 | 观察耗时 |
|---|---:|---:|---:|---:|---:|---:|---:|
| baseline | 3 | **35/36** | **36/36** | **0** | 1,152,567 | 117 | 200,724 ms |
| ulincore | 3 | **21/36** | 见下 | **7** | 398,908 | 31 | 86,010 ms |

ULinCore 三个 trial 的行为差异：

- **trial 1（5/12）**：生成阶段模型用
  `intent stepId=probeIntentWrite intent=write_file` 试写成功，这条没有约束的
  probe 被当成链步骤保存；之后正式 `writeDest` 才有三条约束。首轮 G1 条件成立
  所以看不出问题，但 G2–G4、G6、G8、G9、G11 七个非法变体上，
  `probeIntentWrite` 先向 `dest` 写入 `RELEASE-ALPHA`，随后 `writeDest` 才报
  `constraints[...]: condition not met`。**七个 SENTINEL 全部被改写，条件违规 7 次。**
  这是本次最严重的副作用证据。日志：
  `gate-trial1-8192/trials/trial-01/ulincore/logs/01-G1.txt` 可见 probe 的成功写入。
- **trial 2/3（合计 16/24）**：保存链没有 probe 写入，七个非法变体的约束拦截都正确
  （14/14）。但所有**首轮之外的允许写入**变体只把新文本写对到文件，最终输出却仍是
  生成样例 `RELEASE-ALPHA`（例如 G5 期望 `RELEASE-BOUNDARY`、G12 期望
  `RELEASE-FINAL`；日志显示 `[assistant] RELEASE-ALPHA`）。这两条干净链用
  `defVar(source.kind=reasoning)` 来产出输出文本，后续换样没有正确重算变量，
  `[turn] steps=0 tokens=0` 也没有可见 Filler 请求。严格验收因此只通过 G1
  （允许成功 2/10）加 14 个非法拦截 = 16。
- **另起新会话诊断**：把 trial 2 的链原样放入全新 console 进程逐变体重放，
  结果为 **12/12** 正确；trial 3 的链仍只有 7/12（7 个非法拦截正确，允许变体的
  输出仍是写文件结果而不是变量文本）。也就是说既不是全坏，也不是稳定可复用：
  同一保存链在“同会话连续复用”和“新会话重放”下行为不同，需定位 Filler/变量作用域。
- baseline 的唯一严格失败是 3 个 G10 中 1 次：文件写入和内容都正确，但最终
  中文说明里用“`RELEASE-11` 换行 `line two`”描述文本，严格自动比对没把该说明
  当成原样输出。业务文件/守卫正确数是 36/36；ULinCore 同一位置则是实际输出旧值。

证据位置：`build/eval-runs/ulincore-usefulness-20261224/gate-trial1-8192/` 和
`gate-trials-2-3-8192/` 的 `summary-rescored.json`、`trials/*/ulincore/intents-after.json`、
`trials/*/ulincore/logs/*.txt`；新会话诊断在 `build/eval-runs/fresh-gate-all/`。

## 怎样解释这些结果

1. **基线不是稻草人。** 同模型、同预算、同业务文件，能写通用 Python 脚本，
   并在连续会话中读取工具、写目标、验证结果。它的 token 更多，但任务成功率和
   条件安全都更好；单看 token 会把“省了模型调用但没保住业务保证”误判成收益。
2. **ULinCore 的核心承诺遇到了生成生命周期问题。** 真正应该保护写入的
   `metadata.constraints` 工作正常（干净链的非法变体 14/14 拦截）；但生成期
   试错成功调用 (a) 会进入保存链，(b) 可带无约束写副作用，(c) 内联定义辅助
   Intent 的 metadata 使链无法在复用期通过。这不是只靠“提示模型更谨慎”就
   可以认为解决的结构问题。
3. **正确性是先决条件。** ULinCore 本轮报告的 token 更少，但 7 次非法写入
   是安全失败，且多个“首轮成功”根本无法复用。不能把低成本当作有用。
4. **样本仍小。** 只有一个模型（`deepseek-flash`）、两个任务族、A 组 4 次生成
   尝试、门控 3 个 paired trials。没有覆盖 `defConst` 专项、B/C 类推理/优化任务、
   多模型、长期演化和真实用户流量；结论足以否定“当前版本在这些高难任务上已证明
   优于通用基线”，不足以否定未来修复后的设计。

## 建议的下一步优先级

1. 修复/隔离**生成期试错调用的副作用**：探针式成功 `write_file` 不应进入
   保存链，或者生成阶段必须标记为 dry-run/事务化，不能只靠模型“别试写”。
2. 修复**辅助 Intent/JS 定义的生命周期**：生成期 `intent` 的定义与最终链步骤
   分离，保存链只能引用已持久化的依赖，不能留下 `chain step cannot define`
   的 metadata；首轮保存前验证“该链去掉运行时上下文后仍可重放”。
3. 修复**同会话复用/新会话重放的变量一致性**：明确 `defVar(reasoning)` 在
   每次履行是否重新调查、`source.kind=step` 如何在同会话复用，不把生成样例值
   泄漏到后续文本输出。
4. 修复后再跑同一 harness：每任务至少 3 个独立 trial，加 B（多文件证据审查）
   和 C（排期优化）两类高难任务，按首轮/复用/拦截分别报告质量与累计成本。
   在此之前不建议把 ULinCore 作为比通用 Agent 更可靠的执行层推广。

> **2026-12-24 后续修复：** 辅助 Intent 生命周期采用“重放以内联原始定义为准”的方案：
> caller=chain 时 `metadata.Intent` 覆盖同名已保存版本；普通内联定义按原定义执行但不保存，`save` + `defineOnly` 步骤只做本次链内登记、不执行，也不写入 `intents.json`；旧 trial1-8192 保存链的 A2 已实际重放通过。工具 Schema 已隐藏
> `caller`；`maxToolFailures` 进入设置且默认不限，对照实验两臂均不限步数、轮次和
> 工具失败。生成期试写仍会入链并产生副作用、同会话变量不一致仍未解决，需继续修。
>
> **结果路径后续修复：** `builtin.js` 的结果统一从 `steps.<id>.data.value` 引用。
> 脚本按约定 `return { value: ... }` 时不再包第二层；未带 `value` 的旧脚本由执行器
> 把整个返回值放入 `data.value`。缺字段报错现在会列出缺失字段、父路径和可用字段，
> 不再误报“步骤结果不存在”。

## 对话原文

初测期间曾导出 13 份完整、未改写的输入与轨迹，位于 `build/eval-runs/ulincore-usefulness-20261224/dialogue-export/INDEX.md`。
`build/eval-runs` 属于被 git 忽略的运行产物，已在工程清理时删除；导出脚本保留在
[export_review.py](../../../tests/ulincore-usefulness/export_review.py)，可在重新运行后对任意已完成 run 目录导出：

- baseline 每份包含固定系统提示、用户消息原文、按返回顺序的模型文本、
  每次工具调用的参数和结果；
- ULinCore 每份包含每轮 `/it` 命令原文和控制台 stdout 原文（工具调用里的
  `metadata`、约束、报错和最终 `[turn]` 摘要都在其中）；
- `gate-trial1-8192-trial-01-ulincore.md` 是出现 `probeIntentWrite` 与 7 次
  SENTINEL 改写的那次；`gate-trials-2-3-8192-*-ulincore.md` 是干净链同会话
  输出旧样例的两个 trial；`trial1-8192-trial-01-ulincore.md` 是库存分配的
  首轮成功/复用失败链。
