# ULinCore TODO · Intent 多链复用与按需生成分支

> 2026-12-13 · 设计与实施清单。第 1 节记录当前行为，后续章节描述目标。工具参数顶层的 `stepId` 和单链 `metadata.constraints[]` 已实现。二维 `chain`、`onFalse` 和 `autoBranch` 尚待实现。

**目标**　Agent 每次只完成眼前这条路径。首次工作由内核记录为 `chain[0]`。复用时优先执行已知路径，遇到尚未覆盖的条件且调用方允许时，Agent 从已完成的工作继续。内核将成功的后续步骤追加为一条链，自动填写触发步骤的 `onFalse`。Agent 无需预测其他路径、分配链号或填写 `next`。

## 1. 现有语法与执行边界

用户输入由 `IntentInvocationParser` 解析为 `IntentInvocation`，`IntentPlanner` 决定路由。参数块和 `->` 后的调用元数据块都可以省略。外层允许裸键，嵌套对象和数组用 JSON。下例第一行假设名称尚未注册，后两行假设生成已成功。

```text
/it classify_log {path:"error.log"} -> {prompt:["读取 ",{"$ref":"inputs.path"},"，按 ERROR、WARN 的优先级标记日志并附原文。"],generationMode:{"allowBareLiterals":false},tags:["save"]}
/it classify_log {path:"warn.log"}
/it classify_log -> {tags:["getDef"]}
```

| 场景 | 现有入口和行为 |
|---|---|
| 定义 | `/it greet -> {Intent:{"name":"greet","prompt":"打个招呼"},tags:["save","defineOnly"]}` 携带完整定义。去掉 `defineOnly` 后还会执行。 |
| 生成 | 无内联定义且名称未知时进入 `GenerationRunner`，需要 `prompt`。对象形式的 `generationMode` 填入调用期 `generationRules`，模式默认为 `ruleDependent`。 |
| 复用 | 已知名称走 `Execution`。默认先判 Native，再走 Chain。用户的内容标签可改走 PromptTurn。`getDef` 单独查询定义。已知名称直接执行时，Planner 拒绝 `save`。 |
| 模型调用 | 独立工具或统一工具 `intent`。统一工具参数为 `{name, arguments, stepId?, __ulincore_meta?}`，协议层拆出 `IntentCall.metadata`，`TurnInvoker` 展开真实目标。普通 Chat 工具参数用实际值。 |
| 固化与回放 | 生成时顶层 `stepId` 成为步骤 `id`，调用方从 `agent` 转为 `chain`。存储格式为 `chain: {steps: [...]}`。回放用 `$ref` 取 `inputs`、`constants`、`variables`、`steps`。 |

目前已统一单链的约束语法。续跑现场和分支提交仍待设计。

- **条件读写**　生成期独立工具和统一入口均接收 `__ulincore_meta.constraints`，完整定义和保存使用 `metadata.constraints`。生成与回放均在本步常量可用后、执行前求值。静态校验检查语法及引用顺序。
- **续跑现场**　`IntentRunner::call` 在工作线程创建局部 `UlinCoreScope`。`when` 为假和求值错误都会返回失败，直接执行入口随后结束回合。重新调用 `runGeneration` 会重置作用域，`runPromptText` 会重新开始回合。
- **提交方式**　当前收尾从整轮调用构造同名 Intent，`addIntent` 先更新内存，再按需保存整个 Store。原生成模式和规则仅存在于调用期。追加分支需要保留原定义，并明确续跑规则与保存策略。

依据见 [架构指南](ULINCORE-GUIDE.zh-CN.md)、[词典](Dictionary/ULINCORE-DICTIONARY.zh-CN.md)、[生成规则](Skills/ULINCORE-REUSABLE-INTENT-SKILL.md)、[调用规则](Skills/ULINCORE-REUSABLE-INTENT-CORE.md)、[解析器](../../source/src/shared/common/agent/ulincore/intent/resolve/InvocationParser.cpp) 和 [Planner](../../source/src/shared/common/agent/ulincore/intent/resolve/IntentPlanner.cpp)。

## 2. 目标结构与一次完整演进

### 2.0 工具调用中的步骤标识

LLM 在工具的 `function.arguments` 对象中直接填写 `stepId`，与 `__ulincore_meta` 同级。下面两种写法代表同一步，实际只调用其中一种。

```json
{
  "stepId": "read",
  "path": {"$ref": "inputs.path"}
}
```

上例为独立工具 `read_file`。通过统一工具 `intent` 调用时，`stepId` 与 `name`、`arguments` 同级。

```json
{
  "name": "read_file",
  "stepId": "read",
  "arguments": {"path": {"$ref": "inputs.path"}}
}
```

协议层将步骤标识拆到 `IntentCall.stepId`，内核用它登记 `steps.read`，保存时写入 `ChainStep.id`。仅设置步骤名时可省略整个元数据对象。模型返回的 `tool_calls[].id` 仍映射为 `IntentCall.id`，用于匹配本次工具回包。`defVar.source.stepId` 引用产出值的步骤，与本次步骤的命名各自独立。

### 2.1 Agent 声明条件，内核维护跳转

**条件只存一份。** 生成、续跑、手写定义、保存、查询和回放都遵循同一套步骤元数据语法。线上工具参数用 `__ulincore_meta` 封装元数据，协议解码后直接使用 `metadata`。条件中的 `$ref` 保留到每次执行时求值。

| 字段 | 生成期工具调用 | 固化后的步骤 | 谁负责 |
|---|---|---|---|
| 步骤标识 | `stepId` | `step.id` | Agent 命名，省略时内核补齐 |
| 执行前提 | `__ulincore_meta.constraints[i].when` | `metadata.constraints[i].when` | Agent 只在步骤有前提时声明，内核逐条求值 |
| 约束理由 | `__ulincore_meta.constraints[i].because` | `metadata.constraints[i].because` | 仅在这条约束需要解释时填写，供审计 |
| 未命中目标 | 工具调用不提供 | `step.onFalse` | 内核在新增链提交时写入触发步骤的顶层字段 |

`metadata.constraints` 是可选的约束数组，与 `defConst`、`defVar` 同级。每项将一个条件和它自己的理由放在一起。

- 无约束时省略整个数组，读取时也接受空数组。
- 有约束时每项包含一个 `when: {left, op, right}`。有多个前提就写多项，所有条件都成立才执行当前步骤。
- 条件含义直观时省略 `because`。需要说明业务依据时在对应项加一段简短文字。空对象、只有理由的项均为语法错误。

`onFalse` 是 `ChainStep` 的可选整数，与 `id`、`intent`、`arguments`、`metadata` 同级。任一约束未命中都走该步骤的同一个 `onFalse`。尚无目标时省略该字段，由调用期的 `autoBranch` 标签决定能否启动续跑。

例如，生成月报要求当前周期已经结束，且样本数达到发布门槛。两条约束中只有第二条需要交代门槛的来由。示例假设引用的变量与常量都已定义。

```json
{
  "metadata": {
    "constraints": [
      {"when": {"left": {"$ref": "variables.periodClosed"}, "op": "==", "right": true}},
      {
        "when": {"left": {"$ref": "variables.sampleCount"}, "op": ">=", "right": {"$ref": "constants.minSamples"}},
        "because": "样本过少时，个别异常值会显著影响月度均值。"
      }
    ]
  }
}
```

### 2.2 平级链与跳转

`Intent.chain` 采用 `ChainStep[][]`。各内层数组地位相同，索引从 0 开始。每条链都能在多个步骤处分出新链，多个入口也能指向同一条链。跳转总从目标链第一步开始，走完即返回该路径最后一个实际执行结果。原链剩余步骤不再执行。

下例为三次不同输入后可能形成的定义。第一次只记录读取和 ERROR 输出。第二次遇到 WARN 时增加链 1，第三次遇到 INFO 时从链 1 增加链 2。每次调用只读一次文件。

```json
{
  "name": "classify_log",
  "parameters": [{"name": "path", "type": "string"}],
  "prompt": ["读取 ", {"$ref": "inputs.path"}, "，按 ERROR、WARN 的优先级标记日志并附原文。"],
  "chain": [
    [
      {
        "id": "read",
        "intent": "read_file",
        "arguments": {"path": {"$ref": "inputs.path"}},
        "metadata": {"caller": "chain"}
      },
      {
        "id": "error_report",
        "intent": "output",
        "arguments": {"template": ["错误日志\n", {"$ref": "steps.read.content"}]},
        "metadata": {
          "caller": "chain",
          "defConst": [{"name": "errorMark", "value": "ERROR"}],
          "constraints": [
            {"when": {"left": {"$ref": "steps.read.content"}, "op": "contains", "right": {"$ref": "constants.errorMark"}}}
          ]
        },
        "onFalse": 1
      }
    ],
    [
      {
        "id": "warn_report",
        "intent": "output",
        "arguments": {"template": ["警告日志\n", {"$ref": "steps.read.content"}]},
        "metadata": {
          "caller": "chain",
          "defConst": [{"name": "warnMark", "value": "WARN"}],
          "constraints": [
            {
              "when": {"left": {"$ref": "steps.read.content"}, "op": "contains", "right": {"$ref": "constants.warnMark"}},
              "because": "已排除优先级更高的 ERROR，出现 WARN 才能标为警告。"
            }
          ]
        },
        "onFalse": 2
      }
    ],
    [
      {
        "id": "other_report",
        "intent": "output",
        "arguments": {"template": ["其他日志\n", {"$ref": "steps.read.content"}]},
        "metadata": {"caller": "chain"}
      }
    ]
  ]
}
```

最后一条无条件输出覆盖其余所有情况。若后续仍需细分，生成这一步时应记录它实际依赖的前提。Agent 只负责表达当前选择成立的依据，内核负责连接各次工作。

首次遇到 WARN 时，Agent 已经拿到 `steps.read.content`，只需调用一次独立工具 `output`，传入以下参数。内核将新链与 `error_report.onFalse = 1` 一起提交。此时 `warn_report` 只有条件，直到后来遇到 INFO 并成功追加链 2，内核才写入 `warn_report.onFalse = 2`。

```json
{
  "stepId": "warn_report",
  "template": ["警告日志\n", {"$ref": "steps.read.content"}],
  "__ulincore_meta": {
    "defConst": [{"name": "warnMark", "value": "WARN"}],
    "constraints": [
      {
        "when": {"left": {"$ref": "steps.read.content"}, "op": "contains", "right": {"$ref": "constants.warnMark"}},
        "because": "已排除优先级更高的 ERROR，出现 WARN 才能标为警告。"
      }
    ]
  }
}
```

## 3. 复用策略

拟用执行期标签 `autoBranch`，默认关闭。它只控制未覆盖的条件是否允许唤起 Agent。已有跳转始终生效。标签属于本次调用，不能固化成步骤标签。

```text
/it classify_log {path:"warn.log"} -> {tags:["autoBranch"]}
```

| 判定 | 内核行为 |
|---|---|
| 省略 `metadata.constraints`、空数组或全部条件成立 | 执行本步，成功后按顺序继续 |
| 条件为假，已有合法 `step.onFalse` | 跳过本步，带着此前的作用域进入目标链 |
| 条件为假，无目标，标签关闭 | 返回条件未满足及触发位置 |
| 条件为假，无目标，标签开启 | 暂停当前路径，交回内核续跑 |
| 非法跳转、引用或求值错误、工具失败 | 报告对应错误，禁止据此自动扩链 |

先校验整个数组的结构，再按顺序求值各项的 `when`。沿用 `==`、`!=`、`contains`、`>`、`<`、`>=`、`<=`。遇到首个假值时记录约束下标、条件、求值证据和该项可选的 `because`。理由不参与判断。引用缺失或求值类型错误单独报错。

## 4. 实施清单

### A. 先统一条件读写，再扩展多链

- [x] **独立步骤参数**　在 [ModelProtocol.cpp](../../source/src/shared/common/agent/ulincore/model/protocol/ModelProtocol.cpp) 将 `stepId` 从精简和完整元数据 Schema 移至工具参数顶层。同步调整工具编码与解码、[OpenAiModel](../../source/src/shared/common/agent/ulincore/model/OpenAiModel.cpp) 的历史回传、[IntentCall 序列化](../../source/src/shared/common/agent/ulincore/types/Types.cpp) 与两种工具入口。参数绑定前提取协议字段，执行器只接收业务参数。
- [x] **兼容旧调用**　读取旧历史时兼容 `metadata.stepId`，新旧字段同时存在且值冲突时报告错误。遇到独立工具已有同名业务参数时保留业务值，建议经统一 `intent` 工具传入外层步骤标识和内层业务参数。已有链沿用 `id`。
- [x] **命名与引用**　生成期登记结果、检查重名、合并 `null` 声明和固化步骤时共用同一有效 ID。更新系统提示词、两版 Skill、Schema 和引用报错中的字段路径。保留 `steps.<id>` 及 `defVar.source.stepId` 语义。
- [x] 修改 [Intent.h](../../source/include/shared/common/agent/ulincore/intent/Intent.h) 与 [Intent.cpp](../../source/src/shared/common/agent/ulincore/intent/Intent.cpp)。以 `ChainStep.metadata` 为唯一数据源，移除独立可写的 `when`、`because` 成员。提供共用读取和类型校验逻辑，供生成、静态校验、跳过步骤引用检查和回放使用。先在单链上验证条件从调用到保存再到回放的一致性。
- [x] 将旧步骤外层 `constraints.when` 数组中的每个比较对象按顺序包装成 `{"when": ...}`，写入 `metadata.constraints`。单条件可直接迁移旧理由。多条件共享理由或有理由却无条件的旧定义需保留原始审计信息，见第 5 节。检查历史元数据中的同名字段，冲突时定位并报告，禁止静默覆盖。
- [ ] 支持二维数组和可选的 `ChainStep.onFalse` 整数，区分字段缺失与索引 0。严格检查 `constraints` 数组、单项 `when` 对象、可选 `because` 字符串和跳转目标的类型。保存、重载和两处 `getDef` 都保留约束配对及步骤顶层的跳转目标。
- [ ] 旧 `{"chain":{"steps":[...]}}` 读作单链，旧空链保留无链语义。写出新格式，保留参数默认值、原步骤 ID 和 `$ref`，各链均剔除 `defVar.value`。缺省 ID 使用确定性规则，避免与前缀及已有 ID 碰撞。
- [ ] 迁移 `hasChain()`、全链依赖遍历、两处 `getDef`、rawGen 目标检查、规则校验和工具目录。确认 Native 优先级及 Prompt、Skill、Empty 的既有路由。
- [ ] 在 `IntentInvocation` 和 Planner 标签校验中接入 `autoBranch`，仅对实际复用 Chain 生效。检查与定义、生成、内容标签、`getDef` 的互斥。经 `ShapeRunner` 把策略传到执行上下文，避免只解析了标签却在直接执行时丢失。

### B. 让正常工作产生可复用的条件

- [ ] 将 `onFalse` 留给内核维护。生成期工具 Schema 和提示词只引导 Agent 声明条件与理由。校验工具调用元数据时拒绝夹带跳转目标。加载已有完整定义时，对步骤顶层的跳转逐一做路径校验。
- [x] **系统提示词**　[PromptBuilder](../../source/src/shared/common/agent/ulincore/prompt/PromptBuilder.cpp) 已区分工作捕获和完整定义，统一约束位置。续跑和二维链提示随分支实现。

  > 只记录当前动作成立所依赖、且下次复用时可能变化的前提。若前提变化会让你改选动作，在该动作的 `__ulincore_meta.constraints` 中为每个前提写一项 `when`，使用执行前可解析的引用。只有业务理由难以从条件看出时才补充该项的 `because`。无条件的步骤省略整个数组。只执行当前路径，链号由内核管理。

- [x] **工作流 Skill**　[完整版](../../assets/resources/skills/ulincore-reusable-intent.md) 展示无约束、单条件、多条件与可选理由。[精简版](../../assets/resources/skills/ulincore-reusable-intent-core.md) 说明完整定义中的写法。文档副本同步更新。
- [x] **工具 Schema**　在 [ModelProtocol.cpp](../../source/src/shared/common/agent/ulincore/model/protocol/ModelProtocol.cpp) 的生成期元数据 `properties` 加入下列可选属性。独立工具和统一工具都通过 `__ulincore_meta` 携带数组。解码后保留原始引用，固化到 `step.metadata.constraints`。

```json
{
  "constraints": {
    "description": "Optional preconditions (AND). Use literals or $ref.",
    "items": {
      "additionalProperties": false,
      "properties": {
        "because": {
          "type": "string"
        },
        "when": {
          "additionalProperties": false,
          "properties": {
            "left": {},
            "op": {
              "enum": [
                "==",
                "!=",
                "contains",
                ">",
                "<",
                ">=",
                "<="
              ],
              "type": "string"
            },
            "right": {}
          },
          "required": [
            "left",
            "op",
            "right"
          ],
          "type": "object"
        }
      },
      "required": [
        "when"
      ],
      "type": "object"
    },
    "type": "array"
  }
}
```

- [x] 检查 [MasterAgent 的 Skill 加载](../../source/src/shared/common/agent/ulincore/core/MasterAgent.cpp) 和实际发给模型的请求。本地已有 Skill 时会优先读取本地文件。覆盖新安装与升级场景，保留用户自定义内容。
- [x] 生成期用当前作用域验证条件和引用，命中才执行和收录。未命中时将原因反馈给当前生成回合，由 Agent 修正选择。单次工作捕获只产出一条线性链。保证条件里的参数引用可随新输入变化。
- [x] [TurnInvoker](../../source/src/shared/common/agent/ulincore/intent/runner/TurnInvoker.cpp) 已按成功回包记录展开后的目标、引用参数和步骤 ID。本步常量仅在成功后提交，失败时可复用名称。
- [ ] 复用 [GenerationRunner](../../source/src/shared/common/agent/ulincore/intent/runner/GenerationRunner.cpp) 的参数化、`null` 同 ID 声明合并和动态输出检查。续跑只收集新增调用，禁止借合并回写已完成前缀。继承已占用的 ID、常量名和成功工作步数。例中已完成读取，续跑只需调用 `output`，不得为满足计数重读文件。
- [ ] 分开验证 `ruleDependent`、`snapshot`、`agentDependent` 工作捕获和 `agentDependent + rawGen` 完整定义。`agentDependent` 工作捕获已使用生成提示词。

### C. 路径合法性检查

- [ ] 扩展 [Binding.cpp](../../source/src/shared/common/agent/ulincore/intent/resolve/Binding.cpp) 的 `validateIntentReferences` 和 `validateRuleDependent`。校验入口、链形状、条件结构、目标范围和目标非空。识别无条件的 `onFalse`、不可达链、自环和间接环。按真实跳转关系判断环，编号大小不能代替可达性分析。
- [ ] 从链 0 逐步传播符号。建议先用临时作用域应用本步 `defConst`，供本步 `when` 和参数使用。成功后登记常量、`steps.<id>` 与 `defVar`。假分支只继承进入本步前的作用域，排除本步和原链后续产物。静态分析、生成与回放使用同一规则。
- [ ] 多入口汇合时，每个命名空间分别取**所有入边都已定义的交集**来校验读取，取**任一入边可能已定义的并集**来检查重复声明。每条链只接收实际入边的符号，禁止按数组次序拼接所有链。
- [ ] 检查参数及嵌套模板、`when` 两侧、`defVar.source.stepId`、描述模板与 `description.needs`。对照执行顺序允许生产步骤绑定自己的结果。复核步骤（`null`、内容标签、纯 Prompt/Skill）可声明值，回放不会产生 `steps.<id>`。动态结果内部字段与数组下标保留运行期检查。
- [ ] 用户定义、模型内联定义、rawGen、首次捕获、追加候选链、Store 加载共用校验。依赖其他 Intent 的检查要等目标目录可用。非法定义在执行工具前拦截，错误定位到 Intent、链号、步骤 ID、字段、缺失符号及至少一条导致缺失的路径。

**必测反例**　链 0 依次执行 A、B、C、D。B 和 D 的假分支都指向链 1。A 产生的结果在两个入口均可读。C 声明的常量、变量和步骤结果在 B 跳转时全部缺失。链 1 读取其中任意一个应被拒绝。若链 1 重新声明 C 的变量，也应报告经 D 到达时会重名。

### D. 暂停、续跑与提交

- [ ] 在 [IntentRunner](../../source/src/shared/common/agent/ulincore/intent/IntentRunner.cpp) 中记录当前链号和步号。顺序执行仅推进步号，跳转才切换链并重置步号。跨链跳转沿用同一 `UlinCoreScope`，调用另一个 Intent 仍独立绑定参数。区分完成、失败和请求续跑，保持现有递归保护，另行限制链间跳转。
- [ ] 续跑请求携带所属 Intent 和版本、链号、步骤 ID、条件及求值证据、原目标与 skill、绑定输入、已完成步骤与结果、常量、变量及工作计数。嵌套调用若支持续跑，保存父调用位置，子 Intent 完成后只交还一次结果。
- [ ] [CallScheduler](../../source/src/shared/common/agent/ulincore/intent/runner/CallScheduler.cpp) 释放工作线程，通过回调切回内核。在 [直接调用](../../source/src/shared/common/agent/ulincore/intent/runner/DirectExecutionRunner.cpp) 和模型工具调用的收尾前处理续跑。沿用原 turnId、代次、取消、用量与步数预算，保留外层工具调用和待处理批次。续跑使用独立捕获状态，避免覆盖外层生成。变量填充仍走原有 filler 协议。
- [ ] 向 Agent 提供已完成的工作和实际结果，明确未执行的触发步及剩余目标。不要重放前缀。续跑成功后直接使用本轮结果，不再执行一次新增链。用户消息、工具结果、回合结束事件各按原调用关系记一次。
- [ ] 在原定义副本上取 `newIndex = chain.size()`，追加候选步骤数组，并写回触发步的 `step.onFalse = newIndex`。完整校验后一次提交。提交前核对原版本及触发点仍未绑定，避免旧回调覆盖新定义。
- [ ] 检查 [IntentStore](../../source/src/shared/common/agent/ulincore/intent/IntentStore.cpp) 的全量保存行为。取消、超时、生成失败、校验失败或写盘失败时保留原定义，清除候选状态。单独报告已经发生的工具副作用，重试不得自动重复执行已成功的写入。

## 5. 实施前待定

| 决策 | 建议及原因 |
|---|---|
| 旧理由的归属 | 旧格式一个理由可能描述整组条件。已采用 `metadata.legacyBecause` 保留多条件或无条件的旧理由，仅供审计。 |
| 标签名称与传播 | 暂用 `autoBranch`，默认关闭。确定模型工具入口能否主动开启、嵌套 Intent 是否继承，以及由谁授权更新被调用的子定义。 |
| 续跑目标和规则 | 现有 Intent 保存 prompt / skill，未保存调用期生成规则。明确自定义规则在重启后的来源。手写链缺少目标时，建议明确提示缺失，避免从历史对话猜测。 |
| 落盘范围 | 建议已持久化定义随分支更新，临时定义只更新内存。需先解决 Store 全量写盘会夹带临时定义的问题。直接执行当前无法组合 `save`。 |
| 环与复核步骤 | 建议首版拒绝环，允许多入口和无环的反向索引。复核步骤已在跳过执行前检查约束。是否允许在此类步骤上设置跳转仍待确定。 |
| 索引与名称 | 建议链号只追加、显式步骤 ID 在同一 Intent 内唯一。确定互斥路径的同名常量和变量能否在类型兼容时汇合。 |

## 6. 验收清单

- [x] **步骤 ID 往返**　验证独立工具、统一工具、旧历史回传、同名业务参数和冲突检测。脚本模型验证同 ID 的 `null` 合并、缺省补名与保存重载后的 `$ref` 复用。
- [x] **单链验证**　已验证无条件、单条件、多条件、理由配对、先校验后求值、引用时序、旧格式迁移、双写冲突，以及生成失败重试、保存、重载、`getDef` 和输入变化后的回放。
- [ ] **约束可选性与配对**　省略数组、空数组、只有 `when`、两项中仅第二项有理由均合法。只有 `because`、空项、`when` 形状错误均报错。分别让第一项和第二项未命中，确认共用步骤跳转，诊断只显示对应项的理由。
- [ ] **模型实际输入**　检查生成与续跑请求中的系统提示词、加载后的工作流 Skill、两类工具 Schema 是否一致。用无条件、单条件、多条件任务验证 Agent 能按需省略字段且不填跳转索引。
- [ ] **跳转归属**　首次生成时所有步骤均省略 `onFalse`。续跑成功后只有触发步骤新增顶层 `onFalse`，其 `metadata` 保持原值。重载后用相同输入命中已有跳转，无需 Agent 提供链号。
- [ ] **条件往返**　以第 2 节的 WARN 调用为例，逐段核对协议解码、生成捕获、保存、重载、`getDef` 与回放。各阶段的 `when` 和 `because` 应保持一致。更换输入后条件重新求值。检查旧外层字段迁移、双写冲突、无效类型及生成期擅自指定跳转目标的处理。
- [ ] **演进**　用脚本化模型依次输入 ERROR、WARN、WARN、INFO、ERROR。第一次生成，第二和第四次带标签。链数依次为 1、2、2、3、3。每次读取一次，第三和第五次直接复用。缺少标签且无目标时，条件未满足，模型调用数为 0。
- [ ] **拓扑**　覆盖同一链多个出口、分支继续分支、多个入口共享目标、越界、空目标、非整数、索引 0、自环和间接环。跳转结束后原链尾部未执行。
- [ ] **作用域**　覆盖第 4 节 C 中 B/D 两个入口的反例、本步常量参与条件、未命中时声明不泄漏、复核结果不可读、前缀工作足够时只追加输出、条件求值错误不触发续跑。
- [ ] **兼容与生命周期**　旧文件加载、序列化往返、重启、两种 `getDef`、手写与模型非法定义、工具失败后重试、取消及迟到回调、写盘失败、嵌套调用恢复。断言原链未丢失，没有悬空索引、重复写入或重复收尾。
- [ ] **测试与文档**　扩展 [现有测试](../tests/src/shared/) 中的 TestInvocationParser、TestUlinCoreTypes、TestBinding、TestUlinCoreStorage，补 Planner 和 Runner 回合测试并接入测试工程。同步指南、词典、`misc/docs/Skills` 与 [运行时规则](../../assets/resources/skills/) 中的语法和示例。
