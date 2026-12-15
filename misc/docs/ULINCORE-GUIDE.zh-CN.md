# ULinCore 架构与使用指南

> 本指南解释 ULinCore 的分层、调用链和扩展点；名词定义见 `Dictionary/ULINCORE-DICTIONARY.zh-CN.md`。
> 当前代码状态：Kernel 只保留装配、Store、信号与生命周期；模型回合、形态执行、渲染、填充、生成由 `intent/runner/` 承担，Native / Chain 语义执行由 `intent/IntentRunner` 承担。

---

## 1. 心智模型

先把四个东西分开：

| 名字 | 含义 |
|---|---|
| `Intent` | 能力定义：prompt / skill / executor / chain |
| `IntentInvocation` | 一次调用的归一化请求 |
| `IntentCall` | `types/Types.h` 的结构体：模型侧一次工具调用；TurnInvoker 会转成 IntentInvocation |
| `IntentResult` | 一次执行的结果 |

`IntentCall` 只存在于模型边界；用户 `/it` 和链步骤直接构造 `IntentInvocation`。

一次调用只做三件事：

```text
谁发起（Invoker）
  → 问 Planner：这次怎么走
  → 按计划调 Runner 执行
  → 结果回到发起者消化
```

Planner 决定顶层 DispatchRoute；Runner 仍做步骤级分支（如 Native/Chain、复核跳过）和 planCall 校验。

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
    IntentInvocation.h        调用请求（纯头文件）
    IntentRunner.{h,cpp}      执行 Native / Chain
    IntentStore.{h,cpp}       定义持久化
    resolve/
      InvocationParser.{h,cpp}  /it 文本 → IntentInvocation
      IntentPlanner.{h,cpp}     plan / dispatch / planCall
      Binding.{h,cpp}           参数、$ref、模板
    runner/
      TurnInvoker.{h,cpp}       模型回合与工具循环
      CallScheduler.{h,cpp}     线程池调度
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
| `CallScheduler` | 把 `IntentRunner` 放到线程池 | 决策、解析 |
| `TurnInvoker` | 模型回合、工具循环、回合状态 | 生成固化、填充、渲染 |
| `ShapeRunner` | 按 shape 调具体执行者 | 决定 shape |
| `DirectExecutionRunner` | `/it` 直接执行的回合生命周期 | 模型 tool call |
| `ContentRunner` | 渲染 prompt / skill / 模板 | 执行 Native |
| `FillRunner` | 变量填充回合与状态 | 执行 Intent |
| `GenerationRunner` | 生成、作者化、固化 | 普通对话循环 |
| `NativeExecutor` | 单个原生工具 | Intent 路由 |

---

## 3. 一次 `/it` 的入口

```text
Kernel::run(text)
  → InvocationParser::parse(text) → IntentInvocation
  → Planner::dispatch(invocation, runners)
```

`Planner::dispatch` 先 `plan()`，再按 `DispatchRoute` 调 runner：

| route | 去向 |
|---|---|
| `Error` | `ModelRunner::fail` → `errorOccurred` |
| `Prompt` | `ModelRunner::prompt` → `TurnInvoker::runPromptText` |
| `DefinitionOnly` | `DefinitionRunner::add` |
| `DefinitionAndExecute` | `DefinitionRunner::add` → `ShapeRunner::run` |
| `Generation` | `GenerationRunner::run` |
| `Execution` | `ShapeRunner::run` |

`Planner::plan` 会做：

1. `InvocationParser` 已给的结构；
2. 标签、caller、generationMode、definition 冲突校验；
3. 查 `IntentStore`；
4. 产出 `InvocationPlan { route, intent, execution, error }`。

---

## 4. 执行形态

`ShapeRunner::run` 只按 `ExecutionPlan` 执行：

| shape | 执行 |
|---|---|
| `Content` | `ContentRunner::renderContent` → `GenerationRunner::finishGeneratedTurn` |
| `PromptTurn` | `ShapeRunner` 拼文本 → `TurnInvoker::runPromptText` |
| `Native` | `DirectExecutionRunner::run` |
| `Chain` | `DirectExecutionRunner::run` |
| `Empty` | `TurnInvoker::runEmpty` |
| `None` | 报错 |

`ContentPick` 决定取哪几段：

```text
Prompt / Skill / PromptAndSkill / ExternalPromptAndSkill / None
```

`ContentPick` 由 `ShapeRunner` / `TurnInvoker` 读取；`ContentRunner` 只接收 `asSkill` / `withSkill` 两个布尔并渲染单段。PromptTurn 的 `prompt + "\n\n[Skill]\n" + skill` 拼接在 `ShapeRunner`。

用户侧和模型侧的区别由 `planExecution` 按 `invocation.caller` 判定；`CallSource` 只用于 `planCall` 的来源校验。复核步骤由 `IntentRunner.cpp` 内的 `isReviewStep(...)` 自由函数判断，条件是 `target.name == "null"`、tags 含 `asPrompt` / `asSkill` / `withSkill`，或目标只有 prompt / skill 且无 native / chain。

---

## 5. 模型回合与工具循环

`TurnInvoker` 持有回合状态：

```text
running / cancelled / generation / turnId / steps
pendingText / pendingThinking / toolError* / turnUsage
```

### 5.1 起一步

```text
TurnInvoker::runPromptText
  → Session 追加用户消息
  → 重置回合状态
  → journal turn/start
  → startStep

TurnInvoker::startStep
  → PromptBuilder::buildSystemPrompt
  → 过滤孤立 IntentResponse
  → tools = executableIntentSchemas
  → QTimer::singleShot(0) → model->start
```

### 5.2 收模型回包

```text
onComplete
  → TurnInvoker::handleComplete
      ├ 记录 assistant 消息 + usage
      ├ 无 calls → finishTurn
      └ 有 calls → callIntent(0)
```

### 5.3 逐个执行工具

```text
TurnInvoker::callIntent(i)
  ├ 校验 tags / caller / generation
  ├ 生成期记账：stepId / output 检查 → 临时 defConst → constraints → resolveArguments
  ├ 解析目标 Intent（内联或 Store）
  ├ null → 提前成功
  ├ 构造 IntentInvocation
  ├ Planner::planCall
  ├ Content      → ContentRunner
  ├ Native/Chain → ShapeRunner::execute
  └ Empty        → 成功空结果

TurnInvoker::completeIntentCall
  ├ 截断结果
  ├ 生成期 scope / defVar
  ├ 写 IntentResponse
  ├ journal / emit
  ├ 失败计数
  └ 下一个 call 或 startStep
```

工具结果以结构化 envelope 回给模型：

```json
{ "ok": true, "data": { }, "error": null }
```

`CallScheduler` 只负责把 `IntentRunner` 放到线程池；完成回调在 worker 线程触发，由发起方切回主线程。

---

## 6. 链执行与变量填充

`IntentRunner` 执行一棵链：

```text
IntentRunner::call
  ├ Native → NativeRegistry → NativeExecutor
  └ Chain  → 遍历 steps
       ├ applyStepConstants（defConst）
       ├ metadata.constraints 全部成立才继续
       ├ 复核步骤？应用 defVar 后跳过执行
       ├ Planner::planCall（只校验错误，shape 未使用）
       ├ referencesStep 检查
       ├ resolveArguments（$ref）
       ├ nested.call（Native / Chain）
       └ applyStepVariables（defVar）
```

### 6.1 变量填充

仅当 defVar 没有 `value` / 当前步 / prefilled / bound，且 `source.kind=reasoning` 时：

```text
IntentRunner
  → filler(request, context)
  → FillerRunner::fill
      ├ Kernel 线程：FillRunner::runFillBlocking
      └ worker 线程：BlockingQueuedConnection 切回 Kernel
  → FillRunner 在当前 Turn 内直接 model->start
      → QEventLoop 同步等待
      → 模型只允许发 null IntentCall
      → metadata.caller = "filler"
      → metadata.defVar = [{ name, value }]
  → 值回到本次变量池
```

其它缺值直接报错。模型 tool call 路径的 filler 为空，只把 `_fillRequests` 回传给模型，不在本步填充。

约束：

- 只填当前目标；
- 最多 32 轮；
- 连续 2 轮没有产出会追加提醒；
- 填充结果不落盘。

---

## 7. 生成

入口：`Planner::dispatch` 的 `Generation` → `GenerationRunner::run`。

### 7.1 三种模式

| generationMode | 行为 |
|---|---|
| `snapshot` | 直接按模型给出的调用固化 |
| `ruleDependent` | 允许规则对象，要求 output 引用 steps / variables |
| `agentDependent` | 先用工具工作并捕获调用，再固定成 Intent；`rawGen` 才走纯 authoring；`generateOnly` 只落库 |

### 7.2 生成回合

```text
GenerationRunner::run
  ├ genSkill（要求 generationMode=agentDependent；必须有 prompt；禁止外部 skill）
  │     → runSkillAuthoring
  │     → 模型写 skill 文本
  │     → addIntent
  │     → generateOnly ? finishGeneratedTurn : runPromptText
├ agentDependent → 工具工作 → finishPendingGeneration（固定 Intent）
├ agentDependent + rawGen → runAgentAuthoring（纯 authoring）
  │     → 模型返回 Intent JSON
  │     → parseIntentJson / 校验
  │     → addIntent
  │     → generateOnly ? finishGeneratedTurn : executeAuthoredIntent
  ├ generateOnly（带 prompt、不能带 definition）→ addIntent → finishGeneratedTurn
  └ 默认 → 设置 generationPending → TurnInvoker::runPromptText
```

### 7.3 固化

```text
TurnInvoker::finishTurn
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

- 含义：一次调用或一个链步骤的修饰标签数组。
- 依赖于：取值属于标签词表；同一标签最多出现一次。
- 冲突项：未知标签、重复标签。

#### caller

- 含义：调用方标记，取值为 `user`、`agent`、`chain`、`filler`。
- 依赖于：同一次调用只能取一个值。
- 冲突项：无（具体取值的限制见 8.4）。

#### Intent

- 含义：定义型调用的内联 Intent 定义。
- 依赖于：定义型。
- 冲突项：执行型（asPrompt / asSkill / withSkill）；生成型（generationMode / generationRules / generateOnly / genSkill / agentDependent）；外置 prompt / skill；caller=chain。

#### generationMode

- 含义：生成规则模式，取值为 `snapshot`、`ruleDependent`、`agentDependent`；对象形态同时设置 `generationRules` 和 `hasGenerationMode`。
- 依赖于：取值为 `agentDependent` 时必须有外置 `prompt`。
- 冲突项：执行型（asPrompt / asSkill / withSkill）；定义型（Intent）；defineOnly；caller=agent；caller=chain。

#### generationRules

- 含义：generationMode 对象形态携带的规则对象；Parser 设置它时会同时置 `hasGenerationMode`。
- 依赖于：`generationMode` 对象形态。
- 冲突项：定义型（Intent）；执行型（asPrompt / asSkill / withSkill）；defineOnly；generateOnly；genSkill；caller=agent；caller=chain（仅当 Parser 以对象形态设置它、同时置 hasGenerationMode=true 时；单独赋值 generationRules 不触发）。

#### prompt（外置）

- 含义：本次调用临时覆盖目标 prompt 的模板。
- 依赖于：无。
- 冲突项：asPrompt、withSkill、`Intent`、caller=agent、caller=chain。

#### skill（外置）

- 含义：本次调用临时覆盖目标 skill 的模板。
- 依赖于：无。
- 冲突项：asPrompt（除非同时有 withSkill）、genSkill、`Intent`、caller=agent、caller=chain。

#### defConst

- 含义：链步骤或生成期调用中的常量数组。
- 依赖于：无。
- 冲突项：无（name/value/forceConst 的取值约束见词条含义）。

#### defVar

- 含义：链步骤或生成期调用中的变量数组。
- 依赖于：无。
- 冲突项：无（name/source/description 的取值约束见词条含义）。

### 8.1.1 工具参数 stepId

`stepId` 是工具参数顶层的可选字符串，与 `__ulincore_meta` 同级。生成时用它命名步骤并解析 `steps.<id>`，省略时内核补名。固化后写入 `ChainStep.id`。旧调用的 `metadata.stepId` 仍可读取。

独立工具若已声明同名业务参数，保留该业务值。需要同时指定步骤名时使用统一工具，例如 `{"name":"lookup","stepId":"find","arguments":{"stepId":42}}`。

### 8.1.2 步骤约束 constraints

生成时，只在前提变化会改变动作选择时给该动作加约束。独立工具和统一工具都使用 `__ulincore_meta.constraints`，保存时原样写入 `chain.steps[i].metadata.constraints`。例如，先读取日志，仅在发现 ERROR 后搜索上下文。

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
- 先校验整个数组的结构，再按顺序求值，全部成立才执行。生成时未命中会将原因反馈给当前 Agent，失败调用及其常量不进入链。复用时未命中会停止，返回步骤、约束下标和该项理由。引用缺失、操作数类型错误单独报告。
- 旧步骤外层 `constraints.when` 数组在读取时迁移。单条件继承原理由，整组说明保留在 `metadata.legacyBecause`。内外两处同时声明约束时校验失败。

### 8.2 Intent 模式

ULinCore 顶层只有三种 Intent 模式，不单独立词条：

- **定义型**：调用带内联 `Intent` 定义。`DefinitionOnly` 只落库；`DefinitionAndExecute` 落库后继续执行。
- **生成型**：目标名字不存在，由 GenerationRunner 生成。`generationMode`、`generateOnly`、`genSkill` 属于这一类。
- **执行型**：目标已存在，由 ShapeRunner 执行。`asPrompt`、`asSkill`、`withSkill` 属于这一类。

对应入口 `DispatchRoute` 的 `DefinitionOnly` / `DefinitionAndExecute`、`Generation`、`Execution`。执行型内部的 Content / PromptTurn / Native / Chain / Empty 是 `ExecutionShape`，这里不展开为词条。

### 8.3 标签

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

- 含义：定义落盘开关；addIntent 总会写内存 Store，save 决定是否写 `intents.json`。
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
- 行为：不带 generateOnly 时 authoring → 调用 → 失败迭代；带 generateOnly 时只做初始生成。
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

- 含义：变量填充回合。
- 依赖于：无。
- 冲突项：与 `user` / `agent` / `chain` 互斥。

## 9. 状态与持久化

### 9.1 状态归属

| 状态 | 归属 |
|---|---|
| Store / Session / Journal / Model / Options | `Kernel` |
| 回合：running / cancelled / generation / turnId / steps / usage / pending / toolError | `TurnInvoker` |
| 生成：pending / name / prompt / skill / rules / scope / calls / stepCounter 等 | `GenerationRunner` |
| 填充：requests / values / loop / rounds / blocking | `FillRunner` |

### 9.2 本地数据

目录：`<exe>/data/ulincore/`

```text
settings.json        设置
intents.json         Intent 定义
sessions.json        会话与工作区索引
sessions/<id>.json   每个会话的事件账本
launch-root/         默认工作目录
```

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

- `CallScheduler` 是否还在跑；
- `TurnInvoker::completeIntentCall` 的代次号是否失效；
- `cancel()` 是否已经清掉排队任务。

### 生成没有落盘

检查：

- `finishTurn` 是否 `ok`；
- `finishPendingGeneration` 的 output / 引用 / 规则校验；
- `save` 标签与 `generationMode`。

### 取消后还有旧输出

回合用 `generation` 代次号隔离；旧回调应被丢弃。检查是否绕过 `TurnInvoker` 直接发信号。

### 日志

- `Journal`：`turn/start`、`assistant/message`、`tool/call`、`tool/result`、`turn/end`；
- `qInfo` / `qWarning`：带 `[UlinCore]` 前缀。

---

## 12. 与词典的关系

- 本指南解释“怎么走、为什么这样走”；
- 词典只解释“这个词是什么”，按首字母排列，不提供操作步骤。

两者冲突时，以代码为准，并同步修正文档。
