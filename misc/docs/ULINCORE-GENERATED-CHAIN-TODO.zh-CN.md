# ULinCore 生成型链式 Intent 改造 TODO

> 性质：独立设计分支的待办文档，不是规范。
> 关系：本文件独立于 `misc/docs/ULINCORE-TODO.zh-CN.md`；那份继续记录主线待办，不混入本分支设计。
> 规范唯一来源：`misc/docs/Dictionary/ULINCORE-DICTIONARY.zh-CN.md`
> 模板：`misc/docs/Template/intent.json5`
>
> 基线：`main @ 7499031`，`Alpha-0.1.4a @ 62f96bd`。
> 当前状态：C1–C7 核心完成；C8–C9 部分完成；仍有端到端验收与 C8/C9 细节待收尾。
> 最后更新：2026-11-25
>
> 术语：下文 `agentDependent` 指 `generationMode=agentDependent`（生成方式元数据值，不是 tag）。

---

## 1. 目标

把生成型 Intent 从“一次模型行为的快照”升级为“可复用的工作链”：

- 模型收到结构化 JSON，而不是拼接文本；
- 每次 Intent 调用有一个值池，保存输入、步骤返回、常量和变量；
- step 不只是 `{intent, arguments}`，而是带 `id` 和约束的调用节点；
- 参数和约束引用池中的标识符，而不是散落裸文本；
- `generationMode=agentDependent` 是作者化模式：Agent 直接写完整 Intent，不捕获 steps；
- 用 `generationFidelity` 区分生成严谨度：快照 / 规则依赖 / Agent 依赖；
- UI 使用人类可读文本，模型使用结构化数据。

---

## 2. 已确定的设计结论

| 主题 | 结论 | 状态 |
|---|---|---|
| 模型结果 | 模型收到结构化 JSON；禁止把 steps 拼成自然语言 | 已定 |
| JSON 类型 | 上层不搞强类型；按 JSON 文本/结构处理；类型严格性下沉到 executor | 已定 |
| 生成参数 | 自动推断的参数不保留 default；调用方必须写齐 | 已定 |
| 值池 | 每次 Intent 调用一个作用域：inputs、steps、constants、variables | 已定 |
| 步骤 | `{ id, intent, arguments, constraints }`；约束默认无 | 已定 |
| 结构 | `chain` 是 Intent 的一个字段，内含 `constants` / `variables` / `steps`；替换原顶层 `steps` 数组 | 已定 |
| 参数符号化 | step 参数/约束标识符只从池引用；常量/变量显式声明 | 已定 |
| 模板语法 | 禁止 `[name]` / `{{name}}`；prompt/skill 只使用 `$ref` 的结构化模板 | 已定方向 |
| generationMode=agentDependent | 作者化模式；不捕获 steps；Agent 自己决定写 prompt / prompt+skill / chain | 已定 |
| 严谨度 | 低=snapshot；中=ruleDependent；高=agentDependent | 已定 |
| Chain 输出 | 子链只返回最终步骤的结构化结果；中间步骤不外泄 | 已定 |
| 约束语义 | 只保留前置 `when` + `because`，不设 `expect`；`when` 是否可执行待定 | 部分待定 |
| 元数据名 | `generationFidelity`，取值 `snapshot` / `ruleDependent` / `agentDependent` | 已定 |
| 分类解释 | 常量 reason / agentDependent 模式下的分类解释默认关闭，加 tag 才强制 | 待设计 |

补充边界：

- skill 不能单独执行；skill-only 可以作为草稿/生成物，但执行必须配 prompt 或 chain。
- Agent 不能发明 executor；`chain.steps` 只能引用已存在的 Intent 名，Native 必须使用已注册的完整 executor ID。
- `save` 只控制落盘；`generateOnly` 只控制是否执行；两者都不决定严谨度等级。
- 模型最终看到的是 JSON 文本；关键不是 C++ 容器类型，而是这段文本必须是结构化 JSON。

---

## 3. 待办总览

| ID | 优先级 | 状态 | 任务 | 主要文件 |
|---|---|---|---|---|
| C1 | P0 | 已完成（核心） | 默认生成保留 parameters（无默认值），并把裸实参改为池引用 | `UlinCoreKernel.*`、`UlinCoreBinding.*` |
| C2 | P0 | 已完成（核心） | 模型结果协议结构化：禁止拼接文本 | `UlinCoreTypes.*`、`UlinCoreKernel.cpp`、`UlinCoreOpenAiModel.cpp` |
| C3 | P0 | 已完成（核心） | 值池/作用域：inputs、steps、constants、variables | `UlinCoreIntent.*`、`UlinCoreBinding.*`、`UlinCoreIntentCaller.cpp` |
| C4 | P0 | 已完成（核心） | 步骤契约：id + intent + arguments + constraints | `UlinCoreIntent.*`、`UlinCoreIntentCaller.cpp` |
| C5 | P0 | 已完成（核心） | `generationMode=agentDependent` 作者化：Agent 直接写完整 Intent，不捕获 steps | `UlinCoreKernel.cpp`、`UlinCoreModelProtocol.*` |
| C6 | P1 | 已完成（核心） | 子链只导出最终返回值，中间 steps 不外泄 | `UlinCoreIntentCaller.cpp`、`UlinCoreIntent.*` |
| C7 | P1 | 已完成（核心） | 生成严谨度元数据：快照/规则依赖/Agent 依赖 | `UlinCoreIntent.*`、`UlinCoreKernel.cpp` |
| C8 | P1 | 部分完成 | 结构化截断、错误 envelope、历史重放一致 | `UlinCoreKernel.cpp`、`UlinCoreTypes.*`、`UlinCoreOpenAiModel.cpp` |
| C9 | P2 | 部分完成 | 常量/变量分类校验，变量未解析时请求协助 | `UlinCoreKernel.cpp`、`UlinCoreBinding.*` |

### 3.1 已完成（代码 + 构建 + 核心测试）

- C1：生成参数无默认值；裸实参转 `inputs.*` / `constants.*`
- C2：模型 tool result 使用 `{ok,data,error}` JSON envelope
- C3：值池 `inputs` / `steps` / `constants` / `variables`
- C4：step 的 `id` / `arguments` / `when` / `because`
- C5：`generationMode=agentDependent` 完整 Intent 作者化，不捕获 steps
- C6：子链只返回最后一个 step 的结构化结果
- C7：三档严谨度已落地；seed + `generationFidelity=snapshot` 生成裸步骤快照
- C8：递归结构化截断（字符串/数组/对象）
- C9：引用合法性、未使用常量/变量、命名冲突校验
- 文档：模板、字典、本 TODO 已同步

### 3.2 仍然待做

- C7：`snapshot` 的端到端验收未跑；`generationMode=agentDependent` 作者化的试运行验收未做
- C8：错误 envelope 的 `code` / `details`、UI `display`、按结果类型的独立上限
- C9：常量 `reason`、agentDependent 模式下的分类解释、复用试跑
- C9 的 `constantReason` / `explainConstVar` 目前只是设计方向，tag 名称和常量 reason 结构未定
- V2–V13 的真实模型/UI 端到端验收未完成
- `generationMode=agentDependent` 作者化质量未用真实模型评估

> 复选框是完整验收清单，不代表实现状态；实现状态以第 3 节总览为准。

---

## 4. 详细任务

### C1（P0）默认生成保留 parameters 但不保留默认值，并把裸实参改为池引用

**问题**

`runGeneration()` 推断了参数：

```cpp
generated.parameters = inferParameters(invocation.args);
```

但只把 `name` / `prompt` / `skill` 放进了 `m_generation*` 状态；`finishPendingGeneration()` 重新构造 Intent 时没有设置 `parameters`：

```cpp
Intent generated;
generated.name = name;
generated.description = ...;
generated.prompt = prompt;
generated.skill = skill;
```

同时 steps 直接保存模型调用时的具体实参：

```cpp
step.arguments = call.arguments;
```

**影响**

- 默认生成的 Intent 没有参数 schema；
- 后续调用无法要求调用方写齐参数，也无法可靠覆盖种子值；
- steps 固定为种子回合的值，例如始终读 `A`，即使调用方传 `B`；
- 与 `generationMode=agentDependent` / `generateOnly` / `genSkill` 路径不一致，这些路径都保留了 `parameters`。

**要求**

- [ ] 在 `UlinCoreKernel` 保存 generation 参数。
- [ ] `finishPendingGeneration()` 恢复 `parameters`。
- [ ] 自动推断的生成参数一律不写 `default`；调用方必须写齐。
- [ ] 不要直接使用 `inferParameters()` 的“默认值 = 本次值”；新增 required 参数推断，或在收尾时清空 `defaultValue`。
- [ ] 缺失必填参数时报错，不能用种子值回填。
- [ ] 在 `UlinCoreBinding` 增加“实参 -> 池引用”辅助逻辑。
- [ ] 与参数值匹配的实参转成 `{"$ref":"inputs.name"}`；新分支不再支持 `$param`。
- [ ] 无法匹配的固定值显式声明为 `constants`，不要继续散落为裸文本。
- [ ] 处理嵌套 object/array、重复值、参数缺失、参数值为 object 的情况。
- [ ] 确保 `generateOnly` / `generationMode=agentDependent` / `genSkill` 不回归；这些路径的自动推断默认值也建议清空。
- [ ] Agent 作者化时显式写出的 default 是否允许，单独确认。

**验收**

- [ ] 生成后 `intents.json` 中 `parameters` 非空，且没有自动推断的 `default`。
- [ ] 生成步骤中 `path` 为池引用，而不是裸 `A`。
- [ ] 用 `{path:"A"}` 生成，再用 `{path:"B"}` 调用，实际读取 B。
- [ ] 调用时缺少 `path` 会报错，而不是回退到 A。
- [ ] 默认生成、`generateOnly`、`generationMode=agentDependent`、`genSkill` 四条路径都有结果。

---

### C2（P0）模型结果协议结构化

**问题**

当前 Kernel 给模型的 tool message 只送 `content`；Chain 又把多个 step 的 `content` 拼成一段文本，`data` 丢失。模型拿不到原始结构，只能读拼接文本。

**要求**

- [ ] 对模型的 Intent 结果统一使用 JSON envelope，例如：
  ```json
  {
    "ok": true,
    "data": { "...": "..." },
    "error": null
  }
  ```
- [ ] `data` 是主载荷；`display` / `content` 是给用户看的文本，不喂给模型。
- [ ] Chain 不再 `join(content)`，而是只把**最后一步**的结构化结果作为 `data` 返回。
- [ ] 中间步骤结果只进入链内部池/调试日志，不作为模型上下文。
- [ ] 子链任一步失败，整条链失败；父链不会收到“部分成功”的拼接结果。
- [ ] tool message 的 `content` 是上述 envelope 的 compact JSON 字符串；模型看到的是 JSON 文本，不是人类拼接文本。
- [ ] 会话历史保存同一份 envelope；不能 live 发 JSON、history 存另一段摘要。
- [ ] 错误也结构化：`{ ok:false, error:{ code, message, details } }`。
- [ ] 不要求把 C++ 的 `data` 改成 `QJsonValue`；如果现有 `QJsonObject` 不方便放数组/标量，用 envelope 字段承载任意 JSON。
- [ ] 文本型结果也包成 JSON，例如 `{"ok":true,"data":"file content..."}`。

**验收**

- [ ] 一个调用两个工具的 Chain，模型收到最后一步的结构化结果，而不是两个 step 的拼接文本。
- [ ] 中间步骤的 `data` 可在内部池/日志中查看，但不进入模型上下文。
- [ ] 模型不再收到 `result1\nresult2` 这种拼接文本。
- [ ] 模型历史重放时看到的结构与首次调用一致。
- [ ] UI 仍显示人类可读文本。

---

### C3（P0）值池/作用域

**目标**

每次 `IntentCall` 创建一个作用域，存放：

- `inputs`：初始输入参数
- `steps`：前序步骤的完整结果
- `constants`：该 Intent 在任何复用场景下都不变的常量
- `variables`：不能符号化计算、必须由人或 Agent 推断的量

**要求**

- [ ] 池的生命周期是单次 Intent 调用；不搞全局可变字典。
- [ ] 每个 step 有稳定 `id`，结果写入 `steps.<id>`。
- [ ] 步骤结果保存完整结构：`ok` / `data` / `error` / `display`，不能只存 `content`。
- [ ] 引用统一用 `$ref`，例如：
  - `{"$ref":"inputs.path"}`
  - `{"$ref":"constants.suffix"}`
  - `{"$ref":"variables.topic"}`
  - `{"$ref":"steps.read.data.text"}`
- [ ] 不再识别 `$param`；旧数据必须迁移成 `{"$ref":"inputs.<name>"}`。
- [ ] prompt/skill 不再使用 `[name]` / `{{name}}`；动态片段使用同一 `$ref` 语法。
- [ ] prompt/skill 需要支持结构化模板（字符串或 parts 数组），否则 `$ref` 无法放进字符串。
- [ ] 嵌套 Chain 使用子作用域；父级不能直接看到子链内部池，只能拿到子链最终返回值。
- [ ] 静态校验：引用必须存在、只能引用前序步骤、step id 唯一、无循环引用。
- [ ] 不要求强类型；池里就是 JSON 值/片段，executor 自己转换。
- [ ] 变量未解析时明确报错或请求协助，不能静默使用种子值。

**验收**

- [ ] 后续步骤能引用前一步 `data` 中的字段。
- [ ] 缺失引用、前向引用、重复 step id 在生成/定义阶段被拒绝。
- [ ] 嵌套 Chain 的父级只能拿到子链最终返回值，不能访问子链内部 steps。
- [ ] 变量缺失时返回可读的待解析变量列表。

---

### C4（P0）步骤契约：intent + arguments + constraints

> 这里的 step 指 `Intent.chain.steps` 的元素，不是旧的 Intent 顶层 `steps`。

**目标**

step 从“裸调用记录”升级为“带契约的调用节点”。建议 shape：

```json5
{
  id: "read",
  intent: "read_file",
  arguments: {
    path: { "$ref": "inputs.path" }
  },
  constraints: {
    when: [],
    because: "先读取文件，确认内容后再总结"
  }
}
```

**要求**

- [ ] `constraints` 默认无；旧 step 仍可加载。
- [ ] `because` 保存模型认为“为什么做这一步”的理由，只作审计，不参与执行。
- [ ] `when` 是前置条件，建议结构化、可执行。
- [ ] 不设 `expect`。后一步的 `when` 可以承担上一步的后置检查；最后一步若需要最终校验，增加一个终止校验步骤。
- [ ] 如果约束只是自然语言，必须明确它不能防止“一步错步步错”。
- [ ] 条件使用结构化谓词，不允许模型写任意表达式再 `eval`。
- [ ] MVP 条件建议只支持少量操作：`==`、`!=`、`contains`、`ok` 等。
- [ ] 条件失败默认 fail-fast；以后再加 `optional` 跳过。
- [ ] 严格模式下 step arguments 的数据值只能来自池；字面量只能出现在 `constants` 声明里。
- [ ] 工具名、操作符、类型名不属于池引用，不受此限制。
- [ ] 静态校验条件里的引用、操作符和操作数；模型自述的条件不可盲信。

**验收**

- [ ] step 能记录 `because`，并出现在生成结果/日志中。
- [ ] `when` 为 false 时链停止并给出结构化错误。
- [ ] 下一步的 `when` 能拦截上一步的异常结果。
- [ ] 非法条件/未知引用在定义阶段被拒绝。
- [ ] 旧 `{intent, arguments}` step 仍可执行。

---

### C5（P0）`generationMode=agentDependent` 作者化：不捕获 steps

**已定语义**

`generationMode=agentDependent` 是作者化模式，不是行为捕获模式。Agent 直接写整个 Intent：

- 可以写 prompt-only；
- 可以写 prompt + skill；
- 可以写 chain；
- 可以写 chain + prompt/skill；
- steps 由 Agent 自己写，不需要从 seed 执行中捕获。

**要求**

- [ ] `generationMode=agentDependent` 不设置 `m_generationPending`，不依赖 `finishPendingGeneration()` 捕获 steps。
- [ ] Agent 的作者化产物必须是一个完整 Intent 定义，包含它选择的 `prompt` / `skill` / `chain` / `parameters` 等字段。
- [x] 作者化产物走完整 Intent JSON 文本；解析后设置 `generationFidelity = agentDependent`。
- [ ] skill-only 可以作为草稿/生成物，但不能作为可执行 Intent；执行必须配 prompt 或 chain。
- [ ] `chain.steps` 只能引用已存在的 Intent 名；executor 只能使用已注册的完整 ID。
- [ ] 生成后先校验 schema、池引用、条件、step 顺序、Intent 名、executor ID，再执行。
- [ ] `generationMode=agentDependent + generateOnly` 只作者化，不执行。
- [ ] `generationMode=agentDependent` 的 `save` 仍可选；save 不决定是否执行。
- [ ] 最高级不等于免校验；Agent 产物必须过静态校验，最好做一次试运行。

**验收**

- [ ] `generationMode=agentDependent` 能生成一条带 steps 的链并执行，全程没有 seed 捕获。
- [ ] `generationMode=agentDependent` 能生成 prompt-only Intent 并执行。
- [ ] `generationMode=agentDependent` 能生成 prompt+skill Intent。
- [ ] 只生成 skill 的结果不能直接执行。
- [ ] 引用不存在的 Intent/executor 被拒绝。
- [ ] `generationMode=agentDependent + generateOnly` 只生成，不执行。

---

### C6（P1）子链只导出最终返回值

**结论**

子链直接返回最终步骤的结果。调用者要的就是这个最终值；中间步骤有问题，子链自己会中断。父链拿到正常返回值，就可以认为子链成功。

**要求**

- [ ] Chain 的 `IntentResult` 等于最后一个 step 的 `IntentResult`，不拼文本。
- [ ] 中间步骤结果只保留在子链内部池/调试日志，不暴露给父链、不进入模型上下文。
- [ ] 子链任一步失败，整条链失败；父链不继续，也不接收部分结果。
- [ ] 嵌套 Chain 同样只向父级返回最终结果。
- [ ] 如果最终结果需要整理/裁剪，在子链末尾增加一个显式的整理步骤，而不是导出中间 steps。
- [ ] 最终结果仍遵守 C2 的结构化 JSON envelope。
- [ ] 大结果使用结构化截断，不拼文本。

**验收**

- [ ] 父链拿到的是子链最后一步的结构化结果。
- [ ] 父链无法访问子链中间 steps。
- [ ] 子链中间步骤失败时，父链收到失败并停止。
- [ ] 两层嵌套 Chain 的最终结果仍是结构化 JSON。
- [ ] 模型收到的 Chain 结果是最终结果，不是中间结果拼接。

---

### C7（P1）生成严谨度元数据

**已定分级方向**

| 等级 | 形态 | 说明 |
|---|---|---|
| 低 | snapshot | 当前执行链：steps 保存裸参数，复用性最弱 |
| 中 | ruleDependent | 值池 + 符号引用 + 约束；变量仍需处理 |
| 高 | agentDependent | `generationMode=agentDependent` 作者化；Agent 决定 Intent 形态 |

**如何选择**

```text
seed + generationFidelity=snapshot -> snapshot
seed（默认）                       -> ruleDependent
generationMode=agentDependent      -> agentDependent
```

示例：

```text
/it demo.snapshot {path:"README.md"} -> {
  generationFidelity:"snapshot",
  prompt:["读取 ", {"$ref":"inputs.path"}, " 并总结"]
}
```

**要求**

- [x] 元数据名称 `generationFidelity`，取值 `snapshot` / `ruleDependent` / `agentDependent`。
- [x] `generationMode=agentDependent` 触发最高级；`save` / `generateOnly` 与等级正交。
- [x] 等级记录在 Intent 顶层 `generationFidelity`，随 Intent 持久化。
- [x] seed + `generationFidelity=snapshot` 保留步骤裸参数，不生成池引用/常量。
- [ ] 形态可由 `chain` / `prompt` / `skill` 推断，不需要单独的 `form` 字段。
- [ ] 最高级应包含校验/试运行，不能只凭“模型参与”自评。
- [ ] 低/中/高都不是强类型等级；上层仍按 JSON 处理。

**验收**

- [ ] 生成结果能标明等级。
- [ ] 默认生成是 ruleDependent；`generationFidelity=snapshot` 是 snapshot；`generationMode=agentDependent` 是 agentDependent。
- [ ] 等级不影响 `save` 和 `generateOnly` 的既有语义。
- [ ] 等级与 Intent 实际结构一致，不能标 high 但 steps 仍是裸参数。
- [ ] snapshot 步骤是裸参数，ruleDependent 步骤是 `$ref`。

---

### C8（P1）结构化截断、错误与历史

**要求**

- [ ] 删除“把 content 截成 N 字符再拼字符串”的模型侧做法。
- [ ] 截断在具体字段上结构化表达：
  ```json
  {
    "items": [ ... ],
    "truncated": true,
    "originalCount": 1200,
    "returnedCount": 50
  }
  ```
- [ ] 错误统一为结构化 `error`，包含 `code` / `message` / `details`。
- [ ] 模型历史和 live 结果使用同一 envelope。
- [ ] UI 使用 `display`，需要原始数据时再读 `data`。
- [ ] 明确每类结果的体积上限和截断策略。

**验收**

- [ ] 大结果截断后模型能看到 `truncated` / `originalCount`。
- [ ] 错误不是裸字符串，而是结构化对象。
- [ ] 历史重放与首次调用结构一致。
- [ ] UI 不因 JSON envelope 变成显示原始 JSON（除非用户主动查看）。

---

### C9（P2）常量/变量分类校验

**风险**

模型可能把本该是变量的值写成常量，导致“看起来可复用，实际把种子值写死”；也可能把常量写成变量，导致每次复用都多余地请求推断。

**默认规则（已实现）**

- [x] 常量必须显式声明。
- [x] 变量必须显式声明，不能有“种子默认值”冒充变量。
- [x] 变量未解析时明确失败，不静默回退。
- [x] lint：未使用常量、未使用变量、命名冲突、未知引用。
- [x] 常量/变量/step 命名冲突可被校验发现。
- [ ] 与 inputs 实际值相同的常量分类错误仍需在生成/复用试跑中验证。

**可选标签（待设计/实现）**

默认不要求记录理由，也不要求 agentDependent 模式解释分类。加标签才强制：

- `constantReason`（暂名）：每个常量必须记录用途/理由。
- `explainConstVar`（暂名）：`generationMode=agentDependent` 作者化时必须解释常量/变量分类。

待定：

- [ ] tag 最终名称与组合规则。
- [ ] 常量 `reason` 的承载结构：`constants` 值对象、独立 `constantReasons`，还是其他形式。
- [ ] tag 未开启时，`reason` / 分类说明是否允许存在但不校验。
- [ ] 可选：用另一组输入做一次复用试跑，验证没有把种子值写死。

**验收**

- [ ] `path` 被写成常量而不是 `inputs.path` 时能被 lint 发现。
- [ ] 变量缺失时不会用种子值偷偷执行。
- [ ] 未使用/未解析的常量/变量有明确诊断。
- [ ] 加 `constantReason` 后，缺 reason 的常量被拒绝。
- [ ] 加 `explainConstVar` 后，`generationMode=agentDependent` 缺少分类解释被拒绝。
- [ ] 不加 tag 时，两者都不强制。

---

## 5. 执行语义草案

```text
创建本次 Intent 调用的 scope
  -> 绑定 inputs
  -> 装载 constants
  -> 检查 variables；未解析则请求人或 Agent，或明确失败
  -> 按顺序执行 steps
       -> 从池解析 arguments
       -> 检查 when
       -> call Intent
       -> 将完整结果写入 steps.<id>
       -> 若 !ok 立即失败，记录 step id、条件、实际值
  -> 返回最后一个 step 的结构化结果
```

默认策略：

- `when` 失败：fail-fast，返回结构化错误。
- Intent 返回 `!ok`：fail-fast。
- 后一步的 `when` 承担上一步的后置检查；最后一步若需最终校验，增加终止校验步骤。
- 变量未解析：不执行，返回待解析列表。
- 截断：保留结构 + 截断元数据。

---

## 6. Schema 草案（暂定）

### 6.1 新字段 `chain`：替换原 `steps` 数组

原来的 Intent 顶层是 `steps` 数组：

```json5
{
  name: "example.chain",
  steps: [
    { intent: "read_file", arguments: { path: "a.txt" } }
  ]
}
```

新结构里，`chain` 是 Intent 的一个字段，原来的顶层 `steps` 数组由它替换：

```json5
{
  name: "example.chain",
  chain: {
    constants: {},
    variables: [],
    steps: [
      { id: "read", intent: "read_file", arguments: {} }
    ]
  }
}
```

要点：

- `chain` 不是 Intent 本身，而是 Intent 的一个字段。
- `chain.steps` 才是步骤序列；不要再和原来的顶层 `steps` 混用。
- 字段名暂定 `chain`；也可以叫 `workflow` 等，但语义不变。
- 这是破坏性 schema 变更，需要版本与迁移策略。

### 6.2 完整 Intent JSON（中文示例）

下面是一个完整的 **Chain Intent**，不是“链对象”本身。`chain` 只是其中一个字段。

```json5
{
  name: "文档摘要链",
  description: "读取指定文档，按主题生成摘要",
  parameters: [
    { name: "path", type: "string" },
    { name: "topic", type: "string" }
  ],
  prompt: "",
  skill: "",
  chain: {
    constants: {
      maxBytes: 65536
    },
    variables: [
      {
        name: "tone",
        type: "string",
        description: "摘要语气，由人或 Agent 在复用时推断"
      }
    ],
    steps: [
      {
        id: "read",
        intent: "read_file",
        arguments: {
          path: { "$ref": "inputs.path" },
          maxBytes: { "$ref": "constants.maxBytes" }
        },
        constraints: {
          when: [],
          because: "先读取用户指定的文件"
        }
      },
      {
        id: "summarize",
        intent: "summarize_text",
        arguments: {
          text: { "$ref": "steps.read.data.text" },
          topic: { "$ref": "inputs.topic" },
          tone: { "$ref": "variables.tone" }
        },
        constraints: {
          when: [
            {
              left: { "$ref": "steps.read.ok" },
              op: "==",
              right: true
            }
          ],
          because: "读取成功后，按主题和语气总结"
        }
      }
    ]
  },
  executor: "",
  generationFidelity: "ruleDependent"
}
```

说明：

- `parameters` 是调用方输入，示例中没有 `default`；调用时必须写齐。
- `chain.constants` 是固定值；`chain.variables` 是需要人或 Agent 推断的量。
- `chain.steps` 是步骤序列；`steps.read` 是池里的步骤结果。
- 这是 Chain Intent：`chain` 非空，`executor` 为空。
- Prompt-only Intent 不写 `chain`；Native Intent 写 `executor`、不写 `chain`。
- `generationFidelity` 位于 Intent 顶层，随 Intent 持久化。
- 运行时目前仍是严格 JSON；上面是 JSON5 可读示例，落盘前要转成严格 JSON。
- `intents.json` 是上述 Intent 对象组成的数组，不是单个对象。

**形态对照**

| 形态 | 必填/可选字段 |
|---|---|
| Prompt-only | `prompt` 非空；`chain` 省略；`executor` 为空 |
| Chain | `chain` 非空；`executor` 为空；`prompt` / `skill` 可选 |
| Native | `executor` 非空；`chain` 省略 |

### 6.3 迁移（不保留运行时兼容）

新分支按新 schema 执行，不保留旧占位符和旧顶层 `steps` 的运行时回退。

- [ ] 旧 `steps: [...]` 迁移到 `chain.steps: [...]`；未迁移的旧数据不保证可加载。
- [ ] 旧 `$param` 迁移成 `{"$ref":"inputs.<name>"}`；新分支不再识别 `$param`。
- [ ] 旧 `[name]` / `{{name}}` 迁移成 prompt/skill 的 `$ref` parts；新分支不再插值。
- [ ] 旧 steps 没有 `id` 时，迁移阶段补稳定 id。
- [ ] `chain` 缺失只表示 Prompt-only 或 Native 形态，不再表示“旧 Chain 格式”。
- [ ] `data` 不要求是 `QJsonValue`；如果现有 `QJsonObject` 不够用，用 envelope 的 `value` 字段承载任意 JSON。
- [ ] 条件的可执行语义、变量传递入口仍需确认。
- [ ] 子链只返回最后一个 step 的结果；中间步骤不外泄。

### 6.4 Prompt/Skill 模板：只认 `$ref`

不再使用 `[name]` 或 `{{name}}` 插值。`$ref` 是 JSON 值，不能直接塞进 JSON 字符串，所以 `prompt` / `skill` 需要结构化模板：

```json5
prompt: [
  "读取 ",
  { "$ref": "inputs.path" },
  " 并总结"
]
```

规则：

- `prompt` / `skill` 可以是字符串，也可以是数组；
- 数组元素只能是字符串或 `$ref` 对象；
- 不允许 `[name]`、`{{name}}`、`$param` 等其他占位语法；
- 字符串片段按顺序拼接，`$ref` 在渲染时取值；
- 语法糖以后再加，当前先保证只有一套引用语法。

旧 `/it` 示例：

```text
/it gen.read {path:"A"} -> {prompt:"读取 [path] 并总结"}
```

目标语法：

```text
/it gen.read {path:"A"} -> {prompt:["读取 ", {"$ref":"inputs.path"}, " 并总结"]}
```

注意：当前 `/it` Parser 只接受字符串 `prompt`；新分支需要扩展为结构化模板，未实现前不要使用数组形式。

---

## 7. 验证矩阵

| ID | 场景 | 期望 |
|---|---|---|
| V1 | Release x64 构建 | 0 error，必要 warning 可解释 |
| V2 | 生成型 A/B 参数 | parameters 无 default；steps 使用池引用；B 覆盖 A；缺参报错 |
| V3 | 模型工具结果 | 收到结构化 JSON envelope，不是拼接文本 |
| V4 | Chain 结构化返回 | `data` 是最后一步的结构化结果，不包含中间 steps 拼接 |
| V5 | 值池引用 | inputs / steps / constants / variables 可解析；非法引用被拒绝 |
| V6 | 步骤约束 | `when` 失败时 fail-fast，并给出具体步骤；下一步 `when` 可拦截上一步异常 |
| V7 | `generationMode=agentDependent` 作者化 | 能生成 chain / prompt / prompt+skill；不捕获 steps；skill-only 不能直接执行 |
| V8 | 嵌套 Chain 输出 | 父链只拿到子链最终返回值，不能访问中间 steps |
| V9 | 结构化截断 | 大结果带 `truncated` / `originalCount`，不拼字符串 |
| V10 | executor 类型转换 | 文本参数进入 executor 后按需强制转换，失败返回结构化错误 |
| V11 | 旧数据迁移 | 旧 `steps` / `$param` 迁移为 `chain.steps` / `$ref`；新分支不保留运行时兼容 |
| V12 | 禁止项搜索 | 无新的 `ToolCall` / `ToolResult` / `Role::Tool`；`QmlBridge` / `ChatController` 不解析 `/it` |
| V13 | Prompt/Skill 模板 | 只接受字符串 / `$ref` parts；`[name]`、`{{name}}`、`$param` 被拒绝 |

### 当前验证结果（2026-11-25）

- Release x64 构建通过，0 warning / 0 error。
- 独立核心测试通过：值池 `$ref`、`when` 失败、缺参失败、模板渲染、Intent/chain JSON roundtrip、模型 envelope。
- Parser 测试通过：`generationMode=agentDependent`、`genSkill`、`generationFidelity=snapshot`；旧 `agentEngaged` 作为未知 tag 被拒绝。
- 应用启动 smoke test 通过。
- C5/C7/C8/C9 核心已实现：agentDependent 作者化、generationFidelity、递归结构化截断、引用/常量/变量校验。
- 旧 `x64/Release/data/ulincore/intents.json` 已删除，避免旧 `steps` / `$param` 数据混入。
- 仍需真实模型/UI 端到端验证生成型 Intent 和 `/it` 模板。

---

## 8. 构建与运行

构建：

```powershell
"C:\Program Files\Microsoft Visual Studio\18\Community\MSBuild\Current\Bin\MSBuild.exe" "source\ULin Hub.vcxproj" /p:Configuration=Release /p:Platform=x64 /m
```

运行：

```powershell
x64\Release\ULin Hub.exe
```

改动后至少执行：

1. 上述构建命令；
2. 启动应用；
3. 跑 V2–V13；
4. 检查 `data/ulincore/intents.json`；
5. 检查模型 tool message 是否为 JSON envelope，而不是拼接文本。

---

## 9. 工作约束

- 本分支不并入 `ULINCORE-TODO.zh-CN.md`；两份待办保持独立。
- 不恢复 `ToolCall` / `ToolResult` / `Role::Tool`。
- 不把 `/it` 解析放进 `QmlBridge` 或 `ChatController`。
- 不把 DSH `/command` 与 ULinCore `/it` 混在一起。
- `chain.steps` 只引用 Intent 名，不直接引用 executor。
- `executor` 只接收绑定后的 `QJsonObject`，不解析 `/it`。
- 模型收到结构化 JSON；禁止把多个 step 拼成自然语言。
- 上层按 JSON 文本/结构处理，不搞强类型；类型严格性下沉到 executor。
- `generationMode=agentDependent` 是作者化模式，不捕获 steps；Agent 决定写 prompt / prompt+skill / chain。
- skill 不能单独执行；skill-only 只能作为草稿/生成物。
- 变量未解析时明确请求人或 Agent，不能静默使用种子值。
- 设计未确认前不动代码。

---

## 10. 仍需确认

- [ ] `chain` 字段名是否最终确定为 `chain`，还是改成 `workflow` 等。
- [ ] prompt/skill 模板是否保持字符串/数组，还是统一成 `{ parts: [...] }` 对象。
- [ ] 严格模式下是否完全禁止字面量，只允许 `constants`。
- [ ] `constantReason` / `explainConstVar` 的最终 tag 名称与组合规则。
- [ ] 常量 `reason` 放在 `constants` 值对象、独立 `constantReasons`，还是其他结构。
- [ ] C8 错误 envelope 的 `code` / `details`、UI `display`、分类型上限。
- [ ] V2–V13 真实模型/UI 端到端验收。

---

## 11. 变更记录

| 日期 | 变更 |
|---|---|
| 2026-11-24 | 新建独立分支 TODO；记录结构化结果、值池、步骤契约、agentDependent 作者化、Chain 输出、严谨度分级与验证矩阵 |
| 2026-11-24 | 按审查意见收紧：生成参数不保留默认值；去掉 `expect`，由下一步 `when` 承担后置检查；子链只导出最终返回值 |
| 2026-11-24 | 明确 `chain` 是 Intent 的字段并替换原顶层 `steps`；补充完整中文 Intent JSON、迁移说明与形态对照 |
| 2026-11-24 | 移除 `$param` 兼容别名；旧 `$param` / 顶层 `steps` 只做迁移，不保留运行时兼容 |
| 2026-11-24 | 移除 `[name]` / `{{name}}` 插值；prompt/skill 统一为 `$ref` 结构化模板，语法糖后置 |
| 2026-11-24 | 实现 C1–C4/C6 核心：Intent.chain、值池、`$ref`、when、无默认生成参数、结构化模型结果、最终步骤返回；构建与独立核心测试通过 |
| 2026-11-24 | 收尾 C5/C7/C8/C9：agentDependent 作者化、generationFidelity、结构化截断、静态引用校验 |
| 2026-11-25 | 整理完成/待做状态；常量 reason 与 agentDependent 分类解释改为可选 tag，默认不强制 |
| 2026-11-25 | `agentEngaged` 改为 `generationMode=agentDependent` 元数据；`skillRequired` 改名 `genSkill`；严谨度改为 snapshot / ruleDependent / agentDependent |
| 2026-11-25 | 实现 `generationFidelity=snapshot`：seed 步骤保留裸参数，不生成池引用/常量；Parser 测试通过 |
