# ULinCore 名词字典

> 本字典是 ULinCore 术语的唯一规范来源。
> 旧版 ULinCore 设计文档已移入 `misc/docs/Archive/`，仅作历史参考。
> 矩阵见第 8 节。

> 用途：统一 ULinCore 术语，区分容易混淆的概念。
> 原则：一个词只表达一个概念；与代码冲突时，先修正本字典或代码，不允许两套说法并存。

---

## 1. 核心对象

### Intent

- 英文：Intent
- 定义：一个可执行能力的声明。
- 组成：`name`、`description`、`parameters`、`prompt`、`skill`、`chain`、`executor`、`generationFidelity`。
- 边界：Intent 是“能力声明”，不是一次调用，也不是执行结果。
- `chain` 是 Intent 的字段，替换旧的顶层 `steps` 数组。
- `generationFidelity` 可选：`snapshot` / `ruleDependent` / `agentDependent`。

### IntentChain

- 英文：IntentChain
- 定义：Intent 内部的调用链声明。
- 组成：`constants`、`variables`、`steps`。
- 边界：`chain` 是 Intent 的字段，不是独立 Intent；`chain.steps` 才是步骤序列。

### IntentStep

- 英文：IntentStep
- 定义：`chain.steps` 中的一个调用节点。
- 组成：`id`、`intent`、`arguments`、`constraints`。
- `constraints`：`when`（前置条件）与 `because`（模型理由）；默认无。
- 边界：不保存调用 id/result/执行日志；`intent` 必须是已存在的 Intent 名。

### IntentVariable

- 英文：IntentVariable
- 定义：`chain.variables` 中声明、需要人或 Agent 推断的值。
- 组成：`name`、`type`、`description`。
- 边界：不是调用方必填参数；未解析时执行应明确失败或请求协助。

### IntentCall

- 英文：IntentCall
- 定义：一次“调用 Intent”的请求。
- 组成：`name`、`arguments`、`metadata`。
- 不要称为：ToolCall。
- 边界：IntentCall 只描述“调用什么、参数是什么”，不描述执行结果。

### IntentResult

- 英文：IntentResult
- 定义：一次 Intent 调用的结果。
- 组成：成功/失败、`content`、`data`、`error`。
- 不要称为：ToolResult。
- 边界：`IntentResult` 是 call 的结果，不等于 Native execute 的原始结果。

### ExecuteResult

- 英文：ExecuteResult
- 定义：`NativeExecutor::execute()` 的原始执行结果。
- 组成：`ok`、`content`、`data`、`error`。
- 边界：`ExecuteResult` 只属于 execute 层；`IntentCaller` 会把它转换成 `IntentResult`。

### Native Intent

- 中文：原生 Intent
- 定义：`executor` 非空的 Intent。
- 执行：`IntentCaller` 查 `NativeRegistry`，调用对应 `NativeExecutor`。
- 边界：Native Intent 仍然由 Intent 声明，不直接暴露给 Agent 调 executor。

### Prompt Intent

- 中文：提示词 Intent
- 定义：没有 Native/Chain，主要靠 `prompt` 执行的 Intent。
- 执行：展开 `prompt` 后交给模型。
- 边界：Prompt Intent 可以被用户或 Agent 调用；不递归起额外模型回合。

### Chain Intent

- 中文：调用链 Intent
- 定义：`chain.steps` 非空的 Intent。
- 执行：按顺序调用其他 Intent，可递归；子链只向父级返回最后一个 step 的结果。
- 边界：`chain.steps` 保存 `id`、`intent`、`arguments`、`constraints`，不保存 result/执行日志。
- 中间步骤结果只进入子链内部值池，不作为父链或模型上下文中的拼接文本。

### IntentStore

- 英文：IntentStore
- 定义：Intent 的内存集合与持久化入口。
- 行为：加载、保存、按名字查找、列出全部 Intent。
- 边界：不执行 Intent，不解析 `/it`。

### IntentCaller

- 英文：IntentCaller
- 定义：执行一次 Intent 的调度器。
- 行为：Native 分支走 executor；Chain 分支递归 call；不继承 NativeExecutor。
- 边界：只负责 call Intent，不负责解析输入、不负责模型协议。

### NativeExecutor

- 英文：NativeExecutor
- 定义：原生功能执行接口。
- 行为：`execute(arguments, context)` 返回 `ExecuteResult`。
- 边界：不解析 `/it`，不解析 Intent 名称，不负责参数 schema。

### NativeRegistry

- 英文：NativeRegistry
- 定义：NativeExecutor 的注册表。
- 键：完整 executor ID，例如 `builtin.read_file`。
- 边界：只按完整 ID 查找；不做去前缀回退。
- 扩展：通过 `VirtualUlinCoreExecutorHost` 注册/注销自定义 executor。

### UlinCoreExecutorHost

- 英文：UlinCoreExecutorHost
- 定义：ULinCore 暴露给扩展的执行器注册宿主。
- 接口：`VirtualUlinCoreExecutorHost`。
- 宿主实现：`UlinCoreMasterAgent`。
- 查询索引：`DshHostIndex::kUlinCoreExecutorHost`。
- 方法：`RegisterExecutor`、`UnregisterExecutor`、`HasExecutor`。
- 所有权：注册后宿主接管 executor；扩展卸载前必须注销。
- 边界：`builtin.*` 不允许扩展覆盖；ID 必须唯一且为完整执行器 ID。

### ExecutorContext

- 英文：ExecutorContext
- 定义：原生执行器运行时环境。
- 字段：`workspaceRoot`、`sessionId`、`turnId`、`allowWrites`、`allowShell`。
- 边界：不是 Intent 参数，用户不能通过 `/it` 参数修改。

---

## 2. 调用与执行

### call

- 中文：调用
- 定义：调用一个 Intent。
- 入口：`IntentCaller::call`。
- 结果：`IntentResult`。
- 不要与 execute 混用。

### execute

- 中文：执行
- 定义：执行 NativeExecutor 的原生功能。
- 入口：`NativeExecutor::execute`。
- 结果：`ExecuteResult`。
- 不要与 call 混用。

### 参数

- 英文：arguments
- 定义：一次调用实际传入的命名值，类型为 `QJsonObject`。
- 边界：arguments 是运行时数据；parameters 是声明。

### 参数声明

- 英文：parameters
- 定义：Intent 声明自己接受的参数名、类型、默认值。
- 边界：parameters 是 schema；executor 仍按 key 自己读取 arguments。

### 参数绑定

- 中文：binding
- 定义：按 Intent.parameters 填充显式声明的默认值，并检查必填参数。
- 边界：不做字段重命名；类型严格性下沉到 executor；生成型参数不保留自动推断的默认值。

### `$ref`

- 定义：从本次 Intent 调用的值池中取值。
- 示例：`{ "$ref": "inputs.path" }`。
- 命名空间：`inputs`、`constants`、`variables`、`steps`。
- 步骤返回值示例：`{ "$ref": "steps.read.data.text" }`。
- 边界：只在 `chain.steps[].arguments`、`when` 和 `prompt` / `skill` 模板中解析；不再支持 `$param`。

### 模板

- 定义：`prompt` / `skill` 的结构化模板。
- 形式：字符串，或数组（元素为字符串或 `$ref`）。
- 示例：

```json
[
  "读取 ",
  { "$ref": "inputs.path" },
  " 并总结"
]
```

- 边界：不支持 `[name]` / `{{name}}` 插值；不再为字符串插值保留第二套语法。

---

## 3. 输入与类型

### `/it`

- 定义：ULinCore 的用户输入语法入口。
- 形式：`/it <name> {arguments} -> {metadata} <tail>`。
- 边界：`/it` 由 ULinCore 解析，不由 QmlBridge 或 DSH 命令层解析。

### UlinCoreInvocation

- 定义：`/it` 二次解析后的调用描述。
- 组成：`kind`、`mode`、`intentName`、`arguments`、`tags`、`definition`、`prompt/skill override`。
- 边界：Invocation 是解析结果，不是 Intent 本身。

### IntentMode

- 定义：一次调用的语义类型。
- 取值：

```text
Definition   定义型
Generation   生成型
Execution    执行型
```

- 判定：

```text
有 Intent 元数据              -> Definition
无 Intent + 无同名 Intent     -> Generation
无 Intent + 有同名 Intent     -> Execution
```

- 边界：普通文本是 Prompt，不进入 IntentMode 判定。

### 定义型

- 英文：Definition
- 定义：本次调用携带完整 `Intent` 元数据。
- 默认：定义并执行；`defineOnly` 只定义。
- 边界：定义型不允许顶层 `prompt` / `skill` 覆盖。

### 生成型

- 英文：Generation
- 定义：无 `Intent` 元数据、无同名 Intent，由元数据 + Agent 行为链生成 Intent。
- 来源：`prompt`、`skill`、Agent 的 IntentCall 行为链、可选的 `generationMode=agentDependent`。
- 边界：生成完成前不能作为执行型使用。

### 执行型

- 英文：Execution
- 定义：无 `Intent` 元数据，但同名 Intent 已存在。
- 行为：调用已有 Intent；可用 `asPrompt` / `asSkill` / `withSkill`。
- 边界：不能同时定义新 Intent。
- 判定注意：`无 Intent 元数据`只是必要条件，不充分。  
  还必须满足“同名 Intent 已存在”；否则是生成型。  
  普通文本也没有 Intent 元数据，但它是 Prompt，不是执行型。
- 与定义型的区别：定义型携带 `Intent` 元数据，默认可以 `defineAndRun`；  
  即使它执行了 Intent，本次调用的语义类型仍是定义型。

---

## 4. 元数据与标签

### metadata

- 中文：元数据
- 定义：调用期附加信息，不属于 Intent 持久化字段。
- 键：`prompt`、`skill`、`Intent`、`tags`、`generationMode`。
- 边界：metadata 不写进 `intents.json`，除非它被用于定义/生成 Intent。

### tags

- 中文：标签
- 定义：调用期布尔状态数组。
- 边界：tags 只写偏离默认的状态；不是 Intent 字段。

### asPrompt

- 定义：执行型标签；只使用 Intent 内置 `prompt`。
- 禁止：外部 `prompt`；单独使用时禁止外部 `skill`。
- 例外：与 `withSkill` 组合时允许外部 `skill` 覆盖。

### asSkill

- 定义：执行型标签；必须使用外部 `prompt`。
- skill：外部 `skill` 优先，否则使用 `Intent.skill`。
- 禁止：回退到 `Intent.prompt`。

### withSkill

- 定义：执行型标签；使用 Intent 内置 `prompt` + `skill`。
- 允许：外部 `skill` 覆盖内置 `skill`。
- 禁止：外部 `prompt`。
- 约束：Native/Chain Intent 使用时必须叠加 `asPrompt`；Prompt-only 可省略。

### genSkill

- 定义：生成型标签；要求 Agent 生成 `skill`。
- 必需：`prompt` + `generationMode=agentDependent`。
- 禁止：外部 `skill`。
- 保存：只有叠加 `generateOnly` 时才必须 `save`。
- 边界：属于生成型，不能与执行型标签混用。
- 命名：后续同类标签使用 `genChain` / `genPrompt`。

### generationMode

- 定义：生成方式元数据，不是标签。
- 取值：`seed`（默认）/ `agentDependent`。
- `seed`：执行 seed，按行为链生成。
- `agentDependent`：Agent 制定完整 Intent，不捕获 seed steps。
- 必需：`agentDependent` 需要 `prompt`。
- 叠加：`agentDependent + generateOnly` 只生成，不执行。
- 边界：不是“执行后泛化”；它不先执行 seed。

### generationFidelity

- 定义：生成严谨度元数据，不是标签。
- 取值：
  - `snapshot`：快照链，复用性最低。
  - `ruleDependent`：规则依赖，池 + 符号引用 + 约束。
  - `agentDependent`：Agent 依赖，Agent 作者化完整 Intent。
- 选择：seed 默认生成 `ruleDependent`；`generationFidelity=snapshot` 请求 `snapshot`；`generationMode=agentDependent` 生成 `agentDependent`。
- 边界：只描述生成结果，不决定是否执行。

### generateOnly

- 定义：生成型标签；只生成 Intent，不执行 seed。
- 必需：`prompt` + `save`。
- 边界：可以与 `generationMode=agentDependent` 共存。

### save

- 定义：持久化控制标签。
- 规则：

```text
定义并执行             可选
默认生成               可选
generationMode=agentDependent 可选
defineOnly             必需
generateOnly           必需
执行已有 Intent        禁止
```

- 边界：`save` 不决定 IntentMode，也不决定是否执行；只决定是否落盘。

### defineOnly

- 定义：定义型标签；只定义，不执行。
- 必需：`Intent` + `save`。
- 边界：不能与执行型/生成型标签混用。

---

## 5. 模型与协议

### wire name

- 中文：线上名称
- 定义：发给模型的合法 function name。
- 规则：合法名称原样保留；包含 `.` 等非法字符时编码为 `intent_<base64url>`。
- 边界：wire name 只存在于模型边界，Kernel 内部仍使用原 Intent 名。

### `__ulincore_meta`

- 定义：模型工具 arguments 中的 ULin 保留键。
- 作用：承载 `tags`、`Intent` 等 metadata。
- 边界：只在模型协议中出现，Kernel 内部使用 `IntentCall.metadata`。

### Model

- 中文：模型
- 定义：实际生成文本/工具调用的 LLM。
- 边界：Model 不是 Agent；Agent 是包含模型、工具循环和状态机的执行体。

### Agent

- 中文：代理
- 定义：能调用 Intent、使用工具、维护回合的智能执行体。
- 边界：Agent 只能调用定义型/执行型；不能调用生成型。

### Turn

- 中文：回合
- 定义：一次用户输入到结束的完整执行周期。
- 边界：一轮可以包含多次 IntentCall。

### Session

- 中文：会话
- 定义：连续多轮对话及其事件账本。
- 边界：Session 不等于单次 Turn。

### Journal

- 中文：会话日志
- 定义：追加式事件记录。
- 边界：Journal 不是模型上下文，也不是 IntentStore。

---

## 6. 模块与传输

### ULinCoreKernel

- 定义：ULinCore 内核；负责解析后的分派、模型循环、Intent 执行、回合状态。
- 边界：不处理 QML，不处理 DSH 命令，不直接面向 UI。

### ULinCoreMasterAgent

- 定义：ULinCore 作为 Master Agent 的 DSH 协议适配层。
- 职责：接收 `session/prompt`、调用 Kernel、把内核事件翻成 session 事件。
- 边界：不是内核本身。

### DSH

- 定义：宿主使用的本地 RPC/会话服务。
- 边界：ULinCore 模式下属传输网关；不是当前 Agent。

### QmlBridge

- 定义：QML 到 C++ 的接线层。
- 边界：不解析 `/it`，不判断 DSH 命令，不发 RPC。

### ChatController

- 定义：前端会话控制器；维护消息模型、附件、事件、错误、raw 发送。
- 边界：不解析 DSH 命令，不解析 `/it`。

### DshApiClient

- 定义：前端到本地 DSH 服务的 JSON-RPC/mux 客户端。
- 边界：只做传输，不做语义判断。

### DshPromptClient

- 定义：DSH 专属输入客户端；命令走 `commands/execute`，普通文本走 `session/prompt`。
- 边界：不处理 `/it`；ULinCore 不使用它接管输入。

### Takeover

- 中文：接管
- 定义：把 `agent.prompt` 连接的接收者从默认 `sendRawPrompt` 切换为 DSH 客户端。
- 边界：只切换接收者，不改变输入语法。

---

## 7. 禁止/废弃术语

### ToolCall

- 状态：废弃。
- 原因：核心只有 IntentCall；ToolCall 是旧模型/旧架构词汇。
- 替代：IntentCall。

### ToolResult

- 状态：废弃。
- 原因：核心只有 IntentResult / ExecuteResult。
- 替代：IntentResult（call 结果）或 ExecuteResult（native 结果）。

### Recipe

- 状态：不推荐。
- 原因：容易被理解成独立于 Intent 的第二种能力。
- 替代：Chain Intent / `chain.steps`。

### 命令

- 状态：仅用于 DSH 的 `/command`。
- 边界：ULinCore 的 `/it` 不是 DSH 命令；不要混称。

---

## 8. 标签兼容矩阵

图例：

```text
✓定    定义型
✓生    生成型
✓执    执行型
✓生/执 可作为生成型或执行型
△无    可解析但不构成完整类型
✗      拒绝
—      自身/不适用
↔      与上三角对称
必      该元数据/标签是此组合的必需项
GM      generationMode=agentDependent
```

| 行 \ 列 | prompt | skill | Intent | asPrompt | asSkill | withSkill | save | defineOnly | generateOnly | generationMode | genSkill |
|---|---|---|---|---|---|---|---|---|---|---|---|
| **prompt** | — | ✓ 生/执<br>生需 save | ✗ 定义禁 prompt | ✗ 禁外置 | ✓ 执<br>prompt 必 | ✗ 禁外置<br>仅 prompt-only 可省略 asPrompt | ✓ 生<br>save 必 | ✗ 需 Intent | ✓ 生<br>prompt 必 / save 必 | ✓ 生<br>save 可 | ✓ 生<br>GM 必 |
| **skill** | ↔ | — | ✗ 定义禁 skill | ✗ 单用禁<br>+withSkill 可 | ✓ 执<br>skill 可 | ✓ 执<br>skill 可 | △ 无<br>需 prompt | ✗ 需 Intent | ✓ 生<br>需 prompt/save 必 | ✓ 生<br>需 prompt | ✗ 禁 skill |
| **Intent** | ↔ | ↔ | — | ✗ 定义 + 执行冲突 | ✗ 定义 + 执行冲突 | ✗ 定义 + 执行冲突 | ✓ 定<br>save 可 | ✓ 定<br>save 必 | ✗ 定义 + 生成冲突 | ✗ 定义 + 生成冲突 | ✗ 定义 + 生成冲突 |
| **asPrompt** | ↔ | ↔ | ↔ | — | ✗ 与 asSkill 冲突 | ✓ 执<br>skill 可覆盖 | ✗ save 冲突 | ✗ defineOnly 冲突 | ✗ 生成 + 执行冲突 | ✗ 生成 + 执行冲突 | ✗ 生成 + 执行冲突 |
| **asSkill** | ↔ | ↔ | ↔ | ↔ | — | ✗ 与 withSkill 冲突 | ✗ save 冲突 | ✗ defineOnly 冲突 | ✗ 生成 + 执行冲突 | ✗ 生成 + 执行冲突 | ✗ 生成 + 执行冲突 |
| **withSkill** | ↔ | ↔ | ↔ | ↔ | ↔ | — | ✗ save 冲突 | ✗ defineOnly 冲突 | ✗ 生成 + 执行冲突 | ✗ 生成 + 执行冲突 | ✗ 生成 + 执行冲突 |
| **save** | ↔ | ↔ | ↔ | ↔ | ↔ | ↔ | — | ✓ 定<br>save 必 | ✓ 生<br>save 必 | ✓ 生<br>save 可 | ✓ 生<br>GM 必 |
| **defineOnly** | ↔ | ↔ | ↔ | ↔ | ↔ | ↔ | ↔ | — | ✗ 定义 + 生成冲突 | ✗ 定义 + 生成冲突 | ✗ 定义 + 生成冲突 |
| **generateOnly** | ↔ | ↔ | ↔ | ↔ | ↔ | ↔ | ↔ | ↔ | — | ✓ 生<br>save 必 | ✓ 生<br>save 必 / GM 必 |
| **generationMode=agentDependent** | ↔ | ↔ | ↔ | ↔ | ↔ | ↔ | ↔ | ↔ | ↔ | — | ✓ 生<br>prompt 必 |
| **genSkill** | ↔ | ↔ | ↔ | ↔ | ↔ | ↔ | ↔ | ↔ | ↔ | ↔ | — |

矩阵说明：

```text
prompt + skill
  已存在 Intent + asSkill -> 执行型
  无 Intent + save        -> 生成型
  不再作为定义型；定义必须有 Intent 元数据

Intent + prompt / skill
  拒绝；定义内容只能写在 Intent.prompt / Intent.skill 内

asPrompt
  只用内置 prompt；单独使用禁止外部 skill
  asPrompt + withSkill 例外：允许外部 skill 覆盖

asSkill
  必须外部 prompt；skill 外部优先，否则内置

withSkill
  内置 prompt + 内置/外部 skill
  Native/Chain 必须叠加 asPrompt；Prompt-only 可省略

save
  只控制落盘：
    defineOnly    必须
    generateOnly  必须
    generationMode=agentDependent  可选
    其他生成      可选
    执行          禁止

generationMode=agentDependent
  生成后执行；叠加 generateOnly 才只生成
  save 与执行无关

generateOnly
  只生成，不执行；必须 save

genSkill
  必须 prompt + generationMode=agentDependent
  禁止外部 skill；由 Agent 生成
  只有叠加 generateOnly 时才必须 save
```

