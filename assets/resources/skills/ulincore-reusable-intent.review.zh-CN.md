# ULinCore 模型输入综合审阅稿

[各回合输入](#各回合输入) · [规则对照](#规则对照) · [精简候选](#精简候选) · [验证与回退](#验证与回退) · [Core 版译文](#core-版) · [完整版译文](#完整版)

**普通 `agentDependent` 先用工具工作，完成后最终答复只给一个 JSON 对象。** 生成时专用工具和统一 `intent` 两种元数据填写方式均受支持。优先核对变量填充回合的返回指令和必填字段，两版工作流的判断规则和示例作为对照基线。

本文记录当前代码的请求内容、模拟执行结果和待验证的候选改写。运行时使用 [Core 原文](ulincore-reusable-intent-core.md) 和 [完整原文](ulincore-reusable-intent.md)。本稿供人工审阅。

## 各回合输入

### 本地采样方法

使用仓库代码构建独立的本地测试程序，从 `UlinCoreKernel::run` 进入，在模型接口处记录请求，调用与 OpenAI 适配器相同的 `Protocol::encodeToolSchemas`。用默认系统提示词、当前资源文件和新建的内存 Intent 表。基础样本有 9 个内置 Intent，Chat 和采集调用的回合另有统一的 `intent` 工具。填充样本另加一个触发推理变量的测试 Intent。模拟模型只读取测试目录的索引和详情文件。[内核入口](../../../source/src/shared/common/agent/ulincore/core/Kernel.cpp) · [请求编码](../../../source/src/shared/common/agent/ulincore/model/OpenAiModel.cpp)

下表以 **UTF-8 字节** 计。系统列为整段 `systemPrompt`，已含 Skill 和目录。工具列为紧凑 JSON 数组，未发送工具时计 0。合计只加系统与工具，单独列出首条用户消息的正文。合计不含历史、消息外壳、系统文本的 JSON 转义和服务端模板。真实 token 与费用需要按模型用量核实。

| 回合 | 系统 | 其中 Skill | 其中目录 | 工具数 | 工具 Schema | 系统＋工具 | 首条用户正文 |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| 普通 Chat | 7,261 | 4,680 | 1,140 | 10 | 9,415 | 16,676 | 55 |
| `ruleDependent`，禁止裸字面值 | 15,483 | 10,002 | 1,140 | 10 | 39,518 | 55,001 | 344 |
| `agentDependent` 采集调用 | 14,462 | 10,002 | 1,140 | 10 | 39,518 | 53,980 | 344 |
| `snapshot` 采集调用 | 2,554 | 0 | 1,140 | 10 | 39,518 | 42,072 | 344 |
| `agentDependent + rawGen` | 13,486 | 10,002 | 1,140 | 0 | 0 | 13,486 | 377 |
| 运行时填充变量 | 738 | 0 | 0 | 10 | 34,499 | 35,237 | 117 |
| `genSkill` 编写 Skill 的首个请求 | 75 | 0 | 0 | 0 | 0 | 75 | 118 |
| `ask` 隔离问答 | 79 | 0 | 0 | 0 | 0 | 79 | 4 |

**同一条链会多次发送相同的描述。** 测试任务为“读取索引，含有指定标记时读取详情并输出”。模拟模型依次调用 `read_file`、`read_file`、`output`，再结束回合。四次请求的系统和工具声明逐字相同，合计 220,004 字节。历史消息数依次为 1、3、5、7。工具调用参数与结果进入后续消息。需要同时观察请求次数、历史增长和服务端缓存，单次请求变短也可能因为重试增多而花费更高。[消息拼接](../../../source/src/shared/common/agent/ulincore/intent/runner/TurnFulfiller.cpp)

**工具数量会放大共同描述。** 规则生成样本中，每份 `__ulincore_meta` 为 3,049 字节，10 份完全相同，共 30,490 字节，占工具声明的 77.2%。其中 `constraints` 每份 1,238 字节，已计入元数据。另有 20 处业务参数使用 `anyOf` 接受原始类型或 `$ref`。添加一个带字符串参数的测试 Intent 后，工具增加 3,548 字节、目录增加 40 字节。隐藏 `terminal` 与 `web_search` 的独立样本中，工具降至 31,238 字节。这些数字随参数、描述和默认值变化。[参数声明](../../../source/src/shared/common/agent/ulincore/intent/resolve/Binding.cpp) · [元数据声明](../../../source/src/shared/common/agent/ulincore/model/protocol/ModelProtocol.cpp)

### 模型在不同回合读到什么

| 回合 | 系统提示词与 Skill 的任务 | 用户消息和工具提供的信息 | 精简时要保留的差异 |
| --- | --- | --- | --- |
| 普通 Chat | 基础提示、Core、履行规则、定义内的条件写法、可见目录 | 会话历史和当前输入。9 个工具用简版元数据，`intent` 可编写完整定义 | 直接调用工具时传字面值。完整定义可使用 `$ref` 和步骤条件。不要在普通履行请求上放 `constraints` |
| 规则生成 | 基础提示、实际工作与输出规则、动态规则、条件说明、完整 Skill、履行规则、可见目录 | 目标模板、输入映射、历史、允许引用的工具参数及完整元数据 | 必须实际工作。保存可复用引用。`output` 引用步骤或变量。动态规则按本轮配置保留 |
| 普通 `agentDependent` | 当前收到完整 JSON 编写指令、工作调用条件说明、完整 Skill 和目录 | 输入与工具形态同采集回合，内核采集成功调用 | 工作期间可以调用工具。仅在最终答复时要求一个 JSON 对象。当前内核以成功调用构造链 |
| `snapshot` | 基础提示、按原样采集工具调用、条件说明、可见目录 | 目标模板、输入映射、历史和生成工具 | 没有工作流 Skill。条件示例、可用引用与失败语义要在提示词或工具层自足 |
| `rawGen` | 直接编写一个完整 Intent、完整 Skill、目录 | 已渲染的目标、实参、执行器清单，重试时另有错误反馈。没有工具 | 保留链的保存格式、合法 ID、作用域、原生执行器及完整示例。`catalogText()` 在这里未传入隐藏集合，和普通回合的目录有区别 |
| 变量填充 | 目标变量、上下文证据、已有值、重试提醒 | 用户消息要求用 `null` 填一个值。工具列表包含可执行 Intent，没有统一 `intent` 入口 | 需要 `caller=filler`、目标名称和 `value`。保留证据、值类型及失败反馈 |
| `genSkill` 和 `ask` | 前者只生成 Skill 文本，后者使用独立提示词 | 各自带一条用户消息，均没有工具 | 前者后续可能进入生成流程。后者隔离上下文。两者首个请求都很短 |

代码入口见 [提示词组装](../../../source/src/shared/common/agent/ulincore/prompt/PromptBuilder.cpp)、[生成回合](../../../source/src/shared/common/agent/ulincore/intent/runner/GenerationRunner.cpp)、[填充回合](../../../source/src/shared/common/agent/ulincore/intent/runner/FillRunner.cpp) 和 [目录生成](../../../source/src/shared/common/agent/ulincore/intent/IntentStore.cpp)。

## 规则对照

以下按模型做决定的顺序，合并对照系统提示词、Skill、Schema 和执行器。表中“建议”均为审查意见。

| 决定 | 当前描述与实际行为 | 建议 |
| --- | --- | --- |
| 这一轮交付什么 | 普通 `agentDependent` 和 `rawGen` 都收到 `Return ONLY the JSON object.`。前者完成时从调用记录构造链，后者从返回的 JSON 解析定义 | 保留最终答复只含一个 JSON 的要求。普通采集回合明确该要求在工具工作完成后生效 |
| 填充变量如何返回 | 系统要求一次 `null` 调用，又写着 `Do not return a tool call`。用户消息要求调用 `null`。通用 Schema 要求 `name/type/description`，填充处理读取 `name/value` 并检查 `caller=filler` 和工具名 | **优先修正**。先单独消除文字冲突，再独立验证专用填充 Schema。保留当前目标的类型和描述作为模型判断依据 |
| 谁指定模式与身份 | 工作调用只允许省略 `caller` 或指定 `agent`。保存时内核写入 `chain`。通用 Schema 同时列出四种身份，还讲解仅请求发起方能选的生成标签 | 提示词指明本轮身份，保存示例保留 `chain`。工具说明引导合法标签，暂保留枚举、参数及校验 |
| 工具与元数据如何摆放 | 生成时专用工具和统一 `intent` 均支持步骤元数据。统一入口展开 `name` 和 `arguments` 后保留同一份元数据。`agentFulfilmentRules()` 中的归属措辞容易被理解为限制入口 | 两种写法都保留。两者的 `__ulincore_meta` 都在参数顶层，与 `stepId` 同级。专用工具直接传业务参数，统一工具放进 `arguments` |
| 步骤怎样命名 | 生成提示要求唯一 `stepId`，通用描述称其可选。省略时内核可以分配 ID。后续引用需要可预测的名字 | 保留模型主动命名的要求与业务参数重名时的处理。工具顶层 `stepId` 保存为步骤 `id`。引用用 `steps.<id>.content` 或 `.data.<field>` |
| 哪些值会变 | 生成提示、输入消息、Skill、参数 Schema 都谈 `$ref`。Schema 表示可接受的结构，动态规则还可能禁止裸字面值 | 输入优先引用、常量冲突与 `forceConst`、变量来源与生效时机都保留。仅考虑合并逐字重复的通用说明，避免删掉按配置产生的限制 |
| 何时写 `when` | 条件影响动作是否执行。系统说明决策，Skill 演示先取得证据再调用，Schema 指定数组和比较式，执行器在调用前按顺序判断 | 保留跨层的决策与示例。只合并左右操作数相同的引用说明。所有条件都成立才执行，`because` 仅在需要解释时使用 |
| 条件不成立怎么办 | 生成时失败调用不入链。复用时停止该步骤及后续执行。格式、类型和引用错误需要修复 | 保留区别。不能引导模型为了跑通而移除条件，也不能暗示已经有自动分支 |
| 最后怎样输出 | 规则生成要求先成功执行工作步骤，再由模型调用 `output`。Schema 声明 `template` 为数组，Skill 还介绍字符串及单个引用 | 面向模型的工具示例优先使用数组，并引用 `steps.*` 或 `variables.*`。直接编写、快照和采集模式分别核对 |
| 如何发现已有 Intent | 目录与工具都含名称、描述和参数。目录另有 `[prompt]`、`[skill]`、`[chain]` 等能力标记，工具另有必填项、默认值和具体类型 | 先保留目录。尤其 `rawGen` 没有工具清单。后续仅对实际暴露且同名的条目尝试省略已重复的描述，保留能力标记和隐藏规则 |

核对实现见 [履行校验与记录](../../../source/src/shared/common/agent/ulincore/intent/runner/TurnFulfiller.cpp)、[保存步骤](../../../source/src/shared/common/agent/ulincore/intent/runner/GenerationRunner.cpp)、[步骤复用](../../../source/src/shared/common/agent/ulincore/intent/IntentRunner.cpp) 和 [内置工具参数](../../../source/src/shared/common/agent/ulincore/executor/BuiltinIntents.cpp)。

## 精简候选

### 最终答复和链的来源

普通 `agentDependent` 的建议措辞为“先调用工具完成工作。工作完成后，最终答复只返回一个完整的 Intent JSON 对象，省略 Markdown 和额外说明”。最终答复的格式要求与工作期间的工具调用可以同时成立。

本地模拟先执行 `read_file`，再故意让最终 JSON 写 `"steps":[]`。内存里的链仍有一个读取步骤。改用纯文本 `done` 结束时同样成功。当前内核把答复放入 `finalText`，将成功调用交给 `finishPendingGeneration` 构建链。最终 JSON 格式靠提示词约束，普通采集路径未校验它与链的一致性。`rawGen` 则通过 `parseIntentJson` 解析最终文本。[回合结束](../../../source/src/shared/common/agent/ulincore/intent/runner/TurnFulfiller.cpp) · [链生成与 JSON 解析](../../../source/src/shared/common/agent/ulincore/intent/runner/GenerationRunner.cpp)

本地分别用 `read_file` 和 `intent(name=read_file)` 提交同一份 `defConst` 与 `stepId`，两次保存的 `id`、`intent`、`arguments`、`metadata` 完全一致。后续精简应保留两条路径。

### 变量填充的具体例子

假设已保存的链声明了推理变量 `summary`，类型是 `string`。复用时要根据本次证据给它赋值。系统提示一处要求“调用一次 `null`”，另一处要求“不要返回工具调用”。这里 `null` 是工具名。`FillRunner` 只读取模型返回的工具调用列表，普通答复正文中的 JSON 不会进入该列表。

以下是调用 `null` 时同时符合现有 Schema 和填充处理器的参数示例。

```json
{
  "__ulincore_meta": {
    "caller": "filler",
    "defVar": [
      {"name":"summary","type":"string","description":"概括本次读取的正文","value":"本月销量增长。"}
    ]
  }
}
```

| 模拟模型的返回 | 通用 `defVar` Schema | 填充处理器的实测结果 |
| --- | --- | --- |
| 在普通答复里写 `{"name":"summary","value":"ok"}` | 没有发起工具调用 | 提示 `no null call returned for summary`，重试 |
| 调用 `null`，仅填 `name/type/description` | 满足必填项 | 提示 `defVar summary has no value`，重试 |
| 调用 `null`，仅填 `name/value` | 少了 `type/description` | 本地直接交给处理器可成功。严格按 Schema 校验的模型端可能拒绝 |
| 调用 `null`，填齐 `name/type/description/value` | 满足必填项 | 一次成功 |

后三行均使用 `caller:"filler"` 和正确的目标名。填充回合已有变量定义，重点是取得本次 `value`。可先校正“只发起一次 `null` 工具调用，省略普通答复和 Intent 定义”的提示，再单独考虑填充专用 Schema。普通生成阶段的变量定义要求继续保留。[填充提示](../../../source/src/shared/common/agent/ulincore/prompt/PromptBuilder.cpp) · [工具字段](../../../source/src/shared/common/agent/ulincore/model/protocol/ModelProtocol.cpp) · [读取结果](../../../source/src/shared/common/agent/ulincore/intent/runner/FillRunner.cpp)

### 用同一份请求估算收益

下面在内存中对采到的请求做替换，按同一种紧凑 JSON 序列化方式重新计量。A、B、C 三个方案都只替换描述字符串，逐字段比对确认类型、字段名、枚举、必填项和额外属性限制一致。模型是否仍正确使用这些字段，需要实测。

| 候选 | 具体改动 | 规则生成单次减少 | 取舍 |
| --- | --- | ---: | --- |
| A．操作数说明 | 在 `when.description` 只写一次允许的字面值、单一 `$ref` 示例和可用来源。左右字段各留“按 when 说明填写字面值或引用” | 780 字节 | 优先试验。保留比较符、类型要求、两侧字段和完整示例 |
| B．定义说明（撤回） | 先前模拟在其他工具上只推荐统一入口，容易使模型误解两种填写方式 | 原测算 1,521 字节 | 撤回该候选，保留两种写法 |
| C．标签说明 | 生成工具的 `tags.description` 保留 `withSkill` 依赖并说明 Agent 无权请求生成标签，移出面向请求发起方的模式组合 | 700 字节 | 检查 `save`、`defineOnly`、`getDef`、`asPrompt`、`asSkill` 等组合，现阶段保留所有字段 |
| D．Skill 格式 | 略去文件头，压紧代码块内 JSON 空白，保留全部示例和章节 | 627 字节 | 普通 Chat 节省 202 字节。嵌套 JSON 的可读性可能下降，优先级低 |

A 和 C 分别作用于不同描述字段，测算合计减少 1,480 字节。建议只先试 A，观察真实成功率和总输入用量，再决定是否采用下一项。

**填充回合另做实验。** 当前样本总共 10 个工具，填充处理只接受 `null`。只保留现有 `null` 工具时，从 34,499 降到 3,356 字节，但通用 `defVar` 仍与填充语义冲突。进一步模拟专用 Schema，限定唯一调用目标、`caller=filler`、一个同名 `name/value`，样本为 648 字节。这个方案改变了工具集合及可接受的参数形式，风险高于文字去重。需要单独验证目标类型、对象和数组值、缺失值、重试、隐藏工具规则及旧会话，禁止影响正常生成的 `null` 调用。

### 暂时保留

- **工作流关键示例。** 保留先无条件读索引、再有条件读详情的两次调用。保留多条件中仅一项写 `because` 的例子。普通 Chat 用保存格式的步骤示例。`snapshot` 没有 Skill，必须另有完整的条件写法。
- **作用域和产出。** 保留 `defConst` 在步骤前生效、`defVar` 在步骤后生效、推理值每次重建、输出引用真实结果。完整 Skill 的工作流、自检和常见错误可以逐条对照，先保留关键纠错提示。
- **特定工具规则。** 保留原生 JS 的定义、权限和表达式写法，`ask` 隔离与阻塞限制，网页内容可信边界及来源 URL。`getDef` 的唯一标签限制也应有明确说明。
- **历史与证据。** 保留工具调用和对应结果、填充证据、已填变量、失败反馈。两份 Skill 按路径选用，不把跨文件相似段落重复计作同一请求的成本。

## 验证与回退

**已做的本地检查。** 捕获上述 8 种请求以及新增和隐藏工具两个变体。用固定模拟调用生成三步链，确认第二步保存 `metadata.constraints`。同一内存链按 `marker=ready` 复用时返回详情，改为 `marker=missing` 后在 `readDetails` 返回 `condition not met`。填充样本用 `null` 和 `name/value` 返回。模拟调用验证程序路径，真实模型自行选择工具、自然填写条件、重试率及计费 token 仍待对照。

**环境差异。** 工作区受限模式下，本地测试读取目录内的 `index.txt` 返回 `path escapes workspace`。后续读文件对照只在独立测试程序中启用完全访问权限。正式对照需固定相同的权限和文件，区分路径错误与生成错误。运行时会优先加载数据目录中已有的 Skill，比较前要核对请求内实际文本。[文件路径处理](../../../source/src/shared/common/agent/ulincore/executor/BuiltinExecutors.cpp) · [Skill 加载](../../../source/src/shared/common/agent/ulincore/core/MasterAgent.cpp)

### 每次只验证一项改动

| 场景 | 比较内容 |
| --- | --- |
| 对照组 | 相同模型、设置、权限、会话起点、Intent 表、工具可见性和任务。留存两端实际组装的系统文本、消息、工具声明和结果 |
| 无条件与单条件 | 只换路径时没有多余条件。需要标记时第一步无条件，第二步有 `when`，换标记后停止。不能写死当前样例 |
| 多条件与失败 | 两条条件都满足才继续。分别使每条不满足，核对 `because`。不存在的引用、类型错误与条件为假分别处理 |
| 生成与编写 | 采集模式实际调用工具。规则生成有动态输出。直接编写返回可解析且可执行的定义。快照能独立理解条件。普通 Chat 传字面值 |
| 填充与复用 | 只填目标变量，覆盖字符串、数字、布尔、对象、数组、空值和缺失值。检查失败后的提醒与重试，第二次运行重新产生变量 |
| 兼容性 | `stepId` 业务同名、统一入口、隐藏工具、自定义 Intent、`ask`、原生 JS、旧链加载与 `getDef` 都要覆盖 |

先做结构对照和固定调用回放。通过后，用相同任务逐项对照真实模型，记录每个完整任务的成功率、误执行、漏条件、重试次数、总输入 token 和耗时。出现误执行、丢失条件、关键任务退化，或重试抵消收益，就退回该项变更前的版本。小样本通过只能支持继续验证。

---

## 中文译文说明

以下按原文顺序翻译，保留字段名、标签、工具名和示例结构。前文的候选改写没有并入译文。

## Core 版

```yaml
name: ulincore-reusable-intent-core
description: 在 Chat 中定义或履行可复用 ULinCore Intent 的核心规则。
```

### ULinCore Intent 核心规则

要定义的是可以重复执行的任务。当前输入只是一个样例，当前答案只适用于这一次请求。

### 值与引用

- `inputs.*` 表示 Intent 的输入参数。
- `constants.*` 表示通过 `defConst` 定义的固定值。
- `variables.*` 表示通过 `defVar` 定义、每次运行时重新产生的值。
- `steps.*` 表示之前某一步的执行结果。

引用只用 `$ref`。禁止使用 `$param`、`{{name}}` 或 `[name]`。

在已保存的链中，用 `steps.<stepId>.data.<field>` 或 `steps.<stepId>.content` 引用步骤输出。调用工具时，把 `stepId` 放在参数顶层，与 `__ulincore_meta` 同级。保存时，它成为该步骤的 `id`。

生成过程中，以及执行 Intent 或链时，系统会解析 `$ref`。普通 Chat 直接调用工具时不会解析 `$ref`，请传入字面值。

会变化的值用变量，固定值用常量。

### 链步骤的元数据

`defConst` 在本步执行前生效。

```json
{"caller":"chain","defConst":[{"name":"maxBytes","value":65536,"description":"固定读取上限"}]}
```

`defVar` 在本步执行后生效。

```json
{"caller":"chain","defVar":[{"name":"text","type":"string","description":"本步的正文内容","source":{"kind":"step"}}]}
```

名称不能冲突。`defVar` 只能引用当前或之前的步骤。推理得到的值使用 `source.kind="reasoning"`。不要把本次输入值写死在 `defConst` 中。
`source.kind="step"` 默认取该步主值（`data.value`，其次 `data.text`，最后 `content`）；要取结构化结果中的一个字段，写 `source.path`（相对 `steps.<stepId>`，如 `data.value.count`）。`write_file` 返回的是写入状态，不是写入正文。

#### 步骤的执行条件（`when`）

通过 `intent` 定义链时，可在 `__ulincore_meta.Intent.chain.steps[].metadata` 中填写 `constraints`。普通 Chat 调用工具时不能直接填写 `__ulincore_meta.constraints`。这个位置专供生成期间被记录的工作调用使用。

如果输入或前一步结果的变化只会改变参数，用 `$ref`，省略 `constraints`。如果变化会决定某个动作能否执行，就把条件写在该动作所在的步骤上。即使当前样例已经满足条件，也要记录它。

例如，读取索引后，只有索引包含所需标记时才读取详情。

```json
{
  "id": "readDetails",
  "intent": "read_file",
  "arguments": {"path":{"$ref":"inputs.detailPath"}},
  "metadata": {
    "caller": "chain",
    "constraints": [
      {"when":{"left":{"$ref":"steps.readIndex.content"},"op":"contains","right":{"$ref":"inputs.marker"}}}
    ]
  }
}
```

每项约束都必须有一个 `when` 对象。只有当条件背后的原因不明显、需要解释时，才在同一项中与 `when` 同级填写字符串 `because`。所有条件都成立才执行该步骤。任一条件为假，链就停止。如果填写了原因，系统会一并报告。

比较两侧可用规则允许的字面值，也可用 `$ref` 引用输入、常量（含本步 `defConst`）、之前的变量或步骤结果。此时本步结果和本步 `defVar` 尚不可用。`==` 和 `!=` 比较 JSON 值是否相等，`contains` 判断字符串是否包含子串或数组是否包含某个元素，`>`、`<`、`>=`、`<=` 用于比较数字。

### 链式 Intent 与原生 Intent

- 步骤按顺序执行。每一步的 `id` 必须唯一，`metadata.caller` 为 `"chain"`。
- 步骤的 `arguments` 可以使用 `$ref`，系统在执行前解析引用。
- 原生 Intent 设置 `executor`，省略 `chain`。
- 只有提示词的 Intent 返回提示词内容。链式和原生 Intent 默认执行。如果只想读取提示词，使用 `asPrompt`。

### 统一的 intent 工具

模型通过 `intent` 工具使用 `/it`。

```json
{"name":"tool","arguments":{},"__ulincore_meta":{"tags":["save"],"Intent":{"name":"tool","description":"...","parameters":[]}}}
```

有专用工具时优先使用。履行动态 Intent 或编写定义时使用 `intent`。

`Intent.name` 必须与外层 `name` 相同。`save` 将定义保存到磁盘。`save` 与 `defineOnly` 一起使用时只保存定义，跳过执行。禁止把 `save` 与执行标签混用。

执行期间，`tags:["getDef"]` 返回已保存的 Intent 定义。`getDef` 必须是唯一标签。可以附带 `caller`，系统会忽略它。其余元数据均不允许。

### 原生 JS

`builtin.js` 是原生执行器。使用前需要定义一个原生 Intent。

```json
{"name":"my_js","executor":"builtin.js","parameters":[
  {"name":"script","type":"string","default":"({ ok: true })"},
  {"name":"args","type":"object","default":{}}
]}
```

仅用于内存中的计算或转换。它不能访问文件系统、启动进程或联网。使用它需要完全访问权限（`full-access`）。

脚本按表达式求值。可用 `({ ... })` 或立即调用的函数表达式（IIFE）。顶层 `return` 无效。可复用的脚本放在参数默认值里。省略 `args` 时，系统会把除 `script` 和 `timeoutMs` 之外的顶层参数作为 `args` 提供给脚本。

### 自检

1. 会变化的值是否定义成了变量？有没有误写为常量？
2. 每个 `$ref` 引用的值在使用前是否已经定义？
3. 各步骤的 `id` 是否唯一？`caller` 是否为 `chain`？
4. Intent 能否履行？
5. 最终答复是否使用了 Intent 的执行结果？

## 完整版

```yaml
name: ulincore-reusable-intent
description: 构建或生成可复用的 ULinCore Intent，涵盖常量、变量、输出、统一的 intent 工具、JS 执行器和生成模式。
```

### 构建可复用 ULinCore Intent

当前请求只是样例。换参数后仍应成立的是 Intent；不成立的是本次输出。

### 1. 常量与变量

```text
随输入、工具结果或任务变化 → 变量（variable）
始终固定                   → 常量（constant）
```

常量用 `defConst`，变量用 `defVar`，都放在链步骤的 `metadata` 里。

```json
{
  "id": "read",
  "intent": "read_file",
  "metadata": {
    "caller": "chain",
    "defConst": [
      { "name": "maxBytes", "value": 65536, "description": "固定读取上限" }
    ],
    "defVar": [
      {
        "name": "fileContent",
        "type": "string",
        "description": "读取 inputs.entry 得到的正文",
        "source": { "kind": "step" }
      }
    ]
  },
  "arguments": {
    "path": { "$ref": "inputs.entry" },
    "maxBytes": { "$ref": "constants.maxBytes" }
  }
}
```

规则：

- `defConst` 在步骤执行前生效；`defVar` 在步骤执行后生效。
- 名字不能和 inputs / constants / variables 冲突。
- `defVar` 只能引用当前或之前的步骤；推理值用 `source.kind = "reasoning"`，并写 `description`。
- `defVar.value` 只是本次样例，落盘时删除。
- 推理变量的 `description` 可用 `{needs:[...],desc:"..."}`；`needs` 可引用 inputs/constants/variables、前序 steps，也可引用当前非 `null` 步骤自身（`steps.<当前stepId>`），因为该步骤成功返回后其结果才用于变量推理。
- 同值常量与 inputs 同名冲突时，只有确定它不随参数变化才写 `forceConst: true`。

错误：把输入的当前值复制成常量。正确：`{ "$ref": "inputs.entry" }`。
错误：把本次结论写死成常量。结论每次都要重新产生，必须是变量。

链步骤结果字段是 `steps.<stepId>.data.<field>`（或 `steps.<stepId>.content`）；普通 Chat 直接调工具不会解析 `$ref`，要在 Chat 里传字面值。

#### 执行条件 `when`

每次准备调用工具时，先判断：如果下次输入或前一步的结果变了，这一步还应该执行吗？

- 仍然要做，只是参数不同：用 `$ref` 传递变化的值，省略 `constraints`。
- 只有某个前提成立才应该做：先取得判断依据，再把 `when` 写在**依赖这个前提的步骤**上。即使本次前提已满足，复用时也需要重新判断。
- 只记录任务真正要求的前提。不要把本次恰好看到的值固定成条件，也不要给每一步机械地加“上一步成功”。

例如，任务要求“读取索引，只有索引中包含指定标记才读取详情”。生成时先调用 `read_file` 取得索引。读取索引本身无条件：

```json
{"stepId":"readIndex","path":{"$ref":"inputs.indexPath"}}
```

确认索引包含标记后，再调用 `read_file` 读取详情。把条件写入这次调用的 `__ulincore_meta.constraints`，引用索引正文和输入标记：

```json
{
  "stepId": "readDetails",
  "path": {"$ref":"inputs.detailPath"},
  "__ulincore_meta": {
    "constraints": [
      {"when":{"left":{"$ref":"steps.readIndex.content"},"op":"contains","right":{"$ref":"inputs.marker"}}}
    ]
  }
}
```

使用统一 `intent` 工具时，`__ulincore_meta` 与 `stepId`、`name`、`arguments` 同级。成功调用保存为步骤后，条件位于 `chain.steps[].metadata.constraints`。直接编写完整 Intent（包括 `rawGen` 和 Chat 中的 `__ulincore_meta.Intent`）时也用这个保存格式。普通 Chat 直接执行工具时不要附加调用级条件。

`constraints` 是可选数组。每项必须有一个 `when` 比较对象。仅当需要解释业务原因时，在**同一项**加字符串 `because`，条件未满足时会显示这段原因。例：月报发布步骤要求账期已关闭且样本数达到下限。假设变量和常量已定义，该步骤的 `metadata` 如下：

```json
{
  "caller": "chain",
  "constraints": [
    {"when":{"left":{"$ref":"variables.periodState"},"op":"==","right":{"$ref":"constants.closedState"}}},
    {
      "when":{"left":{"$ref":"variables.sampleCount"},"op":">=","right":{"$ref":"constants.minSamples"}},
      "because":"样本过少时，个别异常值会显著影响月度均值。"
    }
  ]
}
```

- `left` 和 `right` 可以是规则允许的字面值或 `{"$ref":"…"}`。可引用输入、已生效的常量（含本步 `defConst`）、之前已产生的变量和步骤结果。本步的结果及 `defVar` 此时尚不可用。
- `==`、`!=` 按 JSON 值比较。`contains` 检查字符串包含子串或数组包含某个元素。`>`、`<`、`>=`、`<=` 两边都必须是数字。
- 执行器在解析步骤参数、调用工具之前按顺序判断，所有条件都成立才执行。复用时任一条件为假，当前步骤及后续步骤都停止。
- 生成时如收到 `condition not met`，该调用未执行，也未录入链。根据已有结果重新判断任务允许的操作，保留必要的前提。若报引用不存在、类型或格式错误，修正引用或比较式后再试。

### 2. 输出

`output` 只负责渲染，不产生业务结果：

```json
{
  "id": "render",
  "intent": "output",
  "metadata": { "caller": "chain" },
  "arguments": {
    "template": [
      "结果：",
      { "$ref": "variables.conclusion" },
      "\n",
      { "$ref": "steps.read.data.text" }
    ]
  }
}
```

- `template` 可以是字符串、数组、`$ref`。
- 生成期 `output` 必须引用 `steps.*` 或 `variables.*`，不能只引用常量或 inputs。
- 不要指望 Kernel 自动追加最终输出。

### 3. 工作流

1. 读任务，确定 inputs。
2. 调真正需要的工具；在工具参数顶层填写唯一的 `stepId`，如 `{"stepId":"read","path":{"$ref":"inputs.path"}}`。它与 `__ulincore_meta` 同级。若工具已有同名业务参数，改用统一 `intent` 工具，业务值放在 `arguments.stepId`。
3. 固定值写 `defConst`，会变化、可重新产生的中间值写 `defVar`。
4. 推理结论用 `defVar(source=reasoning)`。
5. `output` 引用步骤和变量。
6. 用同一份工作定义去执行一次，确认结果。

自检：

```text
换参数会变吗？会 → 用变量
这个结论是本次文件/搜索/推理产物吗？是 → 不能进 defConst
每个 variables.* 都有 defVar 吗？
每个 stepId 唯一吗？
决定是否执行的前提都写在对应步骤上了吗？when 使用的值在执行前都可用吗？
output 引用了任务变量/步骤，而不是只有常量吗？
```

### 4. 常见错误

```text
输入值复制成常量       → 使用 $ref inputs.*
本次结论写进常量       → defVar(source=reasoning)
引用未定义变量         → 在产生该值的步骤上添加 defVar
stepId 重复            → 使用唯一的步骤名
只调用 output          → 先成功执行至少一个工作步骤
```

### 5. 统一 intent 工具

`/it` 在模型侧是 `intent`：

```json
{
  "name": "read_file",
  "arguments": { "path": "a.txt" },
  "__ulincore_meta": {
    "tags": ["save"],
    "Intent": { "name": "read_file", "description": "...", "parameters": [] }
  }
}
```

- 已有独立工具优先直接调用。
- `Intent` 没有独立工具、或要定义/保存新 Intent 时用 `intent`。
- `Intent.name` 必须等于外层 `name`。
- `metadata.Intent` 携带完整定义；`tags` 控制语义。
- `save` 落盘；`save+defineOnly` 只定义不执行；`save` 不能和执行标签同用。
- 执行期可用 `tags:["getDef"]` 只读取定义；它必须是唯一标签；可附带 `caller`，系统会忽略它。不能携带其他元数据。
- 不要把 `metadata` 写两遍；调用工具时的字段名是 `__ulincore_meta`。

### 6. 原生 JS 执行器

`builtin.js` 是原生执行器，不是内置 Intent。工作回合不能直接调用它；必须定义原生 Intent：

```json
{
  "name": "my_js",
  "description": "对 args 做纯内存计算",
  "executor": "builtin.js",
  "parameters": [
    { "name": "script", "type": "string", "default": "({ ok: true })" },
    { "name": "args", "type": "object", "default": {} }
  ]
}
```

- 适合纯内存计算/转换（循环、正则、JSON 映射、算术）。
- 未显式传 `args` 时，执行器会把顶层业务参数（除 script/timeoutMs）放进 `args`。
- 不读写文件、不启动进程、不联网；这些用 `read_file` / `write_file` / `terminal`。
- 需要完全访问权限（`full-access`）。
- 脚本按表达式求值；多条语句使用立即调用的函数表达式（IIFE）：`(() => { ...; return value; })()`；顶层 `return` 非法。
- 可复用固定脚本放进 `script` 的默认值；履行时传 `{}` 即可。
- 目前 `script` 仍可被调用方覆盖；要做完全固定脚本，需要后续支持只读参数。

### 7. 生成模式

```text
agentDependent                    先用工具工作，捕获调用后保存为链式 Intent
agentDependent + rawGen           直接编写完整定义；不带 generateOnly 时生成→执行→失败迭代
agentDependent + rawGen + generateOnly  只生成，不执行、不迭代
genSkill                          必须最终有 skill；prompt 保留用于后续执行
```

`rawGen` 必须配合 agentDependent，与 asPrompt / asSkill / withSkill / Intent 定义 / defineOnly 冲突。

---
