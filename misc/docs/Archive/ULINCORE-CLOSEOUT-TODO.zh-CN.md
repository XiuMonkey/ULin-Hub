# ULinCore 收尾 TODO

> **已归档（2026-11-30）**：ULinCore 的 Kernel / Runner 拆分已完成；本清单仅保留历史记录，不再维护。当前结构见 `../ulincore-map.html`。
>
> 合并自 `ULINCORE-TODO.zh-CN.md` 与 `ULINCORE-GENERATED-CHAIN-TODO.zh-CN.md`。
> 两份旧待办已删除；本文件是当前收尾清单。历史细节看 git 历史。
> `generationMode` 规则对象、`defVar` / `defConst`、`null` Intent 的未实现计划见 `ULINCORE-RULE-DEPENDENT-TODO.zh-CN.md`。

---

## 1. 当前状态

### 已完成

- [x] 统一 Intent 模型：Prompt / Chain / Native / Output
- [x] `chain` 字段、值池、`$ref`、`when`、`because`
- [x] 生成参数保留 schema，但不保留自动推断的 default
- [x] 子链只返回最后一个 step 的结构化结果
- [x] 模型结果统一为 `{ ok, data, error }` envelope；有结构化截断
- [x] `generationMode` 合并为单字段：`snapshot` / `ruleDependent` / `agentDependent`
- [x] 删除 `generationFidelity` 与旧值 `seed`
- [x] `generationMode` 不再写入 Intent 落盘，只保留为生成调用元数据
- [x] `IntentStep` -> `ChainStep`，`IntentVariable` -> `defVar`
- [x] 新增 `Output Intent` / `builtin.output`
- [x] 权限控件走 `commands/execute`；支持 `/permission`
- [x] `danger-full-access` 支持 `allowFullAccess`
- [x] 直接 `/it` 执行不再写入孤立 IntentResponse 历史；模型请求前过滤孤儿 `IntentResponse`
- [x] 字典第 4 节展开元数据/标签；矩阵降为速查；废弃归档独立
- [x] 核心测试：Parser、chain、saved intent、output executor
- [x] Release x64 编译成功（2026-11-26 用户确认）

### 仍需验证

- [x] Agent 调用 Prompt/Skill 的内容读取规则已落（独立单测待补）
- [x] `withSkill` 已强制依赖 `asPrompt`
- [x] `ChainStep` 已支持步骤级 metadata
- [x] Chain 遇到 Prompt/Skill step 已支持跳过、静态/执行前引用校验
- [x] Prompt-only 定义后默认执行已修
- [x] Parser 与模型 IntentCall 已共享 `validateTagSet()`
- [x] Output Intent 已接入生成期 `output Intent`
- [x] C8 的 error UI display / 分类型上限已收尾
- [x] C9：常量内联 `{value, description?}`；`explainConstVar` 只要求变量描述
- [ ] 真实模型 / UI 端到端验证未完成
- [ ] 启动 smoke、权限回归未完成

### 审查摘要

本轮改动按文件：

| 文件 | 改动 |
|---|---|
| `UlinCoreInvocation.h` | 增加 `caller`、`output Intent`；`withSkill` 依赖 `asPrompt` |
| `UlinCoreParser.cpp` | 解析 `caller` / `output Intent`；共享 `validateTagSet()`；新增 `explainConstVar` |
| `UlinCoreIntent.h/.cpp` | `ChainStep.metadata`；常量内联 `{value, description?}` |
| `UlinCoreBinding.cpp` | 分类校验；skipped step 静态引用校验 |
| `UlinCoreIntentCaller.cpp` | Prompt/Skill step 跳过；执行前预扫描 skipped step；传递 `kind` |
| `UlinCoreKernel.cpp` | Agent 内容读取、`/it caller=agent`、Prompt-only 定义、`output Intent`、完整 metadata 捕获、分类型截断、命名清理 |
| `UlinCoreKernel.h` | 分类型上限、generation tags、caller/agent helper 声明 |
| `UlinCoreTypes.h/.cpp` | `errorCode` / `errorDetails` / `display` / `kind` |
| `UlinCoreBuiltinExecutors.cpp` | `builtin.output`；各 builtin 的 `kind` |
| `UlinCoreBuiltinIntents.cpp` | 内置 `output` Intent |
| `UlinCoreMasterAgent.cpp` | `/permission`、`allowFullAccess`、display 回退、孤儿 IntentResponse 修复 |
| `UlinCoreSettings.h/.cpp` | `allowFullAccess` 持久化 |
| 字典 / TODO | 元数据规则、caller、ChainStep、常量内联、Output Intent |

审查顺序建议：

1. `UlinCoreParser::validateTagSet()` 与 Parser 的调用点
2. `UlinCoreKernel::callIntent()` 的 Agent 内容读取分支
3. `UlinCoreKernel::runParsed()` 的 `/it caller=agent` 分支
4. `UlinCoreIntentCaller::call()` 的 skipped step 预扫描
5. `UlinCoreBinding::validateChainClassification()`
6. `UlinCoreKernel::finishPendingGeneration()` 的 metadata / output Intent
7. `UlinCoreTypes::IntentResult::toJson()` 的 error envelope
8. `MasterAgent` 的 display / permission / 历史过滤

审查重点：

- [ ] Agent 调用 Prompt/Skill 是内容读取，不触发模型回合
- [ ] `/it caller=agent` 与 Agent 内容读取规则一致
- [ ] `withSkill` 处处要求 `asPrompt`
- [ ] ChainStep Prompt/Skill 步骤只复核、不产生 `steps` 结果
- [ ] 后续引用 skipped step 在执行前失败
- [ ] 常量 description 可选；`explainConstVar` 开启后变量缺描述失败
- [ ] `output Intent` 只在有捕获链时生效
- [ ] 分类型截断上限不会超过总上限
- [x] `x64/Release` 编译成功
- [ ] 启动 / 权限 / 端到端尚未验证

已知风险：

- `caller` 未写时按入口推断；如果要求强制显式，还应加校验
- `output Intent` 内的字面量目前不会自动参数化，推荐写 `$ref`
- 旧 `intents.json` 里的裸常量仍可读取；新写入使用 `{value, description?}`
- 分类型上限目前是 `Options` 默认值，尚无设置页
- `toolThreads` 仍是历史命名，未迁移到 `intentThreads`

---

## 2. 收尾任务

### 规则冻结

先按以下规则收尾，不再边写边改语义：

```text
caller:
  /it          -> user / agent
  Agent        -> agent only
  ChainStep    -> chain only

Agent:
  Prompt/Skill Intent 是内容读取，不执行
  无标签 Prompt+Skill -> prompt + skill
  asPrompt            -> prompt
  asSkill             -> skill（不需要外部 prompt）
  asPrompt + withSkill-> prompt + skill
  withSkill 单独      -> 拒绝
  外部 prompt/skill   -> 拒绝
  定义 + save         -> 允许
  执行 + save         -> 拒绝

Chain:
  Prompt/Skill step 保留，用于复核/推理
  asPrompt/asSkill/withSkill step 执行跳过
  跳过不产生 steps.<id>
  推理结果走步骤 `defVar`
  后续引用 steps.<skipped> 是悬空引用
  无执行步骤 -> 明确报错
```

| ID | 优先级 | 状态 | 任务 | 主要文件 |
|---|---|---|---|---|
| W1 | P0 | 已完成（核心） | Agent 调用 Prompt/Skill 的内容读取规则 | `UlinCoreKernel.cpp`、`UlinCoreParser.cpp` |
| W2 | P0 | 已完成（核心） | `ChainStep.metadata` + Prompt/Skill step 跳过 | `UlinCoreIntent.*`、`UlinCoreIntentCaller.cpp` |
| W3 | P0 | 已完成（待端到端） | Prompt-only 定义后默认执行 | `UlinCoreKernel.cpp` |
| W4 | P1 | 已完成（核心） | Parser / 模型 IntentCall 边界统一校验 | `UlinCoreParser.cpp`、`UlinCoreKernel.cpp` |
| W5 | P1 | 已完成（核心） | Output Intent 进入生成链 | `UlinCoreKernel.cpp`、`UlinCoreBuiltinIntents.cpp` |
| W6 | P1 | 已完成（核心） | 结构化错误、display、分类型截断上限 | `UlinCoreTypes.*`、`UlinCoreKernel.cpp` |
| W7 | P2 | 已完成（核心） | 常量内联 description 可选，变量 description 必需 | `UlinCoreIntent.*`、`UlinCoreBinding.*` |
| W8 | P0 | 编译成功；待 smoke | 最终链接、启动 smoke、权限回归 | 构建产物 |
| W9 | P1 | 待做 | 真实模型 / UI 端到端矩阵 | UI + 真实模型 |
| W10 | P2 | 部分完成 | 小清理、wire name 回归、JSON5 决策 | 多处 |

来源映射：

```text
W1 / W2 / W5 / W8  新增收尾项
W3 <- T2
W4 <- T3
W6 <- C8
W7 <- C9
W9 <- T1 / T7 / T8 / C7 的端到端部分
W10 <- T4 / T5 / T6 / T9 / T10 的延后清理
```

---

## 3. W1 Agent 调用 Prompt/Skill

### caller

新增调用者元数据：

```json
{"caller": "user"}
{"caller": "agent"}
{"caller": "chain"}
```

- [ ] 当前要求显式写入；当前已按入口推断：`/it` -> user，Agent -> agent。
- [x] `/it` 用户入口允许 `user` 或 `agent`。
- [x] Agent 入口只允许 `agent`；模型伪造 `caller=user` 直接拒绝。
- [x] ChainStep 非空 `caller` 只允许 `chain`；空值按 chain 处理（兼容旧链）。
- [x] 顶层 `/it` / Agent 入口拒绝 `caller=chain`。
- [x] `caller=user` 应用顶层执行规则。
- [x] `caller=agent` 在 `/it` 顶层应用 Agent 内容读取规则。
- [x] `caller=agent` 在 Agent IntentCall 应用内容读取规则。
- [x] `caller=chain` 应用 Chain 步骤规则，不是新的用户/Agent 调用。

### 目标语义

Agent IntentCall 读取 Prompt/Skill，不触发嵌套模型回合。

```text
Prompt-only，无标签       -> prompt
Skill-only，无标签        -> skill
Prompt + Skill，无标签    -> prompt + skill
asPrompt                  -> prompt
asSkill                   -> skill（Agent 内容读取，不需要外部 prompt）
asPrompt + withSkill      -> prompt + skill
withSkill 单独            -> 拒绝
asSkill + withSkill       -> 拒绝
外部 prompt 元数据        -> 拒绝
外部 skill 元数据         -> 拒绝
```

### 约束

- [x] `withSkill` 在所有入口都必须叠加 `asPrompt`，没有 Prompt-only 例外。
- [x] 顶层 `/it` 的 `asSkill` 仍然要求外部 prompt；Agent IntentCall 的 `asSkill` 是内容读取，不需要外部 prompt。
- [x] Agent 调用拒绝外部 `prompt` / `skill` 元数据。
- [x] Agent 调用拒绝 `asSkill + withSkill`、`asPrompt + asSkill`。
- [x] Agent 无标签调用 Prompt+Skill 返回两段内容，不只是 prompt。
- [x] Skill-only 进入 Agent Intent schema。
- [x] Agent 调用 Skill-only 返回 skill 文本，不执行。
- [x] Agent 定义 `Intent` + `save` 允许；定义 `defineOnly` + `save` 允许。
- [x] Agent 执行已有 Intent 时 `save` 仍然拒绝。
- [ ] 内容读取不写入 IntentCall 历史中的孤儿 `IntentResponse`。

### 验收

- [x] Prompt-only / Skill-only / Prompt+Skill 三种 Agent IntentCall 都有内容读取分支。
- [x] `withSkill` 单独在 `/it` 和 Agent IntentCall 两个入口都报错。
- [x] Agent `asSkill` 对 Skill-only 返回 skill。
- [x] Agent 传外部 `prompt` / `skill` 明确报错。
- [x] Agent `Intent` + `save` 能定义；prompt-only 定义执行待 W3。
- [x] `/it` 可以显式 `caller=agent`，得到 Agent 内容读取语义。
- [x] Agent 入口写 `caller=user` 被拒绝。
- [ ] 为上述 Agent 内容读取补独立测试。

### 主要文件

- `source/src/shared/common/agent/ulincore/core/UlinCoreKernel.cpp`
- `source/src/shared/common/agent/ulincore/intent/UlinCoreParser.cpp`
- `source/src/shared/common/agent/ulincore/core/UlinCoreKernel.cpp` 的 `executableIntentSchemas()`

---

## 4. W2 ChainStep metadata 与跳过语义

### 目标

Chain 可以保留 Prompt/Skill step 用于复核和推理，但执行时跳过。

```text
Native/Chain step -> 执行
Prompt/Skill step -> 跳过，不产生 steps.<id> 结果
推理结果         -> 步骤 defVar
```

### ChainStep

增加：

```json
{
  "id": "review",
  "intent": "demo.tone",
  "metadata": {
    "caller": "chain",
    "tags": ["asPrompt", "withSkill"]
  },
  "arguments": {},
  "constraints": {}
}
```

用途：

- `caller=chain` 明确这是链内部步骤，不是新的用户/Agent 调用
- 同一个 Intent 重复出现时，区分它是 `asPrompt` / `asSkill` / `asPrompt + withSkill`
- 复核时知道当时 Agent 看的是 prompt 还是 skill
- 将来让 LLM 或人类参与处理时，有准确的步骤语义

### 执行规则

- [x] ChainStep 的 `metadata.caller` 非空时在链执行时校验，只允许 `chain`。
- [ ] ChainStep 的 `metadata.caller` 变为必填；当前空值仍按链处理。
- [ ] 顶层 `/it` / Agent 入口拒绝 `caller=chain`。
- [x] 带 `asPrompt` / `asSkill` / `withSkill` 的 step 是复核步骤，执行跳过。
- [x] 目标只有 Prompt/Skill 的 step 也是复核步骤，执行跳过。
- [x] 目标 Native/Chain 且没有复核标签时正常执行。
- [x] 跳过步骤不调用模型、不调用 executor，不写入 `scope.steps`。
- [x] 后续 `$ref` 引用被跳过的 step 会因缺少 `scope.steps` 成为悬空引用。
- [x] 全链没有可执行步骤时明确报错：`intent <name> has no executable steps`。
- [x] 变量缺失时返回可读的 `variables` 列表，不用种子值回填。
- [x] 静态/执行前校验能识别带复核标签的 skipped step 被后续引用。
- [x] 执行前预扫描识别 Prompt-only / Skill-only 目标，并拒绝后续 `$ref steps.<skipped>`。

### 未来参与

- [ ] 预留 ChainStep 元数据，用于指定 `agent` / `user` 参与处理复核步骤。
- [ ] 当前不实现参与逻辑；先固定 `caller=chain` 和跳过语义。
- [ ] 参与方式不能改变 `caller=chain` 的入口语义，也不能把跳过步骤伪装成正常 result。

### 生成链

- [x] 生成回合捕获时保留完整 `ChainStep.metadata`，并覆盖 `caller=chain`。
- [ ] 生成阶段可以把 prompt/skill 步骤写进链，但运行阶段跳过。
- [ ] 推理得到的值写成步骤 `defVar`，后续步骤引用 `variables.*`。

### 主要文件

- `source/include/shared/common/agent/ulincore/intent/UlinCoreIntent.h`
- `source/src/shared/common/agent/ulincore/intent/UlinCoreIntent.cpp`
- `source/src/shared/common/agent/ulincore/intent/UlinCoreIntentCaller.cpp`
- `source/src/shared/common/agent/ulincore/intent/UlinCoreBinding.cpp`
- `source/src/shared/common/agent/ulincore/core/UlinCoreKernel.cpp`

---

## 5. W3 Prompt-only 定义后默认执行

### 现象

定义型默认“定义并执行”，但当前只允许 Chain/Native：

```cpp
if (!definition.hasChain() && !definition.hasNative()) {
    error("intent has no executable form; use defineOnly");
}
```

Prompt-only 是合法可执行 Intent，应该能定义后立刻按 prompt 执行。

### 要求

- [x] 可执行判断放宽为 `hasPrompt() || hasChain() || hasNative()`。
- [x] 只有 skill、没有 prompt/chain/native 的定义仍然要求 `defineOnly`。
- [ ] 先校验再 `addIntent`，或失败时回滚（executable 检查已前置，bind 失败仍会写入 store）。
- [x] 定义型执行复用现有 prompt/native/chain 分派。
- [ ] 失败定义不修改 store。

### 验收

- [ ] 只带 `prompt` 的定义型调用，不带 `defineOnly`，一轮内定义并执行。
- [ ] `defineOnly` 仍然只定义、不执行。
- [ ] Chain/Native 定义行为不变。

---

## 6. W4 Parser 与模型 IntentCall 边界统一校验

### 问题

`/it` Parser 和模型 `arguments.__ulincore_meta` 各有一套校验，存在不一致。

### 要求

- [x] 抽一个共享的标签/元数据校验函数 `UlinCoreParser::validateTagSet()`。
- [x] Parser 与 `callIntent()` 都调用它。
- [x] 统一检查未知 tag、重复 tag、互斥 tag、`save` 与执行语义、定义与外部 prompt/skill 覆盖（Agent 侧已补未知/重复/互斥）。
- [x] 加入新规则：`withSkill` 必须 `asPrompt`；Agent 拒绝外部 prompt/skill；Agent 的 `asSkill` 是内容读取。
- [x] 统一校验 `caller`：`/it` 允许 user/agent，Agent 入口只允许 agent，ChainStep 只允许 chain；伪造/错位都拒绝。
- [ ] Parser 不查询 IntentStore；store 相关限制仍由 Kernel 判断。

### 验收

- [ ] 同一非法组合在 `/it` 与 Agent IntentCall 两个入口返回同类错误。
- [x] `asPrompt + asSkill` 被拒绝。
- [x] `asSkill + withSkill` 被拒绝。
- [x] 执行已有 Intent 时 `save` 被拒绝。
- [x] 定义 + 外部 prompt/skill 被拒绝。
- [x] 未知/重复 tag 被拒绝。

---

## 7. W5 Output Intent 进入生成链

`builtin.output` 已实现并通过核心测试：

```json
{
  "id": "render",
  "intent": "output",
  "arguments": {
    "template": [
      "结果：\n",
      { "$ref": "steps.search.data.text" }
    ]
  }
}
```

### output Intent

生成期可以写：

```json
{
  "generationMode": "ruleDependent",
  "output Intent": [
    "找到 ",
    { "$ref": "steps.step_3.data.text" }
  ]
}
```

捕获成功后 Kernel 追加：

```json
{
  "id": "render",
  "intent": "output",
  "metadata": { "caller": "chain" },
  "arguments": {
    "template": [
      "找到 ",
      { "$ref": "steps.step_3.data.text" }
    ]
  }
}
```

### 还差

- [x] 生成期支持 `output Intent`，成功捕获后追加 `intent=output` 的最后一步。
- [ ] 未提供 `output Intent` 时保持原行为，不自动伪装成总结。
- [ ] `generationMode=ruleDependent` 的 output Intent 推荐使用 `$ref`；当前不强制参数化模板里的字面量。
- [ ] 为生成期 output Intent 增加端到端测试。
- [ ] 增加测试：带 output 的 chain 返回拼接后的 content，而不是最后一个 IntentResult 的原始内容。

### 验收

- [ ] 生成一条带 output 的 chain。
- [ ] 用不同输入复用，output 中的 inputs/steps 引用正确。
- [ ] output 的 `data.text` 与 `content` 一致。

---

## 8. W6 结构化错误、display 与截断

### 现状

- `IntentResult::toJson()` 已有 `{ ok, data, error }`
- 截断已有 `truncated` / `originalBytes` / 计数
- 错误仍然没有统一的 `code` / `details`
- UI 还没有统一使用 `display`

### 要求

- [x] 错误统一为结构化 `error`，包含 `code` / `message` / `details`。
- [x] 模型历史和 live 结果使用同一 envelope。
- [x] `IntentResult` 增加 `display` 字段，envelope 可选输出。
- [x] UI 转发使用 `display` 优先；没有 display 时回退 content/error。
- [x] 明确每类结果的体积上限和截断策略：
  - `file` 30000 字符
  - `search` 12000 字符
  - `text` / `list` / `output` 20000 字符
  - `error` 4000 字符
  - 最终都受 `maxIntentResultChars` 上限约束
- [x] 大结果截断后模型能看到 `truncated` / `originalBytes`。

### 验收

- [ ] 大文件、搜索、错误三类结果都有结构化截断。
- [ ] 历史重放与首次调用结构一致。
- [ ] UI 不把 envelope 原样显示给普通用户。

---

## 9. W7 常量 reason / 分类解释

重新定义：

- 常量 description **可选，默认没有**
- 变量 description **必须有**，因为它需要复用
- 括号、`print` 这类语法常量不需要解释
- 删除 `constantReason` 的“所有常量必须有 reason”要求
- `explainConstVar` 改为只约束变量描述，或直接废弃

### 当前状态

- [x] 删除“所有常量必须有 reason”的强制校验。
- [x] 常量改为内联 `{ value, description? }`。
- [x] `$ref constants.name` 自动取 `value`。
- [x] 变量 description 在 `explainConstVar` 下保持必需。
- [x] 删除 `chain.constantReasons` 字段。
- [x] 测试：无描述括号常量可通过；缺变量描述失败。

### 说明

```json
{
  "chain": {
    "constants": {
      "print": { "value": "print" },
      "lparen": { "value": "(" },
      "rparen": { "value": ")" },
      "limit": {
        "value": 10,
        "description": "API 固定上限"
      }
    },
    "variables": [
      {
        "name": "tone",
        "type": "string",
        "description": "根据 prompt/skill 推理出的语气"
      }
    ]
  }
}
```

---

## 10. W8 最终构建、启动与权限回归

用户已确认本轮 Release x64 编译成功。

> 当前 `ULin Hub` 可能是宿主自身，**不要停止运行中的 ULin Hub 进程**。

- [x] 不关闭当前 `ULin Hub`；已构建到独立输出目录验证，产物随后清理。
- [x] 独立输出 Release x64 构建：0 error；只有输出目录斜杠 warning。
- [x] Release x64 编译/链接成功（2026-11-26 用户确认）。
- [ ] 启动新构建，确认不崩溃。
- [ ] 确认 `x64/Release/data/ulincore/intents.json` 没有被错误重建/覆盖。
- [ ] 权限按钮切换 `read-only` / `workspace-write` / `danger-full-access`。
- [ ] 确认 `allowWrites` / `allowFullAccess` 写入 settings 并即时生效。
- [ ] 确认 `commands/execute` 不再报 unsupported。
- [ ] 跑一次 `/it demo.inspect_file`。
- [ ] 跑一次直接 `/it demo.copy`，再跑模型对话，确认 400 孤儿 IntentResponse 历史已修复。

---

## 11. W9 真实模型 / UI 端到端

### 核心场景

| ID | 场景 | 期望 |
|---|---|---|
| V1 | Prompt-only 定义并执行 | 一轮内定义并执行 |
| V2 | 生成型 A/B 参数 | 无 default；steps 使用 `$ref`；B 覆盖 A |
| V3 | 模型 IntentCall 标签冲突 | Kernel 明确报错 |
| V4 | `withSkill` 单独 | `/it` 与 Agent 都拒绝 |
| V5 | Agent Prompt-only | 返回 prompt |
| V6 | Agent Skill-only | 返回 skill |
| V7 | Agent Prompt+Skill | 返回两段内容 |
| V8 | Agent `asSkill` | 返回 skill；不要求外部 prompt |
| V9 | Chain 含 Prompt/Skill step | 执行跳过；variables 生效 |
| V10 | 全链无可执行步骤 | 明确错误 |
| V11 | Output Intent | 返回拼接后的 content |
| V12 | snapshot / ruleDependent / agentDependent | 三档产物形态正确 |
| V13 | `intents.json` 保存/重载 | 不丢字段；旧数据可加载 |

### 真实模型

- [ ] 至少跑一次默认生成。
- [ ] 至少跑一次 `snapshot`。
- [ ] 至少跑一次 `agentDependent`。
- [ ] 至少跑一次带 output 的 chain。
- [ ] 至少跑一次 Agent 读取 skill。
- [ ] 检查模型实际收到的 Intent schema 和历史。

---

## 12. W10 小清理与延后项

### 小清理

- [ ] `runParsed()` 未知 Intent 的 Prompt 分支在 Generation 提前返回后不可达，确认后删除。
- [x] `executableToolSchemas` -> `executableIntentSchemas`；Skill-only 进入 Agent Intent schema。
- [x] `toolContext` -> `intentContext`、`ToolRunnable` -> `IntentCallRunnable`、`toolStarted/toolFinished` -> `intentCallStarted/intentCallFinished`、`m_toolPool` -> `m_intentPool`。
- [ ] `toolThreads` 是否改名 `intentThreads` 需连同 settings 迁移一起确认。
- [ ] `UlinCoreTypes.cpp` 旧字段 `toolCalls` / `toolCallId` / `toolName` 只作 wire/历史兼容，不重新引入 `ToolCall`。
- [ ] `Role::IntentResponse` 映射 wire `tool` 是协议兼容，不产生 `Role::Tool`。
- [ ] wire name 回归：合法名、含点号、`intent_` 前缀、空/非法名。
- [ ] 检查所有源码不再使用 `Recipe` / `Seed` / `IntentStep` / `IntentVariable`。

### 延后项

- [ ] Intent 持久化版本、来源、时间、历史、删除、禁用、锁。
- [ ] 运行时 JSON5 支持决策。
- [ ] `builtin.*` executor / Intent 的内置优先级保护。
- [ ] `genSkill` 质量 rubric。
- [ ] 归档文档清理。

---

## 13. 验证矩阵

| ID | 场景 | 期望 |
|---|---|---|
| V1 | Release x64 构建 | 0 error，warning 可解释 |
| V2 | Prompt-only 定义并执行 | 一轮内完成 |
| V3 | 生成 A/B 参数 | 无 default；`$ref` 生效 |
| V4 | `/it` 标签冲突 | Parser 明确报错 |
| V5 | Agent 标签冲突 | Kernel 明确报错 |
| V6 | 四个 builtin executor | 正常；错误 ID 报未知 |
| V7 | Chain 池引用 | 前序步骤可用；前向引用拒绝 |
| V8 | `asPrompt` / `asSkill` / `withSkill` | 符合 W1 规则 |
| V9 | Prompt/Skill chain step | 跳过；不产生 steps 结果 |
| V10 | Output Intent | 拼接 content 正确 |
| V11 | `intents.json` 保存/重载 | 字段不丢 |
| V12 | DSH `/command` vs `/it` | 分别走 `commands/execute` / `session/prompt` |
| V13 | 禁止项搜索 | 无 `ToolCall` / `ToolResult` / `Role::Tool` / `Recipe` |
| V14 | `caller` 权限 | `/it` user/agent 可用；Agent 伪造 user 被拒绝；ChainStep 只允许 chain |

---

## 14. 构建与运行

```powershell
"C:\Program Files\Microsoft Visual Studio\18\Community\MSBuild\Current\Bin\MSBuild.exe" "source\ULin Hub.vcxproj" /p:Configuration=Release /p:Platform=x64 /m
```

```powershell
x64\Release\ULin Hub.exe
```

不要为了构建停止当前运行中的 `ULin Hub`（它可能是宿主自身）。链接到独立输出目录，或由用户重启后再做 `x64/Release` 链接。

---

## 15. 工作约束

- 不恢复 `ToolCall` / `ToolResult` / `Role::Tool`。
- 不把 `/it` 解析放进 `QmlBridge` 或 `ChatController`。
- 不把 DSH `/command` 与 ULinCore `/it` 混在一起。
- `ChainStep` 只引用 Intent 名，不直接引用 executor。
- `executor` 只接收绑定后的 `QJsonObject`，不解析 `/it`。
- Prompt/Skill 不作为 chain 的执行步骤；执行时跳过。
- 推理值使用步骤 `defVar`，不写死成常量。
- 不覆盖工作区现有未提交改动；修改前先 `git status` / `git diff`。

---

## 16. 变更记录

| 日期 | 变更 |
|---|---|
| 2026-11-25 | 合并两份旧 TODO；只保留收尾项 |
| 2026-11-25 | 加入 Agent Prompt/Skill 内容读取、ChainStep metadata、跳过语义 |
| 2026-11-25 | 加入 Output Intent、权限回归、400 修复、最终构建收尾 |
| 2026-11-25 | 代码已落：ChainStep.metadata、Prompt/Skill step 跳过、withSkill 强制 asPrompt、Agent 内容读取（asSkill/无标签/外部元数据拒绝） |
| 2026-11-25 | 修复 Prompt-only 定义后默认执行；skill-only 无 defineOnly 不再写入 store |
| 2026-11-26 | 落地 caller=user/agent/chain、顶层 caller=agent 内容读取、生成期 output Intent；独立输出构建成功 |
| 2026-11-26 | Agent 未知/重复/互斥 tag 校验；IntentResult error.code/details/display 字段 |
| 2026-11-26 | 共享 `validateTagSet()`；skipped step 静态引用校验；核心 `tool*` 命名清理 |
| 2026-11-26 | 完整捕获 ChainStep.metadata；UI 使用 display 回退；error envelope 字段 |
| 2026-11-26 | 执行前预扫描 Prompt/Skill skipped step；W2 核心完成 |
| 2026-11-26 | 常量改为内联 `{value, description?}`；`constantReason` 废弃，`explainConstVar` 只约束变量描述 |
| 2026-11-26 | 实现 `IntentResult.kind` 与分类型截断上限；W6/W7 核心完成 |
| 2026-11-26 | 用户确认 Release x64 编译成功；补充审查摘要与风险清单 |
