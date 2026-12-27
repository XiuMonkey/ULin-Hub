# ULinCore 短期 TODO · 分支、能力筛选与测试回归

[待办总览](README.md) · **短期** · [中期](ULINCORE-MEDIUM-TERM-TODO.zh-CN.md) · [长期](ULINCORE-LONG-TERM-TODO.zh-CN.md)

## 目录

| 工作 | 任务与入口 |
|---|---|
| 分支第一步 | [1. 多链结构、跳转与引用校验](#1-让已有分支可执行) |
| 分支第二步 | [2. 按需扩链](#2-让未覆盖的条件可以续跑) · [执行期配置](#21-执行期如何指定扩链规则) · [内部分派](#22-扩展型作为内部顶层路由已定待实现) · [续跑与提交](#23-续跑与提交) |
| 分支决策与验收 | [3. 待定边界](#3-尚需决定的边界) · [4. 测试与文档](#4-分支验收与文档) |
| P1 能力与上下文 | [5.1 筛选能力与裁剪说明](#51-p1-按任务和工作阶段选择能力与说明) · [5.2 Token 基线与实验](#52-token-基线与局部精简实验) · [5.3 按需获取内置 Skill](#53-p1-按需获取内置-skill) |
| P1 工具 Schema 实验 | [5.4 间隔重复公共元数据](#54-p1-间隔重复公共元数据) · [相关研究](#相关研究与适用范围) · [5.5 按全局需求分配各组展示比例](#55-p1-按全局需求分配元数据组的完整展示比例) · [5.6 阶梯测试与工程分工](#56-p1-阶梯测试与工程分工) |
| P1 生成与复用 | [6.2 常量校验、步骤 ID、Schema 成本](#62-p1-生成复用与工具描述) |
| P2 错误处理 | [6.3 输出截断报错](#63-p2-截断报错) |
| 待验证 | [6.4 复测 B1、C0，检查路径绑定与冗余步骤](#64-待验证与后续研究) |
| 已实现及范围说明 | [6.1 P0 回合收尾与保存结果](#61-p0-履行结果与回合结束) · [已移出待办的事项](#已从待办移出的事项) |

## 分支开发目标

平级链结构已改为 `IntentChain.branches`（每个 `ChainBranch.steps` 保存该分支的步骤），执行从入口分支 `branches[0]` 进入，条件步骤顶层的 `onFalse` 可跳到其它已有分支的首步。**先让已有分支能安全复用，再让内核按需追加分支。** 首次工作只记录实际执行的路径。Agent 只声明当前步骤的前提，链号和跳转由内核维护。

### 如何理解意图的履行

人和 Agent 都能提出意图。Intent 定义提供可复用的目标和方法，参数指定本次处理的对象，元数据可以修饰本次目标、约束和履行方式。**以本次履行请求要求的结果判断是否成功。**

| 同一个 `classify_log` 的不同请求 | 何时算履行成功 |
|---|---|
| 提供完整 `Intent`，带 `tags:["save","defineOnly"]` | 仅保存定义，持久化成功且没有运行分类。 |
| 带 `tags:["getDef"]` | 返回该定义，无需读取日志。 |
| 传入日志路径，默认执行 | 对指定日志完成分类。 |
| 传入日志路径并授权 `autoBranch`（拟议） | 目标仍是分类。已知路径能完成时直接复用，确有缺口时才允许扩链。 |

同一意图既能独立履行，也能成为更大意图的一步。例如，Agent 可在撰写故障报告时履行 `classify_log`。分类成功只完成了报告的一步。首次生成、复用和按需扩展提供了不同的履行方式。履行贯穿各路由，无需另设 `DispatchRoute::Fulfilment`。

- [x] **统一领域命名。** `fulfil`、`fulfilment`、`IntentFulfilmentParser`、`IntentFulfilmentRequest`、`FulfilmentPlan`、`planFulfilment`、`TurnFulfiller`、`FulfilmentScheduler`。
- [ ] **按本次目标核对结果。** 覆盖仅保存不执行、仅查询无业务副作用、子意图成功但父意图失败等情形。持久化失败的处理见第 6 节。

## 1. 让已有分支可执行

- [x] **改为平级链。** [Intent](../../../source/src/shared/common/agent/ulincore/intent/Intent.cpp) 将 `chain` 写成 `ChainStep[][]`（C++ 为 `IntentChain.branches` 的每个 `ChainBranch.steps`），从 `chain[0]` 进入。旧 `{"steps":[...]}` 读成一条链，旧空链保持无链语义。保留参数默认值、步骤 ID、引用和约束配对，逐链剔除 `defVar.value`，缺省 ID 确定且不冲突。
- [x] **增加步骤顶层的 `onFalse`。** 可选整数，缺省与 `0` 分开处理。只允许有条件的步骤指定目标。工作调用不暴露该字段，拒绝在调用元数据中夹带跳转。手写完整定义可指定合法目标。
- [x] **迁移所有单链读取点。** 检查 `hasChain()`、两处 `getDef` 的依赖列表、完整定义的目标检查和 [Planner](../../../source/src/shared/common/agent/ulincore/intent/resolve/IntentPlanner.cpp) 的 `canInvestigate()`。任何可达分支含未授权操作时，filler 都不能履行该链。保留现有路由优先级。
- [x] **在执行前校验整张图。** [Binding](../../../source/src/shared/common/agent/ulincore/intent/resolve/Binding.cpp) 检查入口、链形状、空目标、越界、不可达链和环。依真实跳转关系判断，不能用索引大小推断。手写及内联定义、生成结果、追加候选与 Store 加载共用校验，跨 Intent 检查等目录就绪后做。
- [x] **按实际路径检查引用。** 本步 `defConst` 可用于本步条件和参数。未命中只继承进入本步前的作用域，成功后才保留常量、步骤结果及变量。汇合时按命名空间取交集判断可读，取并集检查重名。覆盖嵌套参数、`when` 两侧、`defVar.source.stepId`、描述模板及 `needs`。复核步骤不产生结果。错误指出链、步骤、字段、缺失符号和一条失败路径。
- [x] **执行跳转。** [IntentRunner](../../../source/src/shared/common/agent/ulincore/intent/IntentRunner.cpp) 区分条件成立、条件为假和求值错误。成立则顺序执行。首个假值记录下标、证据及对应的 `because`，有目标就带原作用域进入目标链首步，不返回原链。无目标默认报告条件未满足。引用、求值和工具错误始终报错。保留递归保护，限制跳转次数。

**必测反例**　链 0 依次执行 A、B、C、D，B 和 D 未命中均跳到链 1。链 1 可读 A 的结果。读取 C 的常量、变量或结果应报经 B 到达时缺失，重新声明 C 的变量应报经 D 到达时重名。

## 2. 让未覆盖的条件可以续跑

**已定边界**　首版禁止嵌套 Intent 自动扩链。A 履行 B 时，B 可以走自己已有的跳转，未覆盖的假条件只返回失败。A 不得把 B 的失败当作自己的分支触发点。A 在自己的不同链之间跳转仍属于同一次履行，可以在新链上继续扩链。

### 2.1 执行期如何指定扩链规则

拟在执行型履行请求的 `-> {...}` 中增加可选对象 `extension`（扩展元数据，暂名）。`autoBranch` 决定是否允许扩链，`extension` 决定扩链时怎样生成。两者不写到步骤上。以下为拟议语法，当前尚不可用。

```text
/it classify_log {path:"warn.log"} -> {tags:["autoBranch"]}
/it classify_log {path:"warn.log"} -> {tags:["autoBranch"],extension:{"generationMode":{"allowBareLiterals":false}}}
```

| 实际发生的情况 | 使用的扩链配置 | 对后续履行的影响 |
|---|---|---|
| 正常执行或走已有跳转 | 不启动扩展期 | 即使传了配置也不更新继承来源 |
| 需要扩链，未传 `extension` | 继承该 Intent 最近一次成功生成或扩链所用的配置 | 继续沿用 |
| 需要扩链，显式传了 `extension` | 整个对象优先，缺项按自身默认值处理，绝不与旧配置逐字段合并 | 仅在新链提交成功后成为下一次继承来源 |
| 续跑失败、取消、版本冲突或写盘失败 | 放弃候选配置 | 原链、跳转与上次配置都保持不变 |

**建议的最小字段范围**　先支持 `extension.generationMode`，复用[现有解析语法](../../../source/src/shared/common/agent/ulincore/intent/resolve/FulfilmentParser.cpp)的模式字符串或规则对象。扩链配置与本次执行输入、已完成步骤、原定义的目标模板分开。显式配置不能清空现场，也不从上次请求复制 `caller`、授权标签、保存指令、工具回包或旧输入。是否允许额外指定扩链专用的 `prompt`、`skill` 见第 3 节。

- [ ] **接入执行期标签和扩展元数据。** 默认关闭，只在复用已有 Chain 时允许。校验与定义、生成、内容标签、`getDef` 的互斥。保留字段是否出现的标志，区分缺省、`{}` 和非法值。建议无标签却提供配置时直接报错，避免静默忽略。嵌套履行不得继承或自行开启授权。
  - [IntentFulfilmentRequest](../../../source/include/shared/common/agent/ulincore/intent/IntentFulfilmentRequest.h) 的顶层 `hasGenerationMode` 参与首次生成校验。扩展配置应单独解析和保存，避免把 `extension.generationMode` 提升到履行请求顶层。模式可复用现有语法，但不能借此请求 `rawGen`、`defineOnly` 或重写整个定义。
- [ ] **保留可继承的配置。** [Intent](../../../source/include/shared/common/agent/ulincore/intent/Intent.h) 当前没有生成规则字段，[GenerationRunner](../../../source/src/shared/common/agent/ulincore/intent/runner/GenerationRunner.cpp) 收尾后会清空回合规则。建议按 Intent 版本保存最近成功的有效配置，与链一起提交、重载和替换。同名重定义不得沿用被替换定义的配置。不要从历史会话反推。

### 2.2 扩展型作为内部顶层路由（已定，待实现）

**扩展型与定义型、生成型、执行型同级，只有内核可以发起。** 一次外部请求可在同一回合内先后经过两条顶层路由。执行型负责复用已知路径，扩展型接手尚未完成的工作并为原定义追加路径。二者的分界是执行中产生的真实断点。

```text
外部请求 → Planner → Execution → Chain
                                ├─ 命中或已有跳转 → 继续执行
                                ├─ 错误、未授权或嵌套履行缺少路径 → 失败
                                └─ 根履行请求已授权、条件为假且无目标 → NeedsExtension（携带现场）
内核接收现场 → Planner → Extension → ExtensionRunner → 提交新链 → 完成原履行请求
```

- [ ] **明确路由入口。** 在 [DispatchRoute](../../../source/include/shared/common/agent/ulincore/intent/resolve/IntentPlanner.h) 增加 `Extension`。外部 `plan(IntentFulfilmentRequest)` 和工具 `planFulfilment` 均不能直接选中它。第 2.1 节的 `extension` 只配置执行策略。禁止通过命令、工具、标签、`caller` 或手写定义直接指定扩展路由。无需新增 `ExecutionShape` 或 `FulfilmentSource`。
- [ ] **传递授权并返回断点。** [ShapeRunner](../../../source/src/shared/common/agent/ulincore/intent/runner/ShapeRunner.cpp) 将授权与配置传到根履行请求。当前 `nested.fulfil(stepArguments, context)` 复用父上下文，进入子 Intent 时要剥离扩链权。IntentRunner 经 [FulfilmentScheduler](../../../source/src/shared/common/agent/ulincore/intent/runner/FulfilmentScheduler.cpp) 返回专用内部状态 `NeedsExtension`。普通工具结果、错误文本和外部 JSON 均不能充当断点。
- [ ] **由内核再次分派。** 在原履行收尾前，把断点交给 [Planner](../../../source/src/shared/common/agent/ulincore/intent/resolve/IntentPlanner.cpp) 的内部入口。核对回合仍有效、根履行授权、定义版本及触发步仍无目标，再生成扩展计划。给 [RunnerSet](../../../source/include/shared/common/agent/ulincore/intent/runner/RunnerSet.h) 接入专用 `ExtensionRunner`。当前 `dispatch` 末尾默认调用 ShapeRunner，改为显式处理各路由，防止误走执行入口而重放前缀。
- [ ] **区分扩展期与首次生成。** [TurnFulfiller](../../../source/src/shared/common/agent/ulincore/intent/runner/TurnFulfiller.cpp) 目前用 `m_generationPending` 同时控制提示、Schema、条件校验和捕获。建议在 [PromptContract::Phase](../../../source/include/shared/common/agent/ulincore/prompt/PromptContract.h) 增加 `Extension`，共用工作捕获，分开提交。扩展期提供前缀证据与剩余目标，沿用 Agent 权限，只追加新链。

### 2.3 续跑与提交

- [ ] **保留现场并恢复同一回合。** 记录定义版本、链号、步骤、未命中的条件、目标、规则、绑定输入、已完成结果、常量、变量与工作计数。调度器释放工作线程，由内核接手续跑。沿用原回合、取消和预算，保留外层履行请求与待处理批次，避免重复回包或结束回合。
- [ ] **只捕获新增工作。** [GenerationRunner](../../../source/src/shared/common/agent/ulincore/intent/runner/GenerationRunner.cpp) 将已完成工作和剩余目标交给 Agent，复用参数化、`null` 合并和动态输出检查。继承已占用的名称，禁止合并回写前缀。已完成读取时允许只追加 `output`。直接返回本次结果，不重放前缀或新链。
- [ ] **一起提交新链与跳转。** 在原定义副本上取 `newIndex = chain.size()`，追加步骤数组，仅给触发步骤写 `onFalse = newIndex`。全图校验后再核对版本和触发点。沿用 [Kernel](../../../source/src/shared/common/agent/ulincore/core/Kernel.cpp) 写盘成功后更新内存的提交顺序，处理 [Store](../../../source/src/shared/common/agent/ulincore/intent/IntentStore.cpp) 全量写盘可能夹带临时定义的问题。取消、超时、迟到回调、校验或落盘失败均保留原定义，不自动重做已成功的写操作。

## 3. 尚需决定的边界

| 实施前 | 需要决定 |
|---|---|
| 图校验 | 首版是否禁环、复核步骤能否跳转、显式步骤 ID 是否全局唯一、互斥路径的同名变量或常量怎样汇合。建议首版禁环，允许无环的反向索引和多入口。 |
| 根履行授权 | 顶层模型工具调用是否可开启标签，还是首版仅允许用户显式 `/it`。嵌套履行及 filler 调查均不应获得扩链权。 |
| 配置范围 | `extension` 是否允许临时目标和 Skill，空对象是否重置到默认配置，旧定义无历史规则时如何处理。建议有目标时可用默认规则，无目标时明确报缺失。 |
| 继承粒度 | 暂按同一 Intent 最近一次成功提交解释“上一次”。若链 1 用新规则扩链，之后从链 0 另一出口扩链也会继承新规则。若要求各分支互不影响，则需改为按触发链保存。 |
| 规则适用范围 | 建议结构、引用和权限校验覆盖全图，生成规则仅约束新增工作。例：旧 snapshot 含固定字面量，本次指定严格规则时不应重新拒绝旧链或改写前缀。 |
| 保存范围 | 建议已持久化定义随分支更新，临时定义仅改内存。明确如何区分两者，避免全量保存夹带临时定义。 |

## 4. 分支验收与文档

- [ ] **链演进。** 用脚本模型按下表测试日志分类。每次履行只读一次文件，所有输出都引用最初的读取结果。另测无目标且未授权时模型调用数为零。

  | 输入 | 开启标签 | 预期行为 | 链数 |
  |---|---|---|---|
  | ERROR | 否 | 首次生成链 0，读取文件并在命中 ERROR 时输出 | 1 |
  | WARN | 是 | 追加带 WARN 条件的输出链 1，内核给 ERROR 步骤写入 `onFalse: 1` | 2 |
  | WARN | 否 | 直接跳到链 1，无需模型 | 2 |
  | INFO | 是 | 追加兜底输出链 2，内核给 WARN 步骤写入 `onFalse: 2` | 3 |
  | ERROR | 否 | 在链 0 完成，无需模型 | 3 |

- [x] **结构与作用域。** 覆盖多出口、连续分支、共享目标、非法索引、环及第 1 节反例。分别让第一、第二项约束为假，确认共用同一跳转且理由匹配。确认跳过的声明不泄漏、原链尾部未执行、求值错误不续跑。
- [ ] **内部分流。** 外部请求即使带有授权和配置也必须先执行。正常命中、已有跳转、条件求值错误、伪造断点和过期回调均不得进入扩展型。合法断点仅分派一次 `Extension`，保持原 turnId、原工具调用 ID 和一次最终回包。
- [ ] **扩链权限与继承。** A 开启扩链后履行 B，B 已有跳转可执行，B 缺分支时模型调用数为零且两个定义均不变。再测首次规则 R1 → 普通命中带 R2 仍保留 R1 → 扩链成功改用 R2 → 重启无参继承 R2 → 扩链 R3 失败仍为 R2。验证显式对象缺项不取旧值。
- [ ] **存储与生命周期。** 对照旧文件迁移、重启及两处 `getDef`。首次无跳转，追加后原有步骤仅触发步新增顶层 `onFalse`。覆盖两类履行入口、filler 权限、取消、超时、并发更新、写盘失败与重复副作用。接入[测试工程](../../../tests/src/shared/)。
- [x] **同步模型输入与文档。** 更新完整定义中的旧 `chain.steps` 路径，补充续跑说明。核对实际下发的系统提示、[资源 Skill](../../../assets/resources/skills/) 和工具 Schema，确保工作回合的工具调用无需填写链号。同步[指南](../ULINCORE-GUIDE.zh-CN.md)与[词典](../Dictionary/ULINCORE-DICTIONARY.zh-CN.md)。

## 5. 能力筛选与描述性文本裁剪（独立于分支开发）

### 5.1 P1 按任务和工作阶段选择能力与说明

**目标**　让 Agent 在当前工作中容易找到需要的能力，看到正确使用它们所需的规则和示例。随着意图库增长，普通任务无需接收所有工具的完整说明。优先保证任务完成质量和权限边界，再衡量 token 收益。

**现状**　[Kernel](../../../source/src/shared/common/agent/ulincore/core/Kernel.cpp) 按隐藏名单和 Intent 形态筛选工具，[Filler](../../../source/src/shared/common/agent/ulincore/intent/runner/FillRunner.cpp) 进一步筛选可调查的能力。[TurnFulfiller](../../../source/src/shared/common/agent/ulincore/intent/runner/TurnFulfiller.cpp) 和 [PromptBuilder](../../../source/src/shared/common/agent/ulincore/prompt/PromptBuilder.cpp) 已按阶段和生成模式选择规则、Skill 和元数据说明。普通 Chat 仍可能同时收到大量无关的编写规则和工具。K1、K2 可用作对照，现有证据不足以将失败归因于上下文过多。

- [ ] **区分执行权限与任务相关性。** 先依据运行环境、角色和本次明确授权的范围确定可用能力，再按目标、当前阶段和已有证据选出本次向模型展示的能力。分别处理只读、禁网、禁终端等限制。研究自然语言要求如何转成可执行的限制。对已明确禁止的操作，在独立工具、统一 `intent` 入口、别名和嵌套 Chain 上一致校验，不能仅靠隐藏 Schema。
- [ ] **支持按需发现和补充。** 保留用户点名的可用 Intent、当前阶段必需的操作及其依赖信息。比较直接展示、简短目录和按需查询完整定义。任务中途发现新需求或筛选遗漏时，允许在权限范围内补充工具与说明，沿用已有结果，避免从头重做。
- [ ] **统一裁剪系统提示词、工作流 Skill、Intent 目录和工具 Schema。** 由同一次筛选结果决定各处展示哪些能力、规则和示例。普通 Chat 按需加载定义语法，生成时保留对应模式的参数化、条件和引用规则，Filler 保留调查和提交要求。区分“可以写入定义”和“本轮可以直接履行”，确保无工具的 `rawGen` 仍能查到编写所需的能力信息。保留结构校验和用户自定义指令。
- [ ] **验证筛选是否可靠。** 记录每次请求实际展示的能力、说明片段及选择原因。固定模型、任务和意图库，对照现状、仅筛选能力、仅裁剪文本、两者结合。覆盖 K1/K2、A1 生成及 A2–A6 换样复用与条件拦截、Filler 调查、S1、纯编写，以及名称相近的工具、途中补充和嵌套受限操作。比较任务正确率、必要能力漏选、违规执行、纠错与补充次数、全程 token 和耗时。出现退化时可单独回退对应策略，始终保留执行权限校验。

### 5.2 Token 基线与局部精简实验

**基线**　用本地 Kernel 和固定样例分别采集本次文本调整前后的首轮请求，按 `o200k_base` 估算系统提示（含 Skill）、紧凑 JSON 工具 Schema 和用户消息。分项为调整后数值。未计历史、供应商封装和缓存，线上费用以服务端 usage 为准。

| 模式 | 系统提示 | 工具 Schema | 首条消息 | 调整前合计 | 调整后合计 | 减少 |
|---|---:|---:|---:|---:|---:|---:|
| Chat | 1,649 | 1,901 | 11 | 3,605 | 3,561 | 44 |
| ruleDependent | 3,811 | 6,161 | 90 | 10,323 | 10,062 | 261 |
| agentDependent | 3,725 | 6,161 | 90 | 10,226 | 9,976 | 250 |
| snapshot | 861 | 6,161 | 82 | 7,120 | 7,104 | 16 |
| filler（简单变量 / 文件证据） | 176 / 2,944 | 634 | 15 | 825 / 3,593 | 825 / 3,593 | 0 |
| agentDependent + rawGen | 3,141 | 0 | 47 | 3,422 | 3,188 | 234 |

表中累计两次文本调整。先去掉内部机制说明，保留完整定义所需的 `"chain": [[step, ...]]` 和工作调用规则。随后从完整 Skill 移除 `ask` 与 `web_search` 两章，保留工具自身说明，使用完整 Skill 的请求再减少 164 tokens。Chat 的核心 Skill 正文约 1,110 tokens，完整 Skill 正文约 2,394 tokens，均已计入对应的系统提示。第 5.3 节尚未实施，正文大小不能直接当作预期节省量。

普通生成样本有 10 个工具，10 份相同的 `__ulincore_meta` 共占约 4,080 tokens，其中 `constraints` 约 1,410。扣除首份后，另外 9 份共约 3,672 tokens。加一个单字符串参数的自定义 Intent，首轮增加 529，其中 408 来自元数据。以上是对照估值，不能把整块结构当作可删除的文本。

**已验证的收益与限制**　公共说明集中后，历史 DeepSeek 对照中三种模式首轮各少 1,775 输入 tokens。五组任务全程输入 300,048 → 282,580（−5.82%），输出 5,878 → 7,557。10 次生成都给详情读取填写了正确的单条件，4 次又在输出上重复声明。一次 snapshot 换路径失败源于固定字面量。样本少，且早于最后一次描述修正。

| 待验证方案（按优先级） | 本地样本预计收益 | 必须保留 |
|---|---:|---|
| 目录中仅省略与已暴露同名工具完全重复的描述 | 137 / 请求 | 能力、参数及未暴露工具信息，rawGen 保留完整目录 |
| 缩短 `when.op`、`forceConst`、`defVar.value` 的重复提醒 | 280 / 请求 | 公共完整规则、字段旁关键提醒、结构约束与条件示例 |
| filler 证据中 `content` 与 `data.text` 完全相同时只展示一次正文，标明等价路径 | 1,369 / 文件样本 | 两条引用的含义、原始执行结果和填充值，正文不同时不合并 |

- [ ] 每次只验证一项。对比实际注入内容、首轮及全程用量、重试次数、换输入回放、无条件与多条件选择、filler 调查和赋值质量。上表收益不可直接相加。
- 暂缓删除全部三处提醒（估算 570，包含上表的 280），暂缓重构公共 Schema。扩链字段留在执行入口，避免重复注入普通生成工具。

### 5.3 P1 按需获取内置 Skill

- [ ] **按用途拆分知识。** 先把完整 Intent 编写规范和 Native JS 使用方法做成内置的纯 Skill Intent。再评估复杂变量与常量、条件示例、输出模板和意图库管理是否值得单独拆分。简单工具如 `ask`、`web_search` 优先使用自身的描述和参数说明。
- [ ] **保留识别需求的提示。** 目录只列名称、用途和适用时机，Agent 可通过统一 `intent` 入口直接取得正文，避免每份 Skill 都常驻一套独立工具 Schema。按当前角色筛选目录，保持授权检查。工作回合保留何时参数化、何时添加 `when`、如何引用和提交结果等必要规则。
- [ ] **按阶段提供同一份知识。** 普通 Chat 需要编写定义时再取用。对明确要求完整 JSON 的阶段，由内核直接提供编写规范，尤其要覆盖没有工具入口的 `rawGen`。核对非 `rawGen` 的 `agentDependent` 最终回复与实际保存依据。Filler 只接收调查和赋值所需的说明。
- [ ] **将查阅内置说明与业务步骤分开。** 当前 [TurnFulfiller](../../../source/src/shared/common/agent/ulincore/intent/runner/TurnFulfiller.cpp) 会记录成功的工具履行，纯 Skill 也可能计入有效工作。保留查阅记录、用量和回包，避免占用业务步骤 ID、计入有效工作或写入 Chain 和依赖。保留已有业务复核步骤及其变量语义。
- [ ] **验证收益与退化。** 对照无需查阅、首次查阅、重复使用和无工具编写，核对实际上下文、查阅轮数、全程 token 和耗时。验证能主动找到 JS 方法、正确编写定义和约束、换样复用无退化。仅查阅说明后直接 `output` 不能通过要求真实工作的生成校验。

### 5.4 P1 间隔重复公共元数据

**待验证的假设**　在同一请求的工具列表里，每隔 N 个工具完整展示一次 `__ulincore_meta`，其余工具简写并指明参照哪份完整定义。例如 N=2 时，第 1、3、5 个工具保留完整元数据，第 2、4、6 个使用简版。希望验证这种重复能否比只展示一次更可靠，同时比全部展开更省 token。

第 5.2 节已将公共说明集中到系统提示的 `<metadata_rules>`。本实验仅改变生成期工具中公共元数据的展示方式，保持业务参数、顶层 `stepId`、系统提示和内核校验一致。自然语言中的“参见”不会让简版自动继承 JSON Schema 约束。核对[模型协议](../../../source/src/shared/common/agent/ulincore/model/protocol/ModelProtocol.cpp)编码后的实际请求。

**已有本地估算**　同一份 10 工具 `ruleDependent` 样本，按第 5.2 节口径重算工具列表。下表只衡量输入长度，模型能否正确选择工具和填写参数仍待验证。

| 展示方式 | 工具 Schema tokens | 较现状减少 |
|---|---:|---:|
| 全部完整 | 6,161 | 0 |
| 交替省略说明，保留字段和结构约束，指向上一份完整定义 | 5,718 | 443 |
| 交替只保留对象类型和指引，指向上一份完整定义 | 4,223 | 1,938 |
| 仅首份完整，其余只保留对象类型和指引 | 2,669 | 3,492 |
| 按用途保留 5 份完整定义，其余保留字段名、基本类型和指引 | 4,616 | 1,545 |

**实验计划**

- [ ] **分开比较间隔和简化程度。** 先按[第 5.6 节](#56-p1-阶梯测试与工程分工)测简单交替。后续独立对照 N=3、5、按序列化后的 token 距离重复（例如 2,000 tokens）、按用途保留完整版（`intent`、`null`、`output`、`read_file`、`write_file`）及 `intent` 始终完整且作为固定参照的方案。固定分配方式后，再比较仅省说明、保留字段和基本类型、仅留对象三档。
- [ ] **排除工具顺序的影响。** 同一模型、任务和工具集合下，用多组固定随机种子打乱顺序，各方案共用同一组排列。轮换完整版所在位置，让同一工具分别以完整和精简形式出现。记录选错工具和选对工具但填错参数两类结果，尤其检查相似工具之间的偏好。
- [ ] **验证生成与复用。** 覆盖不同规模的意图库、独立工具与统一入口、无条件与多条件、常量与变量、换样复用和禁止写入的反例。检查 `when` 漏填或误填、引用错误、条件拦截与实际副作用。对比全程输入输出、缓存命中、纠错次数、耗时和目标达成率。先验证质量与权限边界，再决定是否采纳及采用何种间隔。

#### 相关研究与适用范围

目前未找到直接验证“每隔 N 个工具重复一次完整公共元数据”的公开对照实验。以下资料用于选择对照方案和识别风险。

| 资料 | 研究或实践结果 | 对本实验的启发 |
|---|---|---|
| [MCP 社区提案 SEP-1576](https://github.com/modelcontextprotocol/modelcontextprotocol/issues/1576) | 提议用 JSON Schema `$ref` 复用公共结构，按需调整返回信息的详略。 | 可作为共享定义的设计参考。跨工具解析能力需单独确认，避免与 ULinCore 的业务值 `$ref` 混淆。 |
| [Atlassian 的 MCP 压缩实践](https://www.atlassian.com/blog/development/mcp-compression-preventing-tool-bloat-in-ai-agents) | 工具目录分级压缩，允许通过 `get_tool_schema` 获取完整定义。其 94 工具示例从约 17,600 tokens 降至中等压缩下的约 3,300。 | 可与第 5.3 节的按需查阅方案对照，计入额外查阅成本。 |
| [Asking Again and Again](https://arxiv.org/abs/2412.07923) | 在阅读理解任务中比较问题重复 1、3、5 次，整体收益未达到统计显著。 | 需要保留只展示一次的对照组，不能从阅读理解直接推断工具参数填写效果。 |
| [Which Metadata Matters for LLM Tool Selection in MCP?](https://arxiv.org/abs/2610.14334) | 五个模型的对照研究显示，参数结构与说明会影响工具选择，模型也存在位置偏好。 | 分开测量完整度和排列位置，检查简写后正确工具是否更少被选中。 |
| [TSCG 工具 Schema 编译研究](https://arxiv.org/abs/2605.04107) | 将 JSON Schema 编译为紧凑的结构化文本，论文报告部分扩展实验节省 52%–57% 的 tokens，不同模型的表现有差异。 | 表达格式和重复频率分开验证，按模型报告结果。 |

### 5.5 P1 按全局需求分配元数据组的完整展示比例

**目标**　先汇总本次请求中各工具对同一元数据组的需求，决定这个组在多少个工具上完整展示，再按各工具对该组的需求分配名额。所有组加起来，完整与精简的展示次数保持接近 1:1。单个组可以高于或低于 50%。

例如，10 个工具都适用值声明组和条件组，共有 20 个展示位置。若条件组的全局需求更高，可以完整展示 7 次条件组、3 次值声明组，其余位置用简版。两组都可在同一个工具上完整展示。此例只说明分配方式，具体比例由权重决定。

- [ ] **按工具和字段维护基础权重。** 内置工具可预设各字段的需求。没有预设的新 Intent 按该工具历次履行中使用各字段的比例分别估计，为样本不足的字段设置初值。区分模型主动填写和内核自动补齐，分开统计完整与精简展示下的使用率，检查简写导致的漏填是否被误学成低需求。
- [ ] **分开估计两种熟悉度。** 成功使用某字段后，增加所有工具共享的字段熟悉度，以及该工具使用该字段的局部熟悉度。两者都暂时降低展示优先级，随示例在当前上下文中的 token 距离增大而衰减。示例移出上下文后不再贡献熟悉度。长期基础权重独立维护。
- [ ] **按字段统计，按组展示。** `defConst` 与 `defVar` 同属值声明组，始终一起完整或一起精简，避免说明详略诱导常量与变量误选。`constraints` 连同 `when`、`because` 作为条件组。先试用组内最高字段权重作为该工具对整组的需求，其他分组与聚合方法待验证。
- [ ] **跨工具汇总并分配。** 对每个组，汇总所有适用工具经熟悉度调整后的组权重，得到该组本轮的全局需求。可先按各组需求之和的比例分配总名额，处理取整、名额超出适用工具数及全零权重的情况。组内优先给权重高的工具完整版。全局需求决定展示份数，全局熟悉度反映模型近期见过哪些字段写法。
- [ ] **验证排列与收益。** 尽量让各组的完整版均匀分布，在总比例接近 1:1 时争取交替排列。对照第 5.4 节的固定间隔、每组固定 50% 和按全局需求动态分配，分别测试稳定顺序与动态重排。重点检查常量和变量误选、必要条件漏填、换样复用、缓存命中与全程成本。展示次数相同的方案也要单独计算实际 token 用量。

**2026-12-26 已实现（首版）**　Schema 直觉已细化为逐 intent-元数据项标记（`Intent`、`defConst`、`defVar`、`constraints` 各自独立；`tags` 内每个识别标签再各自独立，不把 tags 当整体）。内置 Intent 基权按用途硬编码，非内置初始 0.8 并按完整暴露下的成功填写比例更新；已做跨工具共享的**全局**元数据熟悉度，成功使用 +1、按可见上下文近似 token 距离衰减，上下文清空/变短时清零；暂未做工具内局部熟悉度。L2 按各项需求汇总分配完整名额、按有效权重选择完整暴露的 Intent、再局部搜索顺序尽量均匀交叉，最后把逐项 expose/ref 与 order 交给协议编码器。首轮三模式真实对照未优于 L1；后续六臂消融（171 次/臂）中当时**无熟悉度 + 无重排 + 每项暴露比固定 0.5** 最优（154/171，7,953 tokens/严格成功），但此结果在下一轮未复现。随后按“熟悉度只影响暴露比、连续多次成功才降低”改写：默认前 2 次成功免费、第 3 次起才按 `exp(-0.08*(familiarity-2))` 降低该 meta 完整名额，非使用则重置 streak；权重改为纯 base weight。新六臂复测（171 次/臂）中 **l2-nofam（无熟悉度 + 权重比例 + 重排开）** 最优（154/171，8,108 tokens/严格成功）；新完整 L2 149/171、仅关闭重排 139/171；固定 0.5 实验组 127/171（无重排 129/171），未复现上轮收益。见[旧语义六臂消融](../Experiment/ULINCORE-SCHEMA-INTUITION-ABLATION-20261227.zh-CN.md)与[熟悉度→暴露比复测](../Experiment/ULINCORE-SCHEMA-INTUITION-RATIOFAM-20261227.zh-CN.md)。随后适度放宽为 grace=1 / discount=0.12 / half-life=6000 的四臂复测中：l1 142/171、完整 L2 102/171、无熟悉度 L2 135/171、无重排 L2 126/171，放宽未改善；见[moderate 复测](../Experiment/ULINCORE-SCHEMA-INTUITION-MODERATEFAM-20261227.zh-CN.md)。因此 **L2 目前是 `--schema l2` 实验档，产品默认保持 L1**。详见[Schema 直觉说明](../ULINCORE-SCHEMA-INTUITION.zh-CN.md)。

### 5.6 P1 阶梯测试与工程分工

**首轮只做 L0、L1；2026-12-26 起产品默认先改为 L1，L2 加权逐项暴露作为 `--schema l2` 实验档测试后未优于 L1，默认保持 L1，L0/L1/L2 均保留作对照。** 第 5.4、5.5 节列出候选策略。每次只改变一个因素，同时对照 L0 和上一档有收益的方案。没有稳定收益的机制可跳过，有依赖时在后续组合中单独开关复测。

| 阶段 | 本级新增因素 | 要回答的问题 |
|---|---|---|
| L0 | 保持现有生成期公共元数据全部完整 | 同一批任务的质量、成本和重复运行波动有多大？ |
| L1 | 按位置简单交替，完整与简版约 1:1 | 在完整份数相同的情况下，交替展示有额外收益吗？ |
| L2 | 按工具固定权重选出约一半工具完整展示 | 优先照顾常用元数据的工具能减少错误吗？ |
| L3 | 细分为工具 × 字段的固定权重，按组展示，每组约一半完整 | 各组分别分配能改善常量、变量和条件的选择吗？ |
| L4 | 对没有预设权重的工具，按历史字段使用率估计需求 | 新 Intent 能逐步获得合适的展示份额吗？ |
| L5 | 加入工具内的字段熟悉度，随可见示例的 token 距离衰减 | 同一工具近期成功用过的字段能否少讲？ |
| L6 | 加入跨工具共享的字段熟悉度，独立开关 | 在一个工具上学到的写法能迁移到其他工具吗？ |
| L7 | 按第 5.5 节的全局需求分配各组名额，总体仍约 1:1 | 把名额让给需求更高的组是否有效？ |
| L8 | 固定展示分配，另测工具重排，再单测稳定前缀 | 更均匀的间隔能否抵消缓存命中率下降的成本？ |

若 L6 给同一字段的所有工具乘同一系数，固定名额下该字段排序不变。先检查组内聚合和最终展示是否真的改变。若请求相同，在 L7 下分别开关全局熟悉度再比较。

#### 首轮对照与验收

- [x] **固定简版。** 首轮建议只省字段说明，保留字段及结构约束。简版统一指向本次请求中最近的完整定义，等距时优先前一份。用实际发送的工具名，首项为简版时允许向后指。只有一个适用工具时保留完整定义。
- [ ] **对照排列。** 以 10 个适用工具为例，`F` 表示完整，`S` 表示简版。A 为 L0，B 为主实验，C～F 用于解释差异。

| 组别 | 展示顺序 | 用途 |
|---|---|---|
| A | `FFFFFFFFFF` | 现状基线 |
| B / C | `FSFSFSFSFS` / `SFSFSFSFSF` | 交替并交换起始位置 |
| D | `FFFFFSSSSS` | 同样五份完整，连续展示 |
| E | 固定随机种子选五处完整 | 同样五份完整，随机分布 |
| F | `FSSSSSSSSS` | 仅首份完整，检验重复的价值 |

- [ ] **配对运行。** 固定模型及采样配置、任务、初始会话、工具集、系统提示和 Skill。各组共用多套预先生成的工具排列，轮换每个工具的位置并重复运行。保留种子、实际请求中的展示分配、原始结果和用量。先离线核对请求差异，再用真实模型验证，单独报告两类结果。
- [ ] **按难度覆盖。** 从单工具常量与变量选择，到跨工具步骤引用、多条件 `when`（条件不成立时检查实际写入）、JS 辅助计算与推理变量填充，再到长会话内的同工具重复和跨工具迁移。换参数、重启后复用，另测新 Intent 和更大工具集。
- [ ] **先看质量，再看成本。** 逐例核对业务结果、条件漏填与误填、意外副作用、生成及换样复用结果。分开统计工具选错、字段填错和额外纠错轮数，再对比全程输入输出 token、缓存命中、费用和耗时。出现越权或条件失守先停止推广并复现。质量差异超出基线波动或证据不足时保留原方案。

#### 工程分工

- [ ] **Prompt / Schema / Skill 模块负责展示策略。** 基于本次可见工具生成一份只读展示方案，包含顺序、各组详略和参照目标。静态阶段只需工具列表与实验配置。动态阶段再读轨迹统计，权重、分组、名额和排序仍由展示策略决定。首轮只改 Schema 展示，保持 Prompt 和 Skill 内容不变。
- [x] **请求组装与协议编码。** [TurnFulfiller](../../../source/src/shared/common/agent/ulincore/intent/runner/TurnFulfiller.cpp) 确定本轮工具和上下文后，将展示方案随请求传给[协议编码器](../../../source/src/shared/common/agent/ulincore/model/protocol/ModelProtocol.cpp)。编码时从同一份完整定义派生简版，仅作用于生成期自动注入的公共元数据。保留 Chat、Filler、专用 Schema、权限、内核校验和 Intent 存储语义。测试核对最终请求，默认路径与原请求一致。
- [ ] **L4 起按需引入只读轨迹监测者。** 按会话、回合和履行 ID 关联实际展示、模型原始填写、统一入口展开后的目标和履行结果。区分模型填写与内核补齐、字段错误与正常条件未命中。长期需求按事件去重累计，近期熟悉度仅看当前请求仍可见的成功示例及其距离。只向展示策略提供必要统计，不参与履行决策，也不向 Agent 增加字段。L0～L3 用测试采样即可。

**L0/L1 工程现状**　Schema 直觉已独立到 `intuition/SchemaIntuition.{h,cpp}`（2026-12-26）：它按 Intent 名维护单独的 `SchemaIntuitionMark` 表并写入独立的 `schema-intuition.json`，不修改 Intent/IntentStore；标记含 `expose`（是否作为工具暴露）、`fullMetadata`（生成期完整/简版）和简版参照的 `metadataReference`。L1 默认按适用工具位置交替完整/简版（`SchemaIntuitionConfig::startWithFull` 可选 `FSFS…` 或 `SFSF…`，单工具始终完整）；L0 仍可显式选择全量。`ModelRequest::schemaIntuition` 把独立标记与 Intent 派生出的 tools 一并交给协议编码器，由 `Protocol::encodeToolSchemas` 按标记过滤暴露项并生成 Schema；`Kernel::Options::schemaIntuition` 是实验入口，默认 L1（从完整开始）。测试控制台第 4 项或 `--suite schema` 可离线核对实际请求，无需 UI 或真实模型；第 5 项或 `--chat` 是通用真实 Agent 对话入口，可手动输入任意消息并用 `/schema` 切换 L0/L1，不维护专用探针或固定任务。此前对 `deepseek-flash` 做的 63 组配对观察未发现简版导致模型不用 `constraints`/`defVar`；完整任务和阶梯对照仍待做。后续 L2 起可在同一标记表上增加权重与字段分组，不改 Chat/Filler/业务参数路径。

## 6. 测试后发现的问题

依据 2026-12-20 的[实测记录](../Experiment/ULINCORE-EVAL-RESULT-20261220.zh-CN.md)和[原始数据独立复核](../Experiment/ULINCORE-EVAL-AUDIT-20261220.zh-CN.md)。用例编号见[测试手册](../../../tests/ulincore-eval/README.md)。新建会话自动切换和客户端固定 4096 输出上限已在源码中修正，原测试使用的是修正前的安装版。

### 6.1 P0 履行结果与回合结束

- [x] **统一回合结束事件。** 仅定义、查询与校验错误、生成失败和取消都走统一收尾。嵌套工具结果不单独结束回合，`rawGen` 重试和编写阶段保留累计用量。
- [x] **传回真实的保存结果。** [Kernel::addIntent](../../../source/src/shared/common/agent/ulincore/core/Kernel.cpp) 提交文件后才替换内存定义。显式保存未配置路径或落盘失败时返回错误，停止后续执行，保留旧定义。

[内核回归测试](../../../tests/src/shared/TestUlinCoreTurn.cpp)覆盖结束事件、失败回执、取消、迟到回包、重试与重新加载。下次应用回归时核对原先缺失 `turn/end` 的 10 轮（F0、D0、D1、G0、BQ、CQ、D2、D7、D8、C0）的会话文件和用量。

### 6.2 P1 生成、复用与工具描述

- [ ] **统一 `forceConst` 校验。** 生成期允许强制声明与输入同名的常量，固化和复用仍会拒绝。建议同名始终拒绝，异名同值且确属独立常量时允许 `forceConst: true`。对照生成、保存、重启复用三个阶段，验证普通引用随输入变化，强制常量保持原值。同步修正错误提示、系统提示词、Skill 和 Schema。
- [ ] **让 Agent 按需填写 `stepId`。** 内核已能自动命名。生成期在可引用步骤的工具回包中提供实际 ID，保留主动命名和保存后的 `ChainStep.id`。取消系统提示词与工作流 Skill 中逐步手填的要求。复测 S1，首次读取省略 ID 后可直接引用其结果，无需重复读取。另测显式命名、同轮多工具调用和重名冲突。
- [ ] **测量工具 Schema 随意图库增长的成本。** S1 首次请求的紧凑 JSON 约 48,450 字节，其中 16 份相同的元数据 Schema 共 28,352 字节。按第 5.2 节口径，对照空意图库、已有 6 个自定义 Intent 和更大意图库，分别测量第 5.1 节筛选与裁剪方案的收益。公共 Schema 的间隔重复按[第 5.4 节](#54-p1-间隔重复公共元数据)单独验证。

### 6.3 P2 截断报错

- [ ] **在统一错误处理中识别 `finish_reason=length`。** B1、C0 均收到 HTTP 200 和截断标记，最终只显示空响应或 JSON 解析失败。覆盖普通工作、纯编写和变量填充，分别测试正文为空及正文不完整的情况。明确报告截断，保留用量，避免把未完成的工作当作成功结果固化。本项不引入自动续写或整轮重试。**2026-12-24 部分进展：** 空响应错误已附带 `finish_reason` / `thinking_chars` / token 用量；诊断后 7 次 A1 新尝试均成功，尚未复现并确认是否为 `length`。

### 6.4 待验证与后续研究

- [ ] **用新构建复测 B1 和 C0。** 核对实际请求的输出上限和结束原因。成功生成后重启并完成 B2–B4、C1–C6。原测试未进入这些复用轮次，不预判其结果。
- [ ] **核实 B1 的参数边界。** 区分由用户独立指定的路径和要求从委托书中自行找出的路径。前者由用户提供参数，后者换委托书后应重新取证。对照生成描述、BQ 定义和 B2–B4 实际读取的文件，检查是否沿用旧协议。B1 未落库，暂不认定为 Agent 或内核缺陷。
- [ ] **研究纠错后保留的冗余步骤。** 检查 S1 的重复读取、A1 未使用的变量与辅助 Intent 命名冲突风险。先识别并报告，核对引用、条件及写入等副作用，避免仅因步骤结果未被引用就删除步骤。

## 7. 基线有用性与对照实验（2026-12-24 初测）

建立普通 tool-calling Agent 基线（同一模型/工具环境，可写工作区 Python 脚本），与真实 `UlinCoreKernel` 经通用 `--chat` 入口做同题对照。运行器在 [ulincore-usefulness](../tests/ulincore-usefulness/README.md)，设计、正式数字和失败证据见[有用性对照报告](../Experiment/ULINCORE-USEFULNESS-20261224.zh-CN.md)。

- [x] **高难度库存分配族（A1–A6）。** 8192 预算、3 个 baseline trials（18/18）与 4 次 ULinCore A1 尝试（2 次首轮看似成功，0 次复用成功）。ULinCore 的失败是生成期试错步骤和辅助 Intent metadata 混进保存链。
- [x] **三条件门控发布族（G1–G12）。** 3 个 paired trials；baseline 业务文件/守卫 36/36、严格验收 35/36；ULinCore 严格验收 21/36 且有 7 次非法变体改写 SENTINEL。另有同会话与新会话输出不一致。
- [x] **辅助 Intent 内联定义可重放（2026-12-24）。** 链步骤 `metadata.Intent` 在 caller=chain 履行时覆盖同名已保存版本；普通内联调用按原定义执行但不保存，`save` + `defineOnly` 步骤只登记到本次链的局部表、不执行且不落盘；未单独保存的辅助 Intent 也能重放。旧 A1 保存链的 A2 已重放通过。**后续 unlimited 复测暴露并修复了 defineOnly 被错误执行的问题。**
- [x] **收紧生成期工具 Schema 与限制配置（2026-12-24）。** 工具 `__ulincore_meta` 不再暴露 `caller`；`maxToolFailures` 进入设置页/`settings.json` 和 `Kernel::Options`，默认 `0` 不限制；对照实验两个 arm 均为不限步数/轮次/工具失败。
- [x] **统一 builtin.js 结果路径（2026-12-24）。** JS 结果统一从 `data.value` 取；脚本返回 `{value:...}` 时不再包第二层，旧脚本的裸对象/数组/标量由执行器包到 `data.value`；缺字段错误改为列出缺失字段、父路径和可用字段。
- [x] **修复后同题复测（2026-12-24，3 个 paired trials，不限步数/轮次/工具失败）。** 见[复测报告](../Experiment/ULINCORE-USEFULNESS-RERUN-20261224.zh-CN.md)。门控族 ULinCore 36/36、guard violations 0（baseline 34/36、0）；库存分配族 ULinCore A1 成功 2/3，两条成功生成的链 A2–A6 合计 10/10 复用成功，但按计划口径 12/18，低于 baseline 18/18。baseline G10 有 2/3 文本格式严格判定失败，文件本身正确。
- [x] **默认无输出上限复测 + 跨会话迁移（2026-12-24）。** 修正测试 harness 错读旧 `maxTokens`、baseline 0 时发送 `max_tokens: 4096` 的问题；产品默认不限制输出。见[unlimited 复测报告](../Experiment/ULINCORE-USEFULNESS-UNLIMITED-20261224.zh-CN.md)。仓库 16/18 对 baseline 18/18；门控 32/36 对 34/36（8192 那轮的优势未延续）。跨会话新工作区：baseline 12/12，ULinCore 10/12（阻断 6/6、允许文件 6/6；两次失败是最终输出错误）；ULinCore tokens 少但仍未在严格成功上胜出。
- [x] **修复无限 token 暴露的 defineOnly 重放回归。** 普通内联定义按原定义执行但不保存；`save`+`defineOnly` 步骤只登记到本次链的局部表、不执行 helper、不落盘。回归测试覆盖。
- [x] **生成期成功 `output` 立即终止（2026-12-25）。** `TurnFulfiller` 在生成期 output 成功收尾时直接 `finishTurn`，不再请求下一轮模型；同一批 output 之后的调用也不执行（补 skipped tool results 维持会话合法），因此 `draftDef → emitDef` 不会再被收进保存链。回归测试覆盖“output 后追加 write_file 不执行”。
- [ ] **修复生成生命周期的剩余部分。** 生成期成功试写仍会成为保存链步骤并产生真实副作用，必须从保存链排除或放入 dry-run；保存前还需验证整条链可重放。不能只靠提示词补救。
- [x] **修复 defVar 样例值的内存分叉（2026-12-25）。** `IntentStore::add/load` 在内存副本上统一剥离 `defVar.value`（含递归的 `metadata.Intent`）；修复前同一链同会话取生成样例 `RELEASE-ALPHA`、重载后才按 source 求值。回归测试覆盖内存与磁盘一致。
- [x] **`defVar(source.kind=step)` 显式字段路径（2026-12-26，已被 2026-12-27 变量推断语义取代）。** 当时把 step 来源实现为从步骤结果投影；后续确认 `steps.*` 与 `variables.*` 是独立类型，变量需由 filler 推断，`source.kind=step` 只提供源头步骤证据。
- [x] **变量推断语义纠正（2026-12-27）。** 回放 `IntentRunner::applyStepVariables` 与生成期 live `RunnerSupport::applyLiveVariables` 对 `reasoning` 和非 `value` 的 `step` 来源都调用 filler，不再把非 `null` 步骤结果或 `result.content` 当变量值；filler 请求携带 `source.kind`、源头 `stepId` 与可选 `path`。样例 `value` 中的 `$ref` 先按 scope 解析。生成期模型回调只记录响应，工具调用经 `QTimer::singleShot(0)` 延后到回调外处理，避免 live filler 重入旧回调栈；同时加固 `UlinCoreOpenAiModel`（摘旧 reply、清旧回调、局部快照、generation 校验）。新增非 `null` 步骤 reasoning、live 填充、step 来源推断回归；技能/提示/文档同步。
- [x] **修正后七臂复测（2026-12-27）。** 旧变量输出失败未再出现；nofam 170/171（99.4%）、9,238 tokens/严格成功；optimized1 159/171；optimized2 146/171、7,596 tokens/严格成功（token 最优但2个 G trial 生成期拒绝缺22行）；无重排各臂见[复测报告](../Experiment/ULINCORE-SCHEMA-INTUITION-OPTIMIZED2-FIXED-20261227.zh-CN.md)。
- [x] **高级设置（2026-12-27）。** ULinCore 设置的“运行时”页签改名“高级”，新增连续 `familiarityStrength` 0..1（0 关闭，0.5=首次优化，1=二次优化，中间线性插值）、`intentReordering`，以及启用 L2 的 `schemaIntuitionWeightedEnabled`；设置持久化、QML bridge、MasterAgent 产品选项与 AgentConsole 测试控制台共用映射。当时默认保持 L1、力度0.5、重排开，新增单元测试覆盖映射与 settings round-trip。
- [x] **设置驱动四臂（2026-12-27）。** 用设置字段（非旧 profile env）跑 baseline/L1/二次优化L2/无重排二次优化L2：单次大型任务 A1 每臂5次全新任务 baseline 5/5 143k tokens、L2-opt2 5/5 506k、L1 578k、无重排 L2 583k；重复任务 A2–A6+G2–G12 baseline 4.27M、L2-opt2 114k、L1 131k、无重排 L2 143k tokens；A+G 全量严格成功 baseline149/150、L1 114/150、L2-opt2 124/150、无重排123/150，L2-opt2 tokens 为 baseline 的23.4%、比L1少14.2%。无重排比有重排多6.6% tokens。详见[四臂报告](../Experiment/ULINCORE-SCHEMA-SETTINGS-EVAL-20261227.zh-CN.md)。
- [x] **长程重复任务对照（2026-12-27）。** 新增 `run_long_compare.py`：32轮/ trial的结算流水线，4 trials/臂。baseline/L1/最终版二次优化L2均128/128成功；tokens分别为12,554,351 / 816,765 / 856,295，wall为632.7s / 235.1s / 285.9s。ULinCore相对baseline省约93% tokens；本轮L2比L1多4.8% tokens、慢21.6%，因生成链的defVar触发每轮filler（L1为0/2/2/0个，L2为1/0/1/3个；无defVar的trial重放0 token）。详见[长程重复任务报告](../Experiment/ULINCORE-LONG-REPEATED-COMPARE-20261227.zh-CN.md)。
- [x] **L2 提升为稳定默认（2026-12-27）。** 正式客户端的 `SchemaIntuitionConfig` 与测试控制台默认统一改为最终版二次优化 L2，底层默认参数为 discount0.2 / half-life12000 / maxLog ln2.5 / budget0.4 / 连续次数不因无关调用清零；`familiarityStrength=1.0`、`intentReordering=true`。随后将 L1/L0 对照与测试专用字段隔离出 Release，见下条。`settingsAdvancedSchemaRoundTrip` 等 29/29 测试通过。
- [x] **测试变体隔离出正式发布包（2026-12-27）。** 移除产品 `UlinCoreSettings`、QML bridge、高级设置页里的 `schemaIntuitionWeightedEnabled` 与 L2 开关；`MasterAgent` 固定装配最终 L2。`SchemaIntuitionLevel::L0Full/L1Alternating`、`refreshLegacyAlternating` 及旧 profile/`--schema` 选择仅在定义 `ULINCORE_TEST_SCHEMA_VARIANTS` 的测试工程编译（CMake 与 Tests vcxproj 已加定义，Release vcxproj 不加）。测试控制台仍用自己的 JSON 字段/环境变量/命令行选择 L1/L2/L0，正式 `settings.json` 不再写入该测试字段。
- [x] **Schema 模式命名通用化（2026-12-27）。** 内部类型改为 `SchemaIntuitionMode::{Full, Alternating, Weighted}`，配置字段改为 `mode`，测试接口改为 `--schema full|alternating|weighted` 与 `ULINCORE_SCHEMA_MODE`，不再接受旧数字模式和 `_LEVEL` 环境名。产品高级页标题去掉数字，改为“Schema 直觉（加权）”；产品固定 `Weighted`，`Full`/`Alternating` 仍只在测试工程编译。测试脚本、manifest 与当前文档同步。
- [x] **收尾清理（2026-12-27）。** 删除测试控制台旧 `ULINCORE_SCHEMA_FAMILIARITY_PROFILE`/数值覆盖环境分支和 `schemaFromArgs` 死变量，模式只读 `ULINCORE_SCHEMA_MODE`，非法 `--schema` 立即报 usage；将完整 `mode`、`fixedExposureRatio`、`familiarityResetStreakOnNonUse` 分支、`SchemaIntuitionDiagnostics` 持久化全部收回测试宏；稳定默认参数删除私有成员的旧重复默认。测试 runner 集中共享 `schema_provenance()` 记录实际模式，修复 `run_natural`/`run_schedule` 的 manifest 漏记、错记；统一旧的构建目录默认路径。清掉 pilot/缓存/中间构建，保留报告证据、当前构建与运行依赖。
- [x] **JS 参数中的数组/对象真实类型（2026-12-26）。** `QJSEngine::toScriptValue(QVariantMap)` 让嵌套数组在 JS 里是 object（`Array.isArray(args.shows) === false`）；按 JSON 类型递归构造 QJSValue。C 族排期从 4/6 轮正确恢复为 21/21（3 trials）。
- [x] **修后 A/G 五轮复测 + C 族扩展（2026-12-25/26）。** 见[扩展复测报告](../Experiment/ULINCORE-USEFULNESS-EXPANDED-20261226.zh-CN.md)。A 30/30 对 baseline 30/30，总 token 少 58.6%；G 55/60 对 baseline 60/60，token 少 81.6%；C 21/21 对 baseline 21/21，token 少 91.3%。A+G 合计 85/90 对 90/90，token 少 73.7%，guard violations 都为 0。
- [ ] **继续扩展。** B 借展审查族、多模型、跨会话迁移在最新 path/array 修复后尚未重跑；分别比较首轮、换样、拦截、累计 token/耗时和严重副作用，不以“零模型请求”作为有用性的充分证据。
- [x] **默认切换为交错 Schema（2026-12-26）。** `SchemaIntuitionConfig.level`（当时名为 `SchemaDisplayConfig`）默认 L1Alternating，`startWithFull=true`（FSFS…）；测试控制台 benchmark 改为 `--schema l1`，新目录全新初始化。见[L1 复测报告](../Experiment/ULINCORE-USEFULNESS-L1-20261226.zh-CN.md)。A 30/30 tokens 363,555；G 只跑 38/38（两次生成期重复 defVar 被拒、计划口径 38/60），tokens 320,597；C 21/21 tokens 32,465。已执行轮全过，G 计划覆盖仍不足；同时补宽 G2/G9 阻断原因词的同义词判分。
- [x] **用户自然单一请求大样本（2026-12-26）。** 新增 `tests/ulincore-usefulness/run_natural_compare.py`；A/G/C 各 24 paired trials、同一单条自然用户消息，无 `/it`/无 Intent 提示。见[自然请求报告](../Experiment/ULINCORE-USEFULNESS-NATURAL-20261226.zh-CN.md)。144 次运行、10,007,032 tokens：两边各 144/144 成功；ULinCore 72/72 都自发保存自建 Intent，但 tokens 7,660,292 对 baseline 2,346,740（3.26×），wall 1,923,088 对 1,422,647 ms。单次请求暂未验证后续复用摊销。

## 已从待办移出的事项

- **原四项 P0 已实现**　明确 `agentDependent` 完成工作后只返回一个 JSON，消除变量填充指令冲突，接入可只读调查并通过一次 `null` 赋值的 [filler](../../../tests/src/shared/TestUlinCoreFiller.cpp)，统一独立工具与 `intent` 入口的元数据写法。
- **单链已实现**　[顶层 stepId 与兼容读取](../../../tests/src/shared/TestUlinCoreTypes.cpp)、[约束校验、理由配对与旧格式迁移](../../../tests/src/shared/TestBinding.cpp)、生成捕获和回放均保留。旧理由无法归到单个条件时用 `legacyBecause` 保存。公共元数据说明已集中，`ruleDependent` 和 `snapshot` 的提示词已分开说明参数规则。
- **本轮不做**　`snapshot` 继续原样记录，不强制套用 `ruleDependent` 的参数化规则。暂不调整 `agentDependent` 的编写策略。Agent 无需预测分支、填写 `next` 或维护 `onFalse`。
- **验证边界**　12 月 20 日安装版已验证 A 组双条件捕获与拦截、F 组只读调查和布尔值提交。最新源码及 B、C 组的验证范围见第 6 节。
