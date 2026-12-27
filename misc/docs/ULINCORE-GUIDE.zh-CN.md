# ULinCore 架构与使用指南

> 本指南介绍 ULinCore 的分层、意图履行流程和扩展点。术语见[词典](Dictionary/ULINCORE-DICTIONARY.zh-CN.md)。
> 当前代码状态：Kernel 只保留装配、Store、信号与生命周期；模型回合、形态执行、渲染、填充、生成由 `intent/runner/` 承担，Native / Chain 语义执行由 `intent/IntentRunner` 承担。

---

## 1. 心智模型

| 名字 | 含义 |
|---|---|
| `Intent` | 能力定义：prompt / skill / executor / chain |
| `IntentFulfilmentRequest` | 归一化的履行请求 |
| `IntentCall` | 模型侧的一次工具调用记录 |
| `IntentResult` | 一次 Intent 履行的结果 |

用户输入由 `IntentFulfilmentParser` 解析为 `IntentFulfilmentRequest`。`Planner::plan` 生成顶层 `FulfilmentPlan`，由 `Planner::dispatch` 按 `DispatchRoute` 分派。

模型工具调用和链步骤在确定目标 Intent 后，由 `TurnFulfiller` 或 `IntentRunner` 构造履行请求。`Planner::planFulfilment` 按来源校验请求，返回 `ExecutionPlan`。

---

## 2. 目录与模块

```text
ulincore/
  core/
    Kernel.{h,cpp}            门面：run / cancel / set* / Store / Journal / 信号
    MasterAgent.{h,cpp}       Master Agent 适配层：session/prompt、事件、工作区索引
    Session.{h,cpp}           消息账本
    Journal.{h,cpp}           JSONL 事件账本
  executor/
    NativeExecutor.{h,cpp}    原生执行接口 + NativeRegistry
    BuiltinExecutors.{h,cpp}  内置工具（含 builtin.js / builtin.terminal / builtin.web_search 注册）
    JsExecutor.{h,cpp}        builtin.js，无内置 Intent
    TerminalExecutor.{h,cpp}  builtin.terminal
    BuiltinIntents.{h,cpp}    内置 Intent（含 terminal）
  intent/
    Intent.{h,cpp}            能力定义
    IntentFulfilmentRequest.h 履行请求（纯头文件）
    IntentRunner.{h,cpp}      执行 Native / Chain
    IntentStore.{h,cpp}       定义持久化
    resolve/
      FulfilmentParser.{h,cpp}  /it 文本 → IntentFulfilmentRequest
      IntentPlanner.{h,cpp}     plan / dispatch / planFulfilment
      Binding.{h,cpp}           参数、$ref、模板
    runner/
      TurnFulfiller.{h,cpp}     模型回合与工具循环
      FulfilmentScheduler.{h,cpp} 线程池调度
      ContentRunner.{h,cpp}     渲染 prompt / skill
      FillerRunner.{h,cpp}      跨线程 filler 适配
      RunnerSet.h               ShapeRunner / DirectExecutionRunner / FillRunner /
                                GenerationRunner / ModelRunner / DefinitionRunner 声明
      RunnerSupport.h           共享辅助函数
      ShapeRunner.cpp           按 shape 执行
      DirectExecutionRunner.cpp /it 直接执行
      FillRunner.cpp            变量填充回合
      GenerationRunner.cpp      生成 / 作者化 / 固化
      ModelRunner.cpp           模型回合入口
      DefinitionRunner.cpp      定义落库入口
  model/
    Model.h                    模型接口（纯头文件）
    EchoModel.{h,cpp}           回环模型
    OpenAiModel.{h,cpp}         OpenAI 兼容模型
    protocol/ModelProtocol.{h,cpp}  wire name / metadata 编解码
  prompt/
    PromptBuilder.{h,cpp}
    PromptContract.h
  settings/
    Settings.{h,cpp}
  types/
    Types.{h,cpp}
  README.md（src 侧）
```

### 2.1 各层职责

| 层 | 负责 | 不负责 |
|---|---|---|
| `Kernel` | 装配、run/cancel、Store、Session、Journal、信号 | 模型循环、工具执行、渲染、填充、生成 |
| `IntentPlanner` | 路由、形态、内容选择 | 执行、落盘、会话 |
| `IntentRunner` | Native / Chain 语义执行 | 解析输入、起模型回合 |
| `FulfilmentScheduler` | 把 `IntentRunner` 放到线程池 | 决策、解析 |
| `TurnFulfiller` | 模型回合、工具循环、回合状态 | 生成固化、填充、渲染 |
| `ShapeRunner` | 按 shape 调具体执行者 | 决定 shape |
| `DirectExecutionRunner` | `/it` 直接执行与结果回传 | 模型 tool call |
| `ContentRunner` | 渲染 prompt / skill / 模板 | 执行 Native |
| `FillRunner` | 变量填充回合与状态 | 执行 Intent |
| `GenerationRunner` | 生成、作者化、固化 | 普通对话循环 |
| `NativeExecutor` | 单个原生工具 | Intent 路由 |

---

## 3. 一次 `/it` 的入口

```text
Kernel::run(text)
  → TurnFulfiller::beginTurn(text)
  → IntentFulfilmentParser::parse(text) → IntentFulfilmentRequest
  → Planner::dispatch(fulfilment, runners)
```

`Planner::dispatch` 先通过 `plan(fulfilment)` 取得履行计划，再按 `DispatchRoute` 分派。

| route | 去向 |
|---|---|
| `Error` | `ModelRunner::fail` → `TurnFulfiller::fail` |
| `Prompt` | `ModelRunner::prompt` → `TurnFulfiller::runPromptText` |
| `DefinitionQuery` | `ModelRunner::definition` → `TurnFulfiller::respond` |
| `DefinitionOnly` | `DefinitionRunner::add` → `TurnFulfiller::respond` |
| `DefinitionAndExecute` | `DefinitionRunner::add` → `ShapeRunner::run` |
| `Generation` | `GenerationRunner::run` |
| `Execution` | `ShapeRunner::run` |

对 Intent 履行请求，`Planner::plan` 通过 `validateFulfilment` 校验标签、`caller`、生成模式和内联定义，按需查询 `IntentStore`。`FulfilmentPlan` 中的 `definition` 保存查询结果，`execution` 保存执行计划。

---

## 4. 执行形态

`ShapeRunner::run` 只按 `ExecutionPlan` 执行：

| shape | 执行 |
|---|---|
| `Content` | `ContentRunner::renderContent` → `TurnFulfiller::respond` |
| `PromptTurn` | `ShapeRunner` 拼文本 → `TurnFulfiller::runPromptText` |
| `Native` | `DirectExecutionRunner::run` |
| `Chain` | `DirectExecutionRunner::run` |
| `Empty` | `TurnFulfiller::runEmpty` |
| `None` | 报错 |

`ContentPick` 决定取哪几段：

```text
Prompt / Skill / PromptAndSkill / ExternalPromptAndSkill / None
```

`ContentPick` 由 `ShapeRunner` / `TurnFulfiller` 读取；`ContentRunner` 只接收 `asSkill` / `withSkill` 两个布尔并渲染单段。PromptTurn 的 `prompt + "\n\n[Skill]\n" + skill` 拼接在 `ShapeRunner`。

用户侧和模型侧的区别由 `planExecution` 按 `fulfilment.caller` 判定；内核指定 `FulfilmentSource`，用于 `planFulfilment` 校验身份和权限，执行调查链时据此禁用递归填充。复核步骤由 `Intent.cpp` 内的 `isReviewStep(...)` 自由函数判断，条件是 `target.name == "null"`、tags 含 `asPrompt` / `asSkill` / `withSkill`，或目标只有 prompt / skill 且无 native / chain。

---

## 5. 模型回合与工具循环

`Kernel::run` 在解析前通过 `TurnFulfiller::beginTurn` 建立顶层回合。已接受的请求只产生一对 `turn/start` 和 `turn/end`。仅保存、查询、参数错误和取消也通过 `finishTurn` 收尾。嵌套工具失败先向模型回传错误，`rawGen` 内部纠错沿用同一回合并累计用量。并发请求在开启新回合前被拒绝。

显式请求 `save` 时，内核先将更新后的定义副本写入配置的意图库，提交成功后才替换内存定义。未配置路径或写盘失败会回传错误，保留原定义，并停止依赖本次保存的后续执行。不带 `save` 时定义只对本次调用有效，验证通过后用局部 Intent 直接执行，不进入内存或磁盘 Store，因此后续轮次不会出现在目录或工具 Schema。

`TurnFulfiller` 持有以下回合状态。

```text
running / cancelled / generation / turnId / steps
pendingText / pendingThinking / toolError* / turnUsage
```

### 5.1 起一步

```text
TurnFulfiller::runPromptText
  → Session 追加用户消息
  → startStep

TurnFulfiller::startStep
  → PromptBuilder::buildSystemPrompt
  → 过滤孤立 IntentResponse
  → tools = executableIntentSchemas
  → QTimer::singleShot(0) → model->start
```

### 5.2 收模型回包

```text
onComplete
  → TurnFulfiller::handleComplete
      ├ 记录 assistant 消息 + usage
      ├ 无 calls → finishTurn
      └ 有 calls → fulfilIntent(generation, calls, 0)
```

### 5.3 逐个执行工具

```text
TurnFulfiller::fulfilIntent(generation, calls, index)
  ├ 统一工具 intent 的 getDef → 校验并返回定义
  ├ 校验 tags / caller / generation
  ├ 生成期记账：stepId / output 检查 → 临时 defConst → constraints → resolveArguments
  ├ 解析目标 Intent（内联或 Store）
  ├ null → 提前成功
  ├ 构造 IntentFulfilmentRequest
  ├ Planner::planFulfilment → ExecutionPlan
  └ ShapeRunner::executeTool
      ├ Content      → ContentRunner
      ├ Native/Chain → ShapeRunner::execute
      └ Empty        → 成功空结果

TurnFulfiller::completeIntentFulfilment
  ├ 截断结果
  ├ 生成期 scope / defVar
  ├ 写 IntentResponse
  ├ journal / emit
  ├ 失败计数
  └ 下一次工具调用或 startStep
```

工具结果以结构化 envelope 回给模型：

```json
{ "ok": true, "data": { }, "error": null }
```

`FulfilmentScheduler` 只负责把 `IntentRunner` 放到线程池；完成回调在 worker 线程触发，由发起方切回主线程。

---

## 6. 链执行与变量填充

`IntentRunner::fulfil` 负责履行 Native 或 Chain 形态的 Intent。

当前 `IntentChain` 持有 `QVector<ChainBranch> branches`，每个 `ChainBranch` 再持有最终的
`QVector<ChainStep> steps`；`chain[0]` 是入口分支。JSON 对应 `chain: [[step, ...], ...]`。
带条件的步骤可在顶层声明 `onFalse`（整数分支下标）：条件为假时跳到目标分支首步、不返回原链；
没有 `onFalse` 的条件步骤为假时仍返回条件未满足。缺省与 `0` 分开，`onFalse` 只允许出现在
有非空 `metadata.constraints` 的步骤顶层，工作调用及其 `__ulincore_meta` 不能携带跳转。

执行前 `validateIntentGraph` 检查入口、非空分支、目标越界、条件限制、可达性与环；显式步骤 ID
全局唯一。引用校验沿真实跳转关系（DAG 拓扑顺序）走：本步 `defConst` 只在本步条件与参数可见，
成功路径才保留声明/步骤结果/变量；为假跳转只继承进入本步前的作用域。汇合时同一命名空间的
可读性取路径交集、重名检查取并集。首个假值的下标、已解析证据与 `because` 记入错误
`constraints[i]`，跳转时另记 `_onFalseEvidence`；引用或求值错误始终报错，不会当假值跳转。

```text
IntentRunner::fulfil
  ├ Native → NativeRegistry → NativeExecutor
  └ Chain  → 执行前校验整图与引用；从 branches[0] 进入
       ├ applyStepConstants（defConst）
       ├ metadata.constraints 三态：成立/假值/求值错误
       │    └ 假值且有 onFalse → 恢复进入本步前作用域，跳到目标分支首步（不返回原链）
       ├ 复核步骤？应用 defVar 后跳过执行
       ├ Planner::planFulfilment（只校验错误，shape 未使用）
       ├ referencesStep 检查
       ├ resolveArguments（$ref）
       ├ nested.fulfil（Native / Chain）
       └ applyStepVariables（defVar）
```

### 6.1 变量填充

`variables.*` 与 `steps.*` 是并列但独立的类型：`steps.*` 是原始步骤结果，
`variables.*` 是 `defVar` 声明的运行时变量。变量没有现成 `value`、也没有 prefilled /
bound 时，不能直接把某一步的结果当作变量值；`source.kind` 说明交给 filler 的推断依据：

- `source.kind=reasoning`：按 description 与当前上下文推理；
- `source.kind=step`：`source.stepId` 是推断该变量的源头步骤（省略时对非 `null` 当前步
  使用当前 step），filler 会收到 `source.kind`、`stepId` 与可选 `path`，以该步骤结果
  作为证据推断变量；变量仍不是原始步骤结果的别名。要直接引用原始结果，使用 `steps.*`。

链复用时（`/it`、Agent 工具履行）与生成期 live 绑定遇到缺值变量，按以下路径重新推断：

```text
IntentRunner
  → filler(request, context)
  → FillerRunner::fill
      ├ Kernel 线程：FillRunner::runFillBlocking
      └ worker 线程：BlockingQueuedConnection 切回 Kernel
  → FillRunner 在当前 Turn 内等待模型，使用当前变量独立的消息列表
      ├ 按需调查 → Planner 鉴权 → ShapeRunner 执行 → 结果回到填充上下文
      └ 单独调用 null → 校验 caller、目标名称、value 和类型
  → 值回到本次变量池，原链继续
```

生成期模型 `onComplete` 只记录响应；生成期工具调用经 `QTimer::singleShot(0)` 延后到
回调返回后再处理，因此 live filler 不会在旧回调栈内重入请求同一模型。另将
`UlinCoreOpenAiModel` 加固为：回调前先摘下并延迟释放旧 reply、清空旧回调，以局部
快照调用回调。这样 live 与回放都不会把步骤结果或 `result.content` 当变量值。
等待时工作线程让出线程池额度，单线程配置也能执行调查工具。

- 优先使用已有输入、常量、步骤结果与变量。需要调查时可以直接调用工具或使用统一 `intent` 入口。允许会话可见的 `read_file`、`list_dir`、`search_text`、`web_search`、纯内容 Intent 与符合权限的只读链。`js` 计算沿用 `allowShell` 开关，`output` 仅供链内使用。
- 按执行器和链依赖检查权限。禁止写入、终端、`ask`、定义或保存 Intent、使用标签和递归填充。调查记录不加入外层对话或生成链。
- 最终必须单独调用 `null`。例如填充布尔变量 `found` 时，参数为 `{"__ulincore_meta":{"caller":"filler","defVar":[{"name":"found","value":false}]}}`。即使值为 `false`、`0` 或空字符串，也必须显式提供 `value`。
- 纯文本、错误目标、类型不符或混合提交会得到纠错反馈。每个变量最多请求模型 32 轮，同时受原回合剩余步数限制。取消或超限时填充失败，不能把未赋值当作成功。填充值只进入本次变量池。

---

## 7. 生成

入口：`Planner::dispatch` 的 `Generation` → `GenerationRunner::run`。

### 7.1 三种模式

| generationMode | 行为 |
|---|---|
| `snapshot` | 按模型成功完成的工具调用固化步骤 |
| `ruleDependent` | 允许规则对象，要求 output 引用 steps / variables |
| `agentDependent` | 先捕获成功的工具调用，再固化为 Intent；`rawGen` 才走纯 authoring；`generateOnly` 只落库 |

### 7.2 生成回合

```text
GenerationRunner::run
  ├ genSkill（要求 generationMode=agentDependent；必须有 prompt；禁止外部 skill）
  │     → runSkillAuthoring
  │     → 模型写 skill 文本
  │     → addIntent
  │     → generateOnly ? TurnFulfiller::respond : runPromptText
├ agentDependent → 工具工作 → finishPendingGeneration（固定 Intent）
├ agentDependent + rawGen → runAgentAuthoring（纯 authoring）
  │     → 模型返回 Intent JSON
  │     → parseIntentJson / 校验
  │     → addIntent
  │     → generateOnly ? TurnFulfiller::respond : executeAuthoredIntent
  ├ generateOnly（带 prompt、不能带 definition）→ addIntent → TurnFulfiller::respond
  └ 默认 → 设置 generationPending → TurnFulfiller::runPromptText
```

### 7.3 固化

```text
TurnFulfiller::finishTurn
  → GenerationRunner::finishPendingGeneration(ok)
      ├ 把 calls 转成 ChainStep
      ├ 非 snapshot：参数化成 $ref + 补 defConst
      ├ ruleDependent：output 必须引用 steps / variables
      ├ validateIntentReferences
      ├ validateRuleDependent
      └ addIntent(save)
```

snapshot 原样保留 arguments，不参数化、不补 defConst；output 检查只对 ruleDependent 生效。

失败或取消不固化。

---

## 8. 元数据、Intent 模式与标签

> 本节的“依赖于 / 冲突项”只列元数据字段、取值、标签、Intent 模式之间的组合关系；目标是否存在、executor 是否注册、模板能否渲染、条件真假等运行期条件不列入。

### 8.1 元数据

#### tags

- 含义：一次履行或一个链步骤的修饰标签数组。
- 依赖于：取值属于标签词表；同一标签最多出现一次。
- 冲突项：未知标签、重复标签。

#### caller

- 含义：请求发起方标记，取值为 `user`、`agent`、`chain`、`filler`。
- 依赖于：同一次履行只能取一个值。
- 冲突项：无（具体取值的限制见 8.4）。
- 工具 Schema 不暴露 `caller`：生成期工具调用省略它，由内核按入口确定调用方。filler 的专用提交 Schema 仍显式要求 `caller:"filler"`；完整 Intent 定义与链步骤的 `metadata` 仍可写 `caller:"chain"`。

#### Intent

- 含义：定义型履行请求的内联 Intent 定义。
- 依赖于：定义型。
- 冲突项：执行型（asPrompt / asSkill / withSkill）；生成型（generationMode / generationRules / generateOnly / genSkill / agentDependent）；外置 prompt / skill；caller=chain。
- 例外：生成期捕获到链步骤 `metadata.Intent` 的定义不是顶层定义型请求。履行该链（caller=chain）时以内联定义覆盖同名已保存版本：普通内联调用按原定义执行但不保存；`save` + `defineOnly` 步骤只把原始定义登记到本次链调用内供后续同名步骤使用，不执行 helper、不保存也不写入 `intents.json`。未单独保存的辅助 Intent 因此也能重放。

#### generationMode

- 含义：生成规则模式，取值为 `snapshot`、`ruleDependent`、`agentDependent`；对象形态同时设置 `generationRules` 和 `hasGenerationMode`。
- 依赖于：取值为 `agentDependent` 时必须有外置 `prompt`。
- 冲突项：执行型（asPrompt / asSkill / withSkill）；定义型（Intent）；defineOnly；caller=agent；caller=chain。

#### generationRules

- 含义：generationMode 对象形态携带的规则对象；Parser 设置它时会同时置 `hasGenerationMode`。
- 依赖于：`generationMode` 对象形态。
- 冲突项：定义型（Intent）；执行型（asPrompt / asSkill / withSkill）；defineOnly；generateOnly；genSkill；caller=agent；caller=chain（仅当 Parser 以对象形态设置它、同时置 hasGenerationMode=true 时；单独赋值 generationRules 不触发）。

#### prompt（外置）

- 含义：本次履行请求临时覆盖目标 prompt 的模板。
- 依赖于：无。
- 冲突项：asPrompt、withSkill、`Intent`、caller=agent、caller=chain。

#### skill（外置）

- 含义：本次履行请求临时覆盖目标 skill 的模板。
- 依赖于：无。
- 冲突项：asPrompt（除非同时有 withSkill）、genSkill、`Intent`、caller=agent、caller=chain。

#### defConst

- 含义：链步骤或生成期工具调用中的常量数组。
- 依赖于：无。
- 冲突项：无（name/value/forceConst 的取值约束见词条含义）。

#### defVar

- 含义：链步骤或生成期工具调用中的变量数组。填充时仅用于 `null` 提交当前目标的 `name`、`value`。
- 依赖于：无。
- 冲突项：无（name/source/description 的取值约束见词条含义）。

### 8.1.1 工具参数 stepId

`stepId` 是工具参数顶层的可选字符串，与 `__ulincore_meta` 同级。生成时用它命名步骤并解析 `steps.<id>`，省略时内核补名。固化后写入 `ChainStep.id`。旧调用的 `metadata.stepId` 仍可读取。

独立工具若已声明同名业务参数，保留该业务值。需要同时指定步骤名时使用统一工具，例如 `{"name":"lookup","stepId":"find","arguments":{"stepId":42}}`。

步骤结果用 `steps.<id>.data.<field>`（文本用 `.content`）引用。`builtin.js` 的结果统一从 `steps.<id>.data.value` 取值：脚本按约定 `return { value: ... }`，执行器直接使用该对象，不再包第二层；旧脚本返回不含 `value` 的对象、标量或数组时，执行器把整个返回值放入 `data.value`。例如脚本返回 `{ value: { count: 3 } }` 时引用 `steps.calc.data.value.count`。路径缺少字段的报错会指出缺失字段、所在对象和可用字段，不再误报成步骤不存在。

### 8.1.2 步骤约束 constraints

生成时，只在前提变化会改变动作选择时给该动作加约束。独立工具和统一工具都使用 `__ulincore_meta.constraints`，保存时原样写入入口分支的 `chain[0][i].metadata.constraints`。例如，先读取日志，仅在发现 ERROR 后搜索上下文。

```json
{
  "stepId": "context",
  "name": "search_text",
  "arguments": {"path":{"$ref":"inputs.dir"},"query":{"$ref":"constants.mark"}},
  "__ulincore_meta": {
    "defConst": [{"name":"mark","value":"ERROR"}],
    "constraints": [
      {"when":{"left":{"$ref":"steps.read.content"},"op":"contains","right":{"$ref":"constants.mark"}}}
    ]
  }
}
```

- 省略数组或传空数组均无条件。每项必须有一个 `when` 比较对象，业务依据难以看出时才在同一项加 `because` 字符串。理由不参与判断。
- 两侧可用字面量或引用。支持 `== != contains > < >= <=`。本步 `defConst`、输入和之前产生的变量、步骤结果可用。本步的结果和变量尚不可用。复核步骤不产生可引用的结果。
- 先校验整个数组的结构，再按顺序求值，全部成立才执行。生成时未命中会将原因反馈给当前 Agent，失败的工具调用及其常量不进入链。复用时未命中会停止，返回步骤、约束下标和该项理由。引用缺失、操作数类型错误单独报告。
- 旧步骤外层 `constraints.when` 数组在读取时迁移。单条件继承原理由，整组说明保留在 `metadata.legacyBecause`。内外两处同时声明约束时校验失败。

### 8.2 Intent 模式

ULinCore 顶层只有三种 Intent 模式，不单独立词条：

- **定义型**：履行请求带内联 `Intent` 定义。`DefinitionOnly` 只落库；`DefinitionAndExecute` 落库后继续执行。
- **生成型**：目标名字不存在，由 GenerationRunner 生成。`generationMode`、`generateOnly`、`genSkill` 属于这一类。
- **执行型**：目标已存在。`getDef` 只查询定义，其余请求由 `ShapeRunner` 按执行计划处理。

对应入口 `DispatchRoute` 的 `DefinitionOnly` / `DefinitionAndExecute`、`Generation`、`DefinitionQuery` / `Execution`。执行型内部的 Content / PromptTurn / Native / Chain / Empty 是 `ExecutionShape`，这里不展开为词条。

### 8.3 标签

#### getDef

- `tags: ["getDef"]` 只返回已有 Intent 的定义，不执行目标。目标不存在时返回错误。
- 元数据除 `tags` 外只允许可选的 `caller`。通过统一工具 `intent` 查询时，`arguments` 必须为空对象。

#### asPrompt

- 含义：只读取目标的 prompt 内容，不执行 Native / Chain；目标必须有内置 prompt。
- 依赖于：执行型。
- 冲突项：asSkill；save；generationMode；generationRules；`Intent`；外置 prompt；外置 skill（除非同时有 withSkill）。

#### asSkill

- 含义：只读取目标的 skill 内容。
- 依赖于：执行型；外置 prompt（用户侧）。
- 冲突项：asPrompt；withSkill；save；generationMode；generationRules；`Intent`；caller=agent / caller=chain + 外置 prompt/skill。

#### withSkill

- 含义：读取 prompt 并附带 skill。
- 依赖于：执行型；asPrompt。
- 冲突项：asSkill；save；generationMode；generationRules；外置 prompt；`Intent`。

#### save

- 含义：定义复用/落盘开关；只有 `save` 才把定义加入内存 Store 并写 `intents.json`，不带 `save` 的顶层内联定义仅执行一次。
- 依赖于：定义型或生成型。
- 冲突项：asPrompt / asSkill / withSkill；caller=chain。

#### defineOnly

- 含义：只定义并落库，不执行。
- 依赖于：定义型；save；`Intent`。
- 冲突项：执行型；生成型；asPrompt / asSkill / withSkill；generateOnly；genSkill；`generationMode`；`generationRules`；caller=chain。

#### generateOnly

- 含义：只生成并落库，不执行生成结果。
- 依赖于：生成型；save；外置 prompt；若显式给 `generationMode`，则必须是 `agentDependent`。
- 冲突项：定义型；执行型；asPrompt / asSkill / withSkill；`Intent`；defineOnly；`generationRules`；显式 `generationMode` 取 `snapshot` / `ruleDependent`；caller=agent；caller=chain。

#### genSkill

- 含义：必须最终有 skill；prompt 保留并进入后续执行；skill 缺失时先生成。
- 依赖于：生成型；`generationMode=agentDependent`；外置 prompt。
- 冲突项：定义型；执行型；asPrompt / asSkill / withSkill；外置 skill；`Intent`；defineOnly；`generationRules`；caller=agent；caller=chain。

#### rawGen

- 含义：`agentDependent` 下跳过工具工作，改为纯思考 authoring。
- 依赖于：`generationMode=agentDependent`。
- 冲突项：asPrompt / asSkill / withSkill；Intent 定义；defineOnly。
- 行为：默认执行新生成的 Intent，失败时迭代。带 `generateOnly` 时只生成，不执行、不迭代。
### 8.4 caller

#### user

- 含义：用户 `/it` 入口。
- 依赖于：可使用定义型 / 生成型 / 执行型。
- 冲突项：与 `agent` / `chain` / `filler` 互斥。

#### agent

- 含义：模型 tool call。
- 依赖于：无。
- 冲突项：生成型（generationMode / generationRules / generateOnly / genSkill）；外置 prompt；外置 skill；与 `user` / `chain` / `filler` 互斥。

#### chain

- 含义：链步骤。
- 依赖于：无。
- 冲突项：定义型（Intent / defineOnly / save）；生成型（generationMode / generationRules / generateOnly / genSkill）；外置 prompt；外置 skill；与 `user` / `agent` / `filler` 互斥。

#### filler

- 含义：内核启动的变量填充回合。调查时可省略 `caller`，提交时必须指定 `caller="filler"`。
- 依赖于：当前链中的推理变量，见第 6.1 节。
- 冲突项：与 `user` / `agent` / `chain` 互斥。

## 9. 状态与持久化

### 9.1 状态归属

| 状态 | 归属 |
|---|---|
| Store / Session / Journal / Model / Options | `Kernel` |
| 回合：running / cancelled / generation / turnId / steps / usage / pending / toolError | `TurnFulfiller` |
| 生成：pending / name / prompt / skill / rules / scope / calls / stepCounter 等 | `GenerationRunner` |
| 填充：当前目标 / 调查上下文 / 等待循环 / 轮次 / 赋值结果 | `FillRunner` |

### 9.2 本地数据

目录：`<exe>/data/ulincore/`

```text
settings.json        设置
intents.json         Intent 定义
sessions.json        会话与工作区索引
sessions/<id>.json   每个会话的事件账本
launch-root/         默认工作目录
```

`settings.json` 的运行时上限：`maxSteps` 与 `maxToolFailures` 均为 `0` 表示不限制；`maxToolFailures` 是单轮连续工具失败上限，成功执行工具后计数清零。工具失败上限默认为 `0`，不写死。

ULinCore 设置页的**高级**页签（原“运行时”）有两个 Schema 直觉设置：

- `intentReordering`（默认 `true`）：是否允许按直觉排序工具。
- `familiarityStrength`（0..1，默认 `1.0`）：连续控制熟悉度力度。`0` 关闭熟悉度；
  `0.5` 对应首次优化（`discount=0.15`、`half-life=6000`、`maxLogDiscount=ln2`、
  `exposureBudgetRatio=0.5`）；`1` 对应二次优化（`discount=0.20`、`half-life=12000`、
  `maxLogDiscount=ln2.5`、`exposureBudgetRatio=0.4`）。中间值按段线性插值；
  正力度均使用 `grace=1`、不清空连续使用次数。`0<s<=0.5` 时完整名额预算保持
  50%，之后随力度线性收紧到 40%。

这些字段保存在 `settings.json`。正式产品固定运行加权 Schema 直觉（最终二次优化参数），
不再在发布包里包含交错/完整对照切换或旧 profile 实验入口；产品 `MasterAgent` 与测试控制台
`AgentConsole` 仍使用同一个 `schemaIntuitionConfigForStrength()` 映射。
`Full` / `Alternating` 对照模式仅由测试工程编译（`ULINCORE_TEST_SCHEMA_VARIANTS`），
通过测试控制台的 `--schema full|alternating|weighted` 或 `ULINCORE_SCHEMA_MODE`
选择；测试用的
`schemaIntuitionWeightedEnabled` 字段只由 `AgentConsole` 读取，不属于产品设置。

`sessions.json` 的关键字段：

```json
{
  "workspaces": [
    { "id": "...", "title": "...", "path": "..." }
  ],
  "sessions": [
    { "id": "...", "workspaceId": "...", "cwd": "...", "title": "..." }
  ]
}
```

工作区归属有三条来源：

1. `session/list` 返回的 `workspaceId`；
2. `workspace/follow` 返回的 `sessionIds`；
3. `SessionCatalog::workspaceFor` 的 cwd 与 workspace.path 兜底匹配。

前两条由 ULinCore 的 `sessions.json` 与 master agent 提供；第三条是 UI 侧 `SessionCatalog` 的兜底。

`workspace/create` 按路径复用已有工作区；启动加载时会合并同路径的重复工作区，并把会话重新挂到保留的 id 上。

---

## 10. 扩展点

### 10.1 增加 NativeExecutor

实现 `NativeExecutor::execute(arguments, context) → ExecuteResult`，然后：

```cpp
kernel->executors().add(...);
```

扩展通过 `VirtualUlinCoreExecutorHost` 注册/注销；`builtin.*` 不允许覆盖。

### 10.2 换模型

实现 `UlinCoreModel`：

```cpp
QString name() const;
void start(const ModelRequest&, const ModelCallbacks&);
void cancel();
```

要求：

- 流式文本走 `onDelta`；
- 结束走 `onComplete`；
- 错误走 `onError`；
- `cancel()` 后不再回调。

### 10.3 加一个 shape

1. `ExecutionShape` 加枚举；
2. Planner 产出该 shape；
3. `ShapeRunner::run` 增加分支；
4. 新分支只调 runner，不直接碰 Session。

### 10.4 加一个 runner

1. 在 `intent/runner/` 建类；
2. 需要的话加进 `RunnerSet`；
3. 由 Planner 或 ShapeRunner 调用；
4. 当前 runner 通过 `Kernel*`（friend）访问宿主状态；新增 runner 应尽量把依赖显式传入，避免继续扩大 Kernel 耦合。

---

## 11. 调试与常见问题

### 工作区重启后跑到“未命名”

检查：

- `session/list` 是否带 `workspaceId`；
- `workspace/follow` 的 `sessionIds` 是否为空；
- `sessions.json` 里同一路径是否有多条 workspace。

当前实现会：

- 会话列表带 `workspaceId`；
- workspace 快照按 `workspaceId` 填 `sessionIds`；
- 加载时合并同路径重复工作区。

### 工具没有回包

检查：

- `FulfilmentScheduler` 是否还在跑；
- `TurnFulfiller::completeIntentFulfilment` 的代次号是否失效；
- `cancel()` 是否已经清掉排队任务。

### 生成没有落盘

检查：

- `finishTurn` 是否 `ok`；
- `finishPendingGeneration` 的 output / 引用 / 规则校验；
- `save` 标签与 `generationMode`。

### 取消后还有旧输出

回合用 `generation` 代次号隔离；旧回调应被丢弃。检查是否绕过 `TurnFulfiller` 直接发信号。

### 日志

- `Journal`：`turn/start`、`assistant/message`、`tool/call`、`tool/result`、`turn/end`；
- `qInfo` / `qWarning`：带 `[UlinCore]` 前缀。

---

## 12. 与词典的关系

- 本指南解释“怎么走、为什么这样走”；
- 词典只解释“这个词是什么”，按首字母排列，不提供操作步骤。

两者冲突时，以代码为准，并同步修正文档。
