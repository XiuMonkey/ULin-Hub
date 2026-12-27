# ULinCore 词典（简体中文）

> 只解释 ULinCore 领域内的名词；不按模块或流程分组，也不提供操作步骤。
> 排序：按名称首字母（中文按拼音）。

## A

### asPrompt

- 定义：履行标签；只读取目标的 prompt 内容，不执行其 chain / native。
- 差异：模型侧作为 Content 返回；用户侧作为 PromptTurn 起模型回合，且不接受外部 prompt。

### asSkill

- 定义：履行标签；只读取目标的 skill 内容，不执行其 chain / native。
- 差异：用户侧必须同时提供外置 prompt，组合成 PromptTurn。

## B

### 变量填充

- 定义：链复用或生成期 live 绑定时，当链步骤的 defVar 没有现成值时，FillRunner 在当前 Turn 内按需履行只读 Intent 调查，最终通过一次独立的 `null` 调用提交 `name` 和 `value`。目标携带 `source`：`reasoning` 按描述推理；`step` 指定作为推断证据的源头 `stepId`（可选 `path`）。
- 边界：用户通过 `/it` 或 Agent 通过工具履行链时都支持填充。只填当前目标，结果进入本次变量池。调查链禁止再次触发填充。

### 标签

- 定义：IntentFulfilmentRequest.tags、IntentCall.metadata.tags 与 ChainStep.metadata.tags 中的履行请求修饰。
- 当前值：`asPrompt`、`asSkill`、`withSkill`、`save`、`defineOnly`、`generateOnly`、`genSkill`、`rawGen`、`getDef`。
- 边界：标签组合由 Planner 校验；TurnFulfiller / IntentRunner / GenerationRunner 仍会按标签决定分支。

## C

### caller

- 定义：IntentFulfilmentRequest.caller 与 IntentCall.metadata.caller 中的请求发起方字段，取值如 `user`、`agent`、`chain`、`filler`。
- 边界：是协议字段，不是 Fulfiller 角色本身。

### 参数

- 定义：一次 Intent 履行的输入对象，对应 IntentFulfilmentRequest.args / IntentCall.arguments。
- 边界：参数在绑定后进入执行上下文，不改变 Intent 定义。

### 参数绑定

- 定义：按 Intent.parameters 校验实参、补默认值并生成 params 的过程。
- 实现：Binding::bindParameters。

### 参数声明

- 定义：Intent.parameters 中的参数描述，包含 name/type/defaultValue。
- 边界：defaultValue 为 undefined 表示必填；只描述输入，不负责取值。

### Chain Intent

- 定义：chain 非空（至少一个分支含有步骤）的 Intent。
- 边界：从入口分支 `chain[0]` 进入，按步骤顺序执行；带 `onFalse` 的条件步骤为假时跳到目标分支首步，不返回原链。分支自然结束即结束，不会自动进入下一条。步骤可引用其它 Intent；Native 优先，只有无 Native 时才走 Chain。

### ChainBranch

- 定义：`IntentChain.branches` 中的一条平级链，持有该分支最终的 `QVector<ChainStep> steps`。
- 边界：入口是 `branches[0]`；一条分支结束不会自动进入下一条。跨分支只通过条件步骤顶层的 `onFalse`；所有分支都必须非空、从入口经跳转可达，且图必须无环（首版按源码步骤 ID 全局唯一）。

### ChainStep

- 定义：链中的一个步骤，包含 id、intent、arguments 与 metadata；可选顶层 `onFalse` 是整数分支下标。可选的 `metadata.constraints` 为数组，每项包含一个 `when: {left, op, right}` 和可选的 `because` 说明。所有条件都成立才执行步骤。
- 边界：`onFalse` 只允许写在有非空 `metadata.constraints` 的步骤顶层，缺省与 `0` 分开（`0` 是明确目标）；工作调用与 `__ulincore_meta` 不能夹带它。条件为假时有目标就跳到目标分支首步，只带进入触发步前的作用域（不带本步 `defConst`/`defVar`/结果）；无目标才返回失败。首个假值连同证据和 `because` 记录在错误的 `constraints[i]` 与结果的 `_onFalseEvidence`；引用/求值错误不会跳转。汇合时同一命名空间按路径交集判断可读、按并集判断重名。

### ContentPick

- 定义：内容读取枚举，取值为 `Prompt`、`Skill`、`PromptAndSkill`、`ExternalPromptAndSkill`、`None`。
- 作用：由 ShapeRunner / TurnFulfiller 读取并决定内容组合；ContentRunner 只接收 asSkill / withSkill 两个布尔并渲染单段。

### ContentRunner

- 定义：渲染 prompt / skill / 模板的 runner。
- 边界：不执行 Native，不起模型回合。

## D

### defConst

- 定义：链步骤 metadata 中的常量数组，元素为 `{name, value}`；可选 `description`、`forceConst`。
- 作用：执行该步骤前写入作用域 constants。

### defineOnly

- 定义：履行标签；只定义并落库，不执行。
- 边界：必须与 save 同用，并携带完整 Intent 定义。

### DefinitionRunner

- 定义：Planner 的定义入口，把 Intent 交给 Kernel 落库。
- 边界：不执行、不生成。

### defVar

- 定义：链步骤 metadata 中的变量数组，元素包含 `name`、`source`、`description`；生成期工具调用可临时带 `value`。
- 作用：命名空间 `variables.*` 与 `steps.*` 独立；没有 value / prefilled / bound 时通过 filler 推断并写入本次变量池，不把当前步结果直接当作变量值；没有 filler 时明确报错。

### DirectExecutionRunner

- 定义：`/it` 直接执行的回合生命周期：开回合、调度执行、收结果、结束回合。
- 边界：只处理直接执行，不处理模型 tool call。

### DispatchRoute

- 定义：一次 `/it` 的顶层路由枚举。
- 取值：`Error`、`Prompt`、`DefinitionQuery`、`DefinitionOnly`、`DefinitionAndExecute`、`Generation`、`Execution`。

## E

### ExecuteResult

- 定义：NativeExecutor 的返回值，包含 ok、content、data、error、kind。
- 边界：由 IntentRunner 包装成 IntentResult。

### ExecutionPlan

- 定义：执行型计划，包含 ExecutionShape、ContentPick 与错误文本。
- 边界：只描述怎么执行，不包含执行结果。

### ExecutionShape

- 定义：执行形态枚举。
- 取值：`Content`、`PromptTurn`、`Native`、`Chain`、`Empty`、`None`。

### ExecutorContext

- 定义：原生执行器的运行时环境，包含 workspaceRoot、sessionId、turnId、allowWrites、allowShell、allowFullAccess、variables。
- 边界：不是 Intent 参数，用户不能通过 `/it` 修改。

### ExecutorHost

- 定义：ULinCore 暴露给扩展的执行器注册宿主，接口为 `VirtualUlinCoreExecutorHost`。
- 边界：`builtin.*` 不允许扩展覆盖；ID 必须唯一。

## F

### FillerRunner

- 定义：filler 的跨线程适配器；worker 需要填值时阻塞切回 Kernel 线程。
- 边界：只做线程切换，填充逻辑在 FillRunner。

### FillRunner

- 定义：变量填充回合的实现与状态持有者。
- 边界：管理当前目标、调查记录、重试和提交，复用 ShapeRunner 执行调查工具。

### Fulfiller

- 负责组织意图履行的角色。用户入口由 `Kernel` 承担，模型回合由 `TurnFulfiller` 承担，链步骤由 `IntentRunner` 承担。

### FulfilmentKind

- `IntentFulfilmentRequest.kind` 的取值为 `Prompt`、`Intent`、`Empty` 或 `Error`。

### FulfilmentPlan

- 定义：`Planner::plan` 返回的顶层履行计划，包含 `route`、`intent`、`definition`、`execution` 和 `error`。
- 边界：不执行、不落盘。

### FulfilmentScheduler

- 定义：线程调度器；把 IntentRunner 放到 QThreadPool 执行，并在完成后回调结果。
- 边界：不决策、不解析、不执行语义；只负责线程与回调。

### FulfilmentSource

- 定义：履行请求来源枚举，取值为 `UserText`、`Agent`、`Chain`、`Filler`。
- 作用：Planner 按来源限制允许的路由与标签。

## G

### generateOnly

- 定义：履行标签；只生成并落库，不执行生成结果。
- 边界：必须与 save 同用；必须有 prompt；不能带 definition；显式给 generationMode 时要求 agentDependent。

### generationMode

- 定义：生成规则模式，取值为 `snapshot`、`ruleDependent`、`agentDependent`；对象形态同时设置 generationRules 与 hasGenerationMode。
- 作用：agentDependent 默认先工作再固定 Intent；rawGen 才走纯 authoring。

### generationRules

- 定义：generationMode 对象形态携带的规则对象。
- 边界：Parser 设置它时同时置 hasGenerationMode；在 Parser 输入中因此继承 generationMode 与定义型 / 执行型的冲突。

### GenerationRunner

- 定义：生成、agent authoring、skill authoring 与生成固化的 runner。
- 边界：默认生成（snapshot / ruleDependent / agentDependent 工作回合）通过 TurnFulfiller 起模型；rawGen 的 runAgentAuthoring / runSkillAuthoring 直接调用 model->start。

### genSkill

- 定义：履行标签；必须最终有 skill；prompt 仍保留并用于后续执行。
- 边界：需要模型；要求 generationMode=agentDependent；必须有 prompt；skill 缺失时先生成；禁止外部 skill。

### getDef

- 执行型履行请求的只读查询标签。用户入口走 `DefinitionQuery`，模型侧由 `TurnFulfiller` 处理统一工具 `intent` 的查询。两者均返回已有定义，不执行目标。

### rawGen

- 定义：履行标签；在 `generationMode=agentDependent` 下跳过工具工作，改为纯思考 authoring。
- 边界：必须配合 agentDependent；与 asPrompt / asSkill / withSkill / Intent 定义 / defineOnly 冲突；默认执行新生成的 Intent，失败时迭代。带 `generateOnly` 时只生成，不执行、不迭代。
## I

### Intent

- 定义：ULinCore 的核心数据模型，描述一个可履行的意图。
- 字段：name、description、parameters、prompt、skill、executor、chain。
- 边界：Intent 是定义，不是一次履行。

### IntentCall

- 定义：`types/Types.h` 中的结构体，表示模型侧一次工具调用，字段为 id、name、arguments、metadata、stepId。id 配对工具回包，stepId 标识生成链中的步骤。
- 边界：`TurnFulfiller` 保留工具调用记录，在需要规划执行形态时构造 `IntentFulfilmentRequest`。

### IntentChain

- 定义：Intent 的链式执行体，包含平级链数组 `branches`；每个 `ChainBranch` 持有该分支的 `steps`。
- 边界：与 Prompt、Native 可同时存在；Native 优先，只有无 Native 时才走 Chain。

### IntentFulfilmentParser

- `FulfilmentParser.h` 中的解析器。`IntentFulfilmentParser::parse` 将用户输入解析为 `IntentFulfilmentRequest`。语义校验和路由由 Planner 负责。

### IntentFulfilmentRequest

- 定义：归一化的 Intent 履行请求。
- 主要字段包括 `kind`、`rawText`、`promptText`、`intentName`、`args`、`rawMetadata`、`tags`、`caller`、`generationMode`、`generationRules`、`definition`、`promptOverride`、`skillOverride` 和 `error`。
- 用户输入、模型工具调用、链步骤和变量填充共用这一请求结构。

### IntentResult

- 定义：一次 Intent 履行的结果，包含 ok、content、data、error、errorCode、errorDetails、display、kind。
- 边界：模型侧会再包成 JSON envelope；直接执行侧作为最终回答。

### IntentRunner

- 定义：`IntentRunner::fulfil` 负责履行 Native 或 Chain 形态的 Intent，执行前校验整图与引用，从入口分支 `chain[0]` 进入；条件步骤顶层 `onFalse` 指向目标分支首步时按跳转执行，分支自然结束即结束。
- 边界：不解析输入、不起模型回合；复核步骤在 planFulfilment 之前跳过；非复核链步骤会调用 Planner::planFulfilment，但只检查 error，shape 结果未使用。假值跳转恢复进入触发步前的作用域；引用或求值错误不跳转。跳转证据写入结果的 `_onFalseEvidence`。

### IntentStore

- 定义：Intent 的内存集合与持久化入口。
- 边界：不执行 Intent，不解析 `/it`。

### /it

- 定义：用户表达 Intent 履行请求的语法，由 `IntentFulfilmentParser::parse` 解析为 `IntentFulfilmentRequest`。
- 边界：只在用户输入侧出现，不是模型协议。

## J

### Journal

- 定义：追加式 JSONL 事件账本。
- 边界：不是模型上下文，也不是 IntentStore。

## M

### 模板

- 定义：prompt / skill 中的模板，形式为字符串、数组（字符串或 `$ref`）或单个 `$ref`，由 Binding 按当前作用域渲染。
- 边界：渲染结果进入 PromptTurn 或 Content，不改变 Intent 定义。

### Model

- 定义：生成文本与工具调用的模型接口。
- 边界：Model 不是 Agent；回合循环由 TurnFulfiller 负责。

### ModelRunner

- 定义：Planner 的模型回合入口，转发给 TurnFulfiller。
- 边界：不持有回合状态。

## N

### Native Intent

- 定义：executor 非空的 Intent。
- 边界：由 NativeRegistry 找到 NativeExecutor 执行。

### NativeExecutor

- 定义：原生功能执行接口；`execute(arguments, context)` 返回 ExecuteResult。
- 边界：不解析 `/it`，不解析 Intent 名称。

### NativeRegistry

- 定义：NativeExecutor 的注册表，按完整 executor ID 查找。
- 边界：不做去前缀回退；扩展通过 ExecutorHost 注册。

### null Intent

- 定义：name 为 `null` 的特殊 Intent。
- 作用：链步骤用它承载 defVar；填充回合必须用它单独提交当前变量。

## O

### Output Intent

- 定义：name 为 `output` 的 Intent，用 template 生成最终文本。
- 边界：无副作用；ruleDependent 生成要求 output 引用 steps / variables。

## P

### Planner

- 定义：`UlinCoreIntentPlanner`，一次履行的策略与入口分发。
- `plan` 返回顶层 `FulfilmentPlan`，`dispatch` 按计划分派给对应的 Runner。对于已确定的目标，`planFulfilment` 校验请求来源与权限，返回 `ExecutionPlan`。
- 边界：不执行语义、不落盘、不碰会话。

### Prompt + Skill Intent

- 定义：同时带 prompt 与 skill 的 Intent。
- 边界：agent 无标签时按 Content/PromptAndSkill 读取；用户无标签时只走 prompt，不会自动附带 skill。

### Prompt Intent

- 定义：只有 prompt、没有 chain / native 的 Intent。
- 边界：用户请求履行时进入 PromptTurn；模型侧读取时作为 Content。

### PromptBuilder

- 定义：按履行阶段构建系统提示词的组件。
- 边界：只生成文本，不改 Intent，不碰会话账本。

### PromptPhase

- 定义：`PromptContract::Phase`，系统提示词所处阶段。
- 取值：`Chat`、`Generation`、`Authoring`、`SkillAuthoring`。

## R

### $ref

- 定义：参数或模板中的引用对象，指向 `inputs.*`、`steps.*`、`variables.*` 或 `constants.*`。
- 边界：由 Binding 解析；引用的值在运行时才确定。

### Runner

- 定义：执行侧模块的统称。
- 成员：TurnFulfiller、ShapeRunner、DirectExecutionRunner、FillRunner、FillerRunner、GenerationRunner、ContentRunner、ModelRunner、DefinitionRunner、FulfilmentScheduler。
- 边界：顶层 DispatchRoute 由 Planner 决定；runner 仍做步骤级分支和 planFulfilment 校验。

### RunnerSet

- 定义：Planner 可调用的 runner 指针集合。
- 成员：model、generation、definition、shape。

### RunnerSupport

- 定义：runner 共用的内联辅助函数集合，如结果 envelope、截断、生成参数化。
- 边界：不持有状态。

## S

### save

- 定义：定义或生成时请求持久化。带 `save` 时，`addIntent` 先提交意图库文件，成功后更新内存。保存失败返回错误并保留原定义。
- 边界：内联定义带 `save` 时，默认在保存成功后执行，配合 `defineOnly` 则仅保存。对已有 Intent 单独使用 `save` 会被拒绝，也不能与执行标签同用。

### Session

- 定义：连续多轮对话及其消息账本。
- 边界：Session 不等于单次 Turn。

### ShapeRunner

- 定义：按 ExecutionShape 执行 Content / PromptTurn / Native / Chain / Empty 的 runner。
- 边界：不决定 shape；shape 来自 Planner。持有 FulfilmentScheduler。

### Skill-only Intent

- 定义：只有 skill、没有 prompt / chain / native 的 Intent。
- 边界：agent 无标签时按 Content/Skill 读取；用户侧需要 asSkill + 外部 prompt，否则得到 Empty。

## T

### Turn

- 定义：一次用户输入到结束的完整执行周期。
- 边界：一轮可以包含多次 IntentCall。

### TurnFulfiller

- 定义：模型回合的履行者与状态机。
- 职责：beginTurn、runPromptText、startStep、handleComplete、fulfilIntent、completeIntentFulfilment、respond、fail、finishTurn。
- `fulfilIntent` 通过 `Planner::planFulfilment` 取得执行计划，交给 `ShapeRunner::executeTool` 处理。`completeIntentFulfilment` 记录结果并继续工具循环。
- 状态：running、cancelled、generation、turnId、steps、usage、pending、toolError。

## U

### __ulincore_meta

- 定义：模型工具 arguments 中的 ULin 保留键。
- 作用：承载 tags、Intent 等 metadata。
- 边界：只在模型协议中出现；内核内部使用 IntentCall.metadata。

### UlinCoreKernel

- 定义：ULinCore 的内核门面。
- 职责：run / cancel / set*、Runner 装配、IntentStore、Journal、信号。
- 边界：不再持有模型回合、生成、填充状态，也不直接执行工具。

### UlinCoreMasterAgent

- 定义：ULinCore 的 Master Agent 适配层。
- 职责：接 session/prompt，转发 Kernel 信号，维护会话/工作区索引。
- 边界：不参与 Intent 路由与执行。

## W

### wire name

- 定义：发给模型的合法 function name。
- 规则：合法名（a-z、A-Z、0-9、`_`、`-`）原样保留；以 `intent_` 开头或含其它字符时编码为 `intent_<base64url>`。
- 边界：只存在于模型边界；Kernel 内部仍用原 Intent 名。

### withSkill

- 定义：履行标签；读取 prompt 并附带 skill。
- 差异：必须与 asPrompt 同用；用户侧作为 PromptTurn，模型侧作为 Content。

### workflow_skill

- 定义：随系统提示词注入的通用工作流方法。
- 来源：`UlinCoreKernel::Options::workflowSkill`。
- 边界：是提示词内容，不是 Intent 的 skill 字段。

## Y

### 元数据

- 定义：IntentCall.metadata 或 ChainStep.metadata 中的履行请求附加信息，如 tags、caller、Intent、generationMode、generationRules、defConst、defVar、constraints、prompt/skill overrides。
- 请求级元数据修饰本次履行。固化为链步骤时，步骤所需的元数据（如 `constraints`）保存在定义的 `ChainStep.metadata` 中。
