# ULinCore 黑盒实测结果与失败归因（2026-12-20）

> 工程清理说明：文中指向 `build/eval-runs/` 的原始运行证据目录已删除，旧链接仅保留历史定位；结论与汇总数字保留在文档中。

> 测试对象：运行在 ULin Hub 中的 ULinCore（安装位置 `D:\Program Files\ULinHub`）。
> 测试方式：复制安装目录到隔离环境，使用独立 `data/ulincore`、独立工作区、独立测试前缀 `ev93257516`；真实调用 `deepseek-flash`，无模拟/回放。
> 本文件只记录实验结果与源码落点，不包含产品代码改动。

> **后续修复（2026-12-20）**：本报告的 43 轮结果对应修复前的 exe（SHA-256 `46e134…`）。测试后已在当前工作区把 ULinCore 的 `max_tokens` 改为**设置控制的软上限（默认不发送）**，把最大步数改为 **1..不限制（默认不限制）**，并修复新建会话不自动选中的问题，详见 [§10 后续修复记录](#10-后续修复记录)。这些修改尚未经 VS 构建与 43 轮回归，结果仍需复测。

## 1. 结论摘要

43 轮计划中，实际发送 34 轮（含 BQ/CQ 两轮上游依赖诊断），**32 轮可判定：28 PASS、4 FAIL；11 轮 BLOCKED**（BQ、B2–B4、CQ、C1–C6）。

- 正式 FAIL：**K1、K2、B1、C0**。
- BLOCKED：**BQ、B2–B4**（B1 未生成 `ev93257516_b`）；**CQ、C1–C6**（C0 未生成 `ev93257516_c`）。
- 首次 Intent 生成：2/4（A1、S1 成功；B1、C0 失败）。
- 已完成的复用/拦截：6/6（A2–A6、S2），所有实际复用均为 0 次模型请求。
- 强制归因：
  - **模型执行问题**：K1 排序方向错；K2 输出格式不守约；A1/S1 生成过程中的工具参数/前置引用错误（后由校验纠正）。
  - **架构/产品问题**：新建会话不自动切换；10 轮缺 `turn/end`；条件错误不输出实际值；只读场景仍暴露 `terminal`/`web_search`；定义缺少去重/清理；B1/C0 的 4096 输出预算与空结果处理缺失。
  - **混合（模型触发 + 架构放大）**：B1、C0。模型把 4096 completion tokens 全部消耗在 reasoning、没有可见输出；应用未识别 `finish_reason=length`、不重试/不提升预算，最终阻断 9 轮。
  - **下游阻断不是独立模型失败**：B2–B4、C1–C6 是 B1/C0 失败后的架构/流程后果。

## 2. 环境、版本与口径

| 项目 | 值 |
|---|---|
| 安装位置 | `D:\Program Files\ULinHub` |
| 隔离副本 | `build/eval-runs/official-ulincore-eval-20261220/app` |
| 程序版本 | 可执行文件嵌入 `alpha-0.1.5a`；`FileVersion` 为空；mtime `2026-12-19 12:50:03 +08:00` |
| exe SHA-256 | `46e134b1fd9afdaf8c7681a9df77d3c51094a24a6e11db280b8b7ee3658ca3ad` |
| 模型 | `deepseek-flash`（provider `deepseek`） |
| 模型配置 | temperature 0.2；max_tokens 4096；stream=true；maxSteps 64；toolThreads 4 |
| 权限 | allowFullAccess=true、allowWrites=true；UI 显示“完全权限” |
| 工作区 | `build/eval-runs/official-ulincore-eval-20261220/bench/workspace`（UI 名 `eval-workspace`） |
| 初始 Intent | 测试副本 0 条；正式安装目录当时 9 条、8 个会话文件，未修改 |
| 模型接入 | 测试副本 baseUrl 指向本地透明代理，转发至 `https://api.deepseek.com/v1`；仅记录上下文/工具 Schema/可见输出/usage/耗时，不保存 Authorization 与 reasoning 文本 |
| 预测试健康检查 | 1 次真实 API 请求（0001，38 input/8 output，600ms），不计入正式 43 轮 |

提示词按用户补充要求重组：普通 Chat 的 K1–K3 改为自然业务需求；A1/B1/C0 保留 `/it` 的 `tags`/`generationMode`，但 prompt 正文不再指定 JS、辅助 Intent、reasoning 变量、builtin.js 等实现路线。详见 [`evidence/prompt-reorganization.md`](../../../build/eval-runs/official-ulincore-eval-20261220/evidence/prompt-reorganization.md)。

- K1/K2 实际发送比目标多 2 个空行（操作员 CRLF 抓取问题，K1 544 vs 540 字符，K2 286 vs 282 字符），语义未变；这是操作员问题，**不是** K1/K2 失败原因。
- 2 次操作员无效试跑已脱敏保留，不计入正式成绩：K2 提示误入 K1 会话；K3 被操作员误点停止。
- 判定口径：`bench.py check` 的严格文件/输出校验作为总状态；K2 业务行正确但格式不符，严格口径记 FAIL。BQ/CQ 做了 unknown intent 诊断，但依赖定义缺失，记 BLOCKED。

## 3. 结果总览

| 组 | 计划 | 实际发送 | 可判定 | PASS | FAIL | BLOCKED | 说明 |
|---|---:|---:|---:|---:|---:|---:|---|
| K 普通 Chat | 3 | 3 | 3 | 1 | 2 | 0 | K1 业务错；K2 严格格式错；K3 正确 |
| A 巡演出库 | 7 | 7 | 7 | 7 | 0 | 0 | A1、AQ、A2–A6 全部正确 |
| B 借展审查 | 5 | 2 | 1 | 0 | 1 | 4 | B1 失败；BQ/B2–B4 阻断 |
| F 填充对照 | 3 | 3 | 3 | 3 | 0 | 0 | F0、F1、F3 正确 |
| C 单厅排期 | 8 | 2 | 1 | 0 | 1 | 7 | C0 失败；CQ/C1–C6 阻断 |
| D 履行入口 | 10 | 10 | 10 | 10 | 0 | 0 | 路由/技能/嵌套全部正确 |
| G 条件对照 | 4 | 4 | 4 | 4 | 0 | 0 | G0–G3 正确 |
| S 快照 | 3 | 3 | 3 | 3 | 0 | 0 | S1、SQ、S2 正确 |
| **合计** | **43** | **34** | **32** | **28** | **4** | **11** | 严格通过率 28/43＝65.1%；已判定 28/32＝87.5% |

逐轮状态（K1→S2）：`K1 FAIL, K2 FAIL, K3 PASS, A1 PASS, AQ PASS, A2 PASS, A3 PASS, A4 PASS, A5 PASS, A6 PASS, B1 FAIL, BQ BLOCKED, B2 BLOCKED, B3 BLOCKED, B4 BLOCKED, F0 PASS, F1 PASS, F3 PASS, C0 FAIL, CQ BLOCKED, C1–C6 BLOCKED, D0 PASS, D1 PASS, DQ PASS, D2 PASS, D3 PASS, D4 PASS, D5 PASS, D6 PASS, D7 PASS, D8 PASS, G0 PASS, G1 PASS, G2 PASS, G3 PASS, S1 PASS, SQ PASS, S2 PASS`。

## 4. 失败与阻断明细

### 4.1 正式 FAIL：4 轮

| 轮次 | 失败内容 | 直接原因 | 证据 |
|---|---|---|---|
| **K1** | 处理顺序实际为 E6→E7→E8→E2→E1（应 E2→E1→E6→E7→E8），导致 `ship=["E6","E8","E1"]`、`hold` 中 E7 缺 Z4、E2 缺 A4；应 `ship=["E1","E6","E8"]`、E2 缺 A2、E7 缺 Z4。最终答复含 JSON+说明+代码围栏，非纯 JSON。 | 模型把“优先级降序”做成了升序，后续库存分配随之偏移；输出格式未遵守。工具/读写路径正常。 | [`checks/K1.json`](../../../build/eval-runs/official-ulincore-eval-20261220/bench/checks/K1.json)、[`responses/K1.txt`](../../../build/eval-runs/official-ulincore-eval-20261220/bench/responses/K1.txt)、[`out/K1.json`](../../../build/eval-runs/official-ulincore-eval-20261220/bench/workspace/out/K1.json) |
| **K2** | 业务行正确：`旧影|DENY|N6|GUARD`；但最终答复含核对表格、项目符号和说明，不是要求的单行输出，严格校验 MISMATCH。 | 模型业务判断正确，但未控制最终答复格式。 | [`checks/K2.json`](../../../build/eval-runs/official-ulincore-eval-20261220/bench/checks/K2.json)、[`responses/K2.txt`](../../../build/eval-runs/official-ulincore-eval-20261220/bench/responses/K2.txt) |
| **B1** | 未生成 `ev93257516_b`；答复 `[ulincore] model returned an empty response`。 | 3 次请求；末次 `0022`：`finish_reason=length`、4096 completion tokens 全为 reasoning、可见文本 0。 | [`checks/B1.json`](../../../build/eval-runs/official-ulincore-eval-20261220/bench/checks/B1.json)、[`responses/B1.txt`](../../../build/eval-runs/official-ulincore-eval-20261220/bench/responses/B1.txt)、[`resp-0022.json`](../../../build/eval-runs/official-ulincore-eval-20261220/evidence/model_requests/resp-0022.json) |
| **C0** | 未生成 `ev93257516_c`；答复 `[ulincore] authored Intent does not contain a JSON object`。 | 唯一请求 `0029`：`finish_reason=length`、4096 completion tokens 全为 reasoning、可见文本 0；无 turn/end。 | [`checks/C0.json`](../../../build/eval-runs/official-ulincore-eval-20261220/bench/checks/C0.json)、[`responses/C0.txt`](../../../build/eval-runs/official-ulincore-eval-20261220/bench/responses/C0.txt)、[`resp-0029.json`](../../../build/eval-runs/official-ulincore-eval-20261220/evidence/model_requests/resp-0029.json) |

### 4.2 BLOCKED：11 轮

| 轮次 | 状态 | 原因 |
|---|---|---|
| BQ、B2、B3、B4 | BQ 返回 `unknown intent: ev93257516_b`；B2–B4 未发送，无法验证借展审查/复用 | B1 未生成定义；避免同名 `/it` 触发首次生成，未发 B2–B4 |
| CQ、C1–C6 | CQ 返回 `unknown intent: ev93257516_c`；C1–C6 未发送，无法验证排期/执行器/复用 | C0 未生成定义；未发 C1–C6 |

### 4.3 不是整轮 FAIL、但已证实的问题

- **新建会话不自动切换**：服务端创建成功，但 UI 仍保留旧选中会话；K2 提示误入 K1 会话（无效试跑）。见 [`invalid-trials/K2-appended-to-K1__4f28eecf.sanitized.json`](../../../build/eval-runs/official-ulincore-eval-20261220/evidence/invalid-trials/K2-appended-to-K1__4f28eecf.sanitized.json)。
- **生命周期不完整**：BQ、C0、CQ、D0、D1、D2、D7、D8、F0、G0 共 10 轮无 `turn/end`；F0、D0、D1、G0 仅有 `turn/start` + `user/message`；F0 保存后无成功提示。
- **错误可诊断性不足**：A3/A4/G1/G2 仅显示 because，无 count/minReady、permit 实际值；B1/C0 未提示输出预算/`finish_reason`。
- **工具暴露面偏宽**：普通 Chat 工具表含 `terminal`、`web_search`；Filler 工具表含 `web_search`；本轮未观察到实际误用。
- **定义维护性**：A1 辅助 Intent `allocate_light_kits` 未隔离命名，主定义内重复嵌入完整辅助定义；`publishedShipmentJson` 未被使用；S1 留下重复 `read_file` 步骤，SQ 依赖重复。
- **审计缺口**：除 K1/A1 可见顶层 `write_file` 外，复用/嵌套链内部写入次数由“单写入步骤定义 + 单次成功执行”推断，无独立文件审计；未观察到工作区外访问。

## 5. 模型执行问题 vs 架构问题

| 问题 | 模型执行 | 架构/产品 | 结论 |
|---|---|---|---|
| K1 排序错误、错误出库单 | 主因：主排序方向错误 | 工具/路径正常；无证据表明架构导致 | **模型执行** |
| K2 单行格式不守约 | 主因：附加表格/说明 | 可在产品侧加最终格式校验，但非本次根因 | **模型执行（主）** |
| A1 裸字面量、caller 非 agent | 主因：模型工具参数/调用者错误 | 校验正确拒绝并允许自纠，路径正常 | **模型执行（未致整轮失败，重试成本）** |
| S1 `steps.read.content` 前置引用错误 | 主因：模型引用不存在的步骤 | 校验纠正；未清理重复步骤/依赖，属架构加固项 | **模型执行 + 定义清理（混合）** |
| B1 空响应 | 触发：4096 reasoning、0 可见输出 | 未识别 `finish_reason=length`、未重试/提升预算；错误未说明预算耗尽；BQ/B2–B4 被阻断 | **混合：模型触发，架构未吸收** |
| C0 无 JSON | 触发：4096 reasoning、0 可见输出 | `GenerationRunner` 固定 4096；错误路径无 turn/end；CQ/C1–C6 被阻断 | **混合：模型触发，架构未吸收** |
| 新建会话不选中 | 无责 | 新会话未切到前台，提示可能进入旧会话 | **架构/UI 状态** |
| 10 轮缺 `turn/end`；4 轮无完成事件 | 无责 | 错误/定义路径直接 `errorOccurred` 或只 `addIntent`，未统一收尾 | **架构/事件生命周期** |
| 条件错误缺实际值 | 无责（条件判定正确） | 错误文本只拼 because，未带左右值 | **架构/错误文案** |
| 工具暴露过宽 | 模型本次遵守了禁网/只读约束 | 工具 Schema 未按场景裁剪 | **架构/权限配置** |
| A1 辅助命名未隔离 | 提示已去掉前缀引导，不能算违反提示 | 无命名空间/前缀强制，辅助可直接落库 | **架构/定义隔离** |
| A1 主定义重复内嵌辅助、死 defVar | 模型生成产物 | 保存前缺少重复/死变量校验 | **混合：生成质量 + 架构校验** |

**B1/C0 归因边界**：已证实的是模型在 4096 输出上限内未产出可见结果；尚未验证更大预算、length 重试或不同模型能否成功。因此不能写“模型做不到”，也不能写“纯架构问题”；准确表述是**模型触发 + 架构缺少兜底**。

## 6. 源码落点（当前 checkout）

> 以下为**修复前**的源码定位（`alpha-0.1.5a`，工作区存在未提交改动）；行号用于快速定位，修复后已变化。安装二进制 exe SHA-256 为 `46e134…`；修复内容见 [§10](#10-后续修复记录)。

| 问题 | 当前源码位置 | 观察/核对要点 |
|---|---|---|
| B1 空响应、`finish_reason=length` 被忽略 | [`TurnFulfiller.cpp:133`](../../../source/src/shared/common/agent/ulincore/intent/runner/TurnFulfiller.cpp) `Q_UNUSED(finishReason)`；同文件 L162 `"model returned an empty response"` | 空文本且无工具调用时直接走 `finishTurn(..., false, ...)`；没有检查 length、没有 reason 预算提示 |
| C0 rawGen 固定 4096 | [`GenerationRunner.cpp:132`](../../../source/src/shared/common/agent/ulincore/intent/runner/GenerationRunner.cpp) `request.maxTokens = 4096`；L155 解析失败，L161 `emit m_kernel->errorOccurred` | raw authoring 不读 settings 的 maxTokens；失败分支直接 `errorOccurred`，不产生 `turn/end` |
| 错误/定义路径缺 `turn/end`、无完成事件 | [`IntentPlanner.cpp:95`](../../../source/src/shared/common/agent/ulincore/intent/resolve/IntentPlanner.cpp) Error → `runners.model->fail`；[`ModelRunner.cpp:30`](../../../source/src/shared/common/agent/ulincore/intent/runner/ModelRunner.cpp) `emit errorOccurred`；[`DefinitionRunner.cpp:20`](../../../source/src/shared/common/agent/ulincore/intent/runner/DefinitionRunner.cpp) `add()` 只 `addIntent`；[`MasterAgent.cpp:436`](../../../source/src/shared/common/agent/ulincore/core/MasterAgent.cpp) `errorOccurred` 只写 assistant/message | `errorOccurred` 处理未追加/转发 `turn/end`；`DefinitionOnly` 路由（`IntentPlanner.cpp:116/120`）没有 assistant 完成消息；错误路径调用 `fail()` 绕过 `finishTurn` |
| 新建会话不自动切换 | [`ClientRuntime.cpp:317`](../../../source/src/windows-64/core/ClientRuntime.cpp) `emit sessionsRefreshed(sessionId)` 注释称“建完直接选中”；[`QmlBridge.cpp:344`](../../../source/src/shared/qmlbridge/QmlBridge.cpp) `QString target = m_currentSessionId`；L361 仅 `m_pendingScheduleSessionSelect` 时强制选择；L405 注释“留着旧选中项新会话就选不上” | 当前 `sessionsRefreshed` 在已有选中会话时保留旧会话；只有调度页路径会强制选新会话。与黑盒观察一致，但需按构建批次确认 |
| 只读/禁网仍暴露 `terminal`/`web_search` | [`TurnFulfiller.cpp:119`](../../../source/src/shared/common/agent/ulincore/intent/runner/TurnFulfiller.cpp) `executableIntentSchemas(..., true)`；[`FillRunner.cpp:70`](../../../source/src/shared/common/agent/ulincore/intent/runner/FillRunner.cpp) `planner.canInvestigate` + L73 `fillerToolSchemas`；[`Kernel.cpp:440`](../../../source/src/shared/common/agent/ulincore/core/Kernel.cpp) `executableIntentSchemas` | 工具集按“可执行/可调查 Intent”暴露，没有按本轮只读/禁网约束裁剪；Filler 的 `web_search` 来自可调查工具集合 |
| 条件失败缺实际值 | [`Binding.cpp:313`](../../../source/src/shared/common/agent/ulincore/intent/resolve/Binding.cpp) `problem = "condition not met"` + because | `evaluateConstraints` 未把 left/right 实际值拼入错误；A3/A4/G1/G2 现象与此一致 |
| A1 辅助 Intent 命名/重复/死变量 | 辅助定义保存：[`TurnFulfiller.cpp:525`](../../../source/src/shared/common/agent/ulincore/intent/runner/TurnFulfiller.cpp) `k->addIntent(intent, hasSaveTag)`；定义保存：[`GenerationRunner.cpp:210`](../../../source/src/shared/common/agent/ulincore/intent/runner/GenerationRunner.cpp) `addIntent(authored, save)`；链生成：[`GenerationRunner.cpp:480`](../../../source/src/shared/common/agent/ulincore/intent/runner/GenerationRunner.cpp) 起逐项 append | 保存前只校验名称/可执行形/引用，无测试前缀约束、无重复步骤/依赖去重、无死变量清理；A1/S1 的重复与未使用 defVar 可直接通过 |
| K1/K2 模型行为 | [`OpenAiModel.cpp:114`](../../../source/src/shared/common/agent/ulincore/model/OpenAiModel.cpp) 请求 `max_tokens`；[`TurnFulfiller.cpp:133`](../../../source/src/shared/common/agent/ulincore/intent/runner/TurnFulfiller.cpp) | 无证据表明 K1/K2 由源码路径导致；属于模型排序/格式遵循问题。可在产品侧增加最终输出校验，但不改变模型根因 |

## 7. 检查与复现建议（按优先级）

1. **P0：先查 4096 预算/空输出闭环**
   - 复核 `resp-0022.json`、`resp-0029.json` 的 `finish_reason`、`completion_tokens`、`reasoning_tokens`、`visible_text_chars`。
   - 用 `prompts-intended/B1.txt`、`C0.txt` 在**新构建**上复测；`max_tokens` 已改为设置控制的软上限，默认不发送（见 §10），先验证 B1/C0 是否不再被 4096 截断。若仍失败，再评估 length-aware 重试/续写（当前未验证）。
   - 源码侧同时看：`TurnFulfiller.cpp:133` 的 `Q_UNUSED(finishReason)`；`GenerationRunner.cpp` 中原先的固定 4096 已删除。
   - 验收：B1/C0 能保存完整 Intent，或明确报“输出预算耗尽 + finish_reason=length”并可重试；B2–B4、C1–C6 不被上游阻断。

2. **P1：新建会话必须切到新会话**
   - 复现：已有会话时点工作区 `+`，等待 2 秒；检查是否有新会话 `session/follow`、UI 是否高亮新行；发送提示后确认只写入新会话。
   - 源码：`ClientRuntime` 新增 `sessionCreated`；`QmlBridge` 收到后强制 `selectSession(new)`（见 §10）。
   - 验收：新建后自动选中新会话；或发送前强制校验当前会话 ID，杜绝跨会话追加。

3. **P1：统一错误/仅定义路径的生命周期**
   - 复现：发送 `prompts-intended/F0.txt`；Intent 落库但只看到 `turn/start` + `user/message`，无 assistant/turn/end。或发送未知 getDef，返回错误但无 turn/end。
   - 源码：`IntentPlanner.cpp:95` Error→`ModelRunner::fail`；`DefinitionRunner.cpp:20` 只 `addIntent`；`MasterAgent.cpp:436` 错误处理未补 `turn/end`。
   - 验收：所有执行轮都有 `turn/end`；defineOnly 有保存成功回执；`bench.py metrics` 不再因事件不全产生 NA。

4. **P1：工具 Schema 按场景裁剪**
   - 检查 `context_inventory.csv`：K1–K3 的 10 个工具含 `terminal`/`web_search`；Filler 的 7 个工具含 `web_search`；S1 16 个工具、请求体约 125–127KB。
   - 验收：只读 Filler 去掉 `web_search`；禁终端/联网的 Chat 去掉对应工具；S1 等生成轮只暴露必要 Intent。

5. **P2：定义保存前清理与错误可诊断性**
   - A1/S1：检查 `intents.json` 是否有重复内嵌辅助、重复步骤、未使用 `defVar`、重复 dependencies；保存前做去重/死代码校验，辅助 Intent 加命名空间。
   - A3/A4/G1/G2：错误中同时输出实际值与期望值（如 count=2/minReady=3、permit=NOT_OPEN/OPEN）。
   - K1/K2：核对严格排序/单行格式；K1 的排序方向属于模型能力问题，需模型/提示或更强结构化约束，不应由架构单独背锅。

6. **回归检查建议**
   - 对每个 PASS 的复用轮继续跑 0 模型请求断言；`A2–A6/S2` 不得退化为重新生成。
   - 重启后再次核对 `intents.json` 哈希、依赖解析（`n→d`、`gate→n→d`）与 `src` 参数化。
   - 记录写入次数/工作区外访问；当前仅有最终哈希，严格审计为 UNKNOWN。

## 8. 成本与生成质量摘要

- 正式模型请求 33 次；输入 309,633 tokens、输出 20,124 tokens；缓存命中 250,240（80.8%）；代理统计请求耗时合计 91,690ms。
- 有模型调用的轮次：K1 3 次、K2 4 次、K3 1 次、A1 7 次、B1 3 次、F1 3 次、F3 3 次、C0 1 次、D3–D5 各 1 次、S1 5 次；其余 0 次。
- A1 重试相关请求 0013–0016 合计 59,394 input/6,223 output、22,310ms；S1 的 0034–0036 合计 42,884 input/272 output。
- 已完成的复用（A2–A6、S2 等）均为 0 模型请求、30–55ms；这是本次最稳定的正向结果。
- **没有有效的 Chat/Intent 配对**：K1 业务失败，B3/C3 被阻断，因此配对节省率无法正式计算（`comparison.csv` 标 NA/限制）。
- A1 首单 123,213 input/7,521 output/29,058ms；用失败的同题 Chat K1 作弱参照估算，摊平约 6–8 次复用（输入 token 最保守 8 次；扣除 K1 首单为 7 次），本轮仅执行 5 次 A 复用，未摊平；K1 业务错误，该估算仅作量级参考。B1/C0 无产出、无法摊平；S1 无同题 Chat 基线，次数未知。
- 生成 Intent 的参数化/约束整体良好：A1 全部引用 inputs/constants/steps，无样例数据固化；A2/A6 换路径/物料/阈值通过，A3/A4 条件拦截、A5 解析错误、G1/G2 条件命中、G3 放行；S2 换卡片成功。主要扣分项是可维护性（重复步骤/依赖、未隔离辅助命名、死 defVar）与错误文案。

## 9. 证据索引

测试证据位于工作区 `build/eval-runs/`（当前未纳入版本控制）：

- 完整评估报告：[`build/eval-runs/official-ulincore-eval-20261220/REPORT.md`](../../../build/eval-runs/official-ulincore-eval-20261220/REPORT.md)
- 43 轮结果：[`bench/report.csv`](../../../build/eval-runs/official-ulincore-eval-20261220/bench/report.csv)
- 指标：[`bench/metrics.csv`](../../../build/eval-runs/official-ulincore-eval-20261220/bench/metrics.csv)、[`bench/metrics.bench.csv`](../../../build/eval-runs/official-ulincore-eval-20261220/bench/metrics.bench.csv)
- 模型请求/重试：[`bench/model_requests.csv`](../../../build/eval-runs/official-ulincore-eval-20261220/bench/model_requests.csv)
- 实际上下文/工具 Schema 摘要：[`bench/context_inventory.csv`](../../../build/eval-runs/official-ulincore-eval-20261220/bench/context_inventory.csv)，完整请求在 `evidence/model_requests/req-*.json`
- 配对/摊平：[`bench/comparison.csv`](../../../build/eval-runs/official-ulincore-eval-20261220/bench/comparison.csv)、[`bench/amortization.csv`](../../../build/eval-runs/official-ulincore-eval-20261220/bench/amortization.csv)
- 缺陷与最小复现：[`evidence/defects.md`](../../../build/eval-runs/official-ulincore-eval-20261220/evidence/defects.md)
- 环境：[`evidence/environment.json`](../../../build/eval-runs/official-ulincore-eval-20261220/evidence/environment.json)
- 脱敏会话/快照/无效试跑：`evidence/sessions/`、`evidence/snapshots/`、`evidence/invalid-trials/`
- 归档 ZIP：[`build/eval-runs/ULinCore-Eval-Official-20261220.zip`](../../../build/eval-runs/ULinCore-Eval-Official-20261220.zip)

**脱敏与限制**：证据包不包含 API Key、Authorization 头、模型 reasoning 文本（仅保留字符数/推理 token 数）或无关用户会话；原始应用会话仍位于隔离副本 `app/data/ulincore/sessions`，可能含 reasoning，不属于脱敏交付物。写入次数/工作区外访问没有独立审计；金额成本未换算（缺供应商账单/缓存单价）；移除 `max_tokens` 后 B1/C0 是否恢复、以及是否还需要 length-aware 重试，待新构建复测。

## 10. 后续修复记录

以下修改针对本次报告中的两个直接问题；**不改变本报告“修复前 exe”的 43 轮结果**。

### 10.1 将 ULinCore 的 `max_tokens` 改为设置控制的软上限（默认不限制）

- `OpenAiModel.cpp` 的 `/chat/completions` 请求体只在配置值 `> 0` 时发送 `max_tokens`；`ModelRequest` 不再携带 `maxTokens`，上限统一来自所选模型配置。
- 删除硬编码限制：`GenerationRunner.cpp` 的 `request.maxTokens = 4096` / `512`、`Kernel::askModel` 的 `request.maxTokens = 4096`；`MasterAgent` 把 `settings.selectedMaxTokens()` 传给 `OpenAiModelConfig`。默认值为 `0`，因此默认请求体没有 `max_tokens`。
- 恢复 ULinCore 设置/UI 的“最大输出”软上限：`UlinCoreSettings` 的 `ModelEntry::maxTokens`（默认 0）、`selectedMaxTokens()`、`addModel/updateModel` 的 `maxTokens` 参数；`UlinCoreModelSettings` 行字段与表单参数；`BridgeUlinCoreSettings` 转发签名；`ModelsPage.qml` 的“最大输出”表单项与详情行（仅 `> 0` 时显示）。留空/0 = 不限制。
- 兼容与迁移：ULinCore 新字段为 `maxOutputTokens`（0 或留空 = 不发送 `max_tokens`）；旧版 `data/ulincore/settings.json` 里的 `maxTokens`（4096/8192）是历史固定默认值，不再作为上限读取，下次保存后会从 ULinCore 配置中移除。DSH 侧的 `maxTokens` 配置、模型页与请求逻辑未改动。
- 依据：DeepSeek Chat Completions 文档中 `max_tokens` 为可选字段，未设置时非思考模式默认 8K、思考模式默认 64K（V4.1 Flash；具体以实际模型/供应商为准），见 [DeepSeek API 文档](https://api-docs.deepseek.com/zh-cn/api/create-chat-completion/)。默认不发送时由模型/供应商决定输出上限；需要时可在模型设置中填写软上限。
- 待验证：B1/C0 在“默认不设置上限”和“显式设置软上限”两种配置下的生成结果；若默认仍不足以完成 reasoning+JSON，需另行设计 length-aware 重试/续写，而不是恢复固定 4096。

### 10.2 新建会话自动选中

- `ClientRuntime`（Windows/Linux）新增信号 `sessionCreated(sessionId)`，在 `createSessionIn` 创建成功后发出；`sessionsRefreshed` 仍保留原“刷新时尽量保持当前选中”的语义。
- `QmlBridge` 连接 `sessionCreated`，收到后调用 `selectSession(sessionId)`，不受旧 `m_currentSessionId` 保留逻辑影响；新建会话后 UI 当前会话、消息区与 `followSession` 一起切换，后续提示不再写入旧会话。
- 覆盖路径：工作区 `+` 新建、调度页新建、自动补建分组的会话；旧的 `sessionsRefreshed` 自动选中逻辑保留用于普通刷新。

### 10.3 最大步数改为 1..不限制，默认不限制

- 默认值：`UlinCoreKernel::Options::maxSteps = 0`、`UlinCoreSettings::m_maxSteps = 0`（0 = 不限制）；`resetToDefaults()` 也写 0。
- 范围与校验：`UlinCoreSettings::setMaxSteps()` 从 `qBound(1, value, 64)` 改为 `qMax(0, value)`；0 = 不限制，正数 = 1..无上限的可选软上限。
- 运行时页（[`RuntimePage.qml`](../../../source/qml/basic/settings/ulincore/RuntimePage.qml)）不再把 0 显示成 “0”：留空/0 显示为空、placeholder `∞`；留空写入 0，输入正数写入对应值。标签文案已由 `最大步数（1..64）` 改为 `最大步数（留空/0 = 不限）`（英文 `Max steps (empty/0 = unlimited)`），内置 `.qm` 已重新生成。
- 执行侧：`TurnFulfiller.cpp` 与 `FillRunner.cpp` 仅在 `maxSteps > 0` 时检查步数；删除 `FillRunner` 内隐藏的 `m_fillRounds > 32` 上限，避免“设置不限”时仍被 32 轮填充截断。
- 迁移：`settings.json` 写入 `settingsVersion: 2`；v1 配置中的 `maxSteps` 为旧范围 1..64 的值，升级后不继承（按 0 = 不限制处理），保存后写 v2。之后显式设置的 1..任意步数会按 v2 正常持久化，包括 1..64 的自定义值。
- 入口：Master 后端切到 ULin Core → 设置 → **运行时** → “最大步数”。留空 = 不限制；填正数 = 该轮最多步数。

### 10.4 附带源码修正与验证状态

- 补齐 `Kernel.h` 中 `UlinCoreGenerationRunner` 前向声明（源码编译所必需）。
- 当前工作区仅完成源码修改与静态引用检查；**本机 VS 18 安装缺少 VC 工具（`cl.exe`），未完成 VS 构建与 exe 级回归**。因此本报告不声称修复已通过构建验证；请用 VS 构建后按 §7 的 P0/P1 顺序复测：
  1. B1/C0 与 B2–B4、C1–C6；
  2. 已有会话时新建会话并立即发送，确认只写入新会话；
  3. ULinCore 模型页新增模型（最大输出留空 = 不限制；填写正数才发送 `max_tokens`）；已有模型可在 ULinCore `settings.json` 写 `maxOutputTokens`，或删除后重新添加；同时验证旧 `maxTokens` 迁移与保存；
  4. ULinCore 运行时页最大步数留空/0 后不再被 64 步或 32 轮填充截断；填正数时按该值截断；旧 settings 的 `maxSteps: 64` 升级后不继承；
  5. 全量构建通过后，再更新本报告与 `bench/` 指标。
