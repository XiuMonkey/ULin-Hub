# ULinCore 规则依赖与变量产生 TODO

> **已归档（2026-11-30）**：ULinCore 的 Kernel / Runner 拆分已完成；本文件仅保留历史设计记录，不再维护。当前结构见 `../ulincore-map.html`。
>
> 来源：2026-11-26 关于 `generationMode`、`defVar` / `defConst`、`nullIntent`、变量产生策略的讨论。
> 本文件只记录这套计划，不并入 `ULINCORE-CLOSEOUT-TODO.zh-CN.md`。

---

## 1. 目标

把“规则依赖”从单一字符串细化成**生成调用期的规则对象**，并让链里的常量/变量**由步骤自己定义**。

核心目标：

- 生成调用可以传入完整规则 JSON
- 变量和常量不再有链级大块
- 变量由“产出步骤”定义，执行后登记
- 复用时能知道变量从哪来、怎么再产生
- 支持两种变量产生策略：
  - 内联描述
  - 打包上下文推理
- 提供 `null` Intent 作为纯定义/推理步骤

---

## 2. 已定结论

### 2.1 `generationMode` 不落盘

- `generationMode` 只存在于 `/it` 生成调用元数据
- 不写进 `intents.json`
- 不写进 Intent 对象
- 落盘只保留生成结果

### 2.2 `generationMode` 的两种形态

```json
"generationMode": "snapshot"
"generationMode": "ruleDependent"
"generationMode": "agentDependent"
```

以及规则对象：

```json
"generationMode": {
  "requireVariableDescription": true,
  "allowBareLiterals": false
}
```

变量产生方式不再由 `variableProduction` 指定，而由 `defVar.description` 的形态决定。

对象形态就是 `ruleDependent`，不再包：

```json
{
  "type": "ruleDependent",
  "rulesDependent": {...}
}
```

### 2.3 链里不再有全局常量/变量块

目标链结构：

```json
{
  "chain": {
    "steps": []
  }
}
```

不再使用：

```json
"chain": {
  "constants": {},
  "variables": [],
  "steps": []
}
```

常量和变量由步骤 metadata 定义。

### 2.4 常量内联

```json
"defConst": [
  {
    "name": "print",
    "value": "print"
  },
  {
    "name": "maxResults",
    "value": 20,
    "description": "搜索结果上限"
  }
]
```

- `value` 必需
- `description` 可选
- `$ref constants.maxResults` 自动取 `value`
- 括号、`print` 等语法常量不需要 description

### 2.5 变量由步骤定义

```json
"defVar": [
  {
    "name": "article",
    "type": "string",
    "description": [
      "根据主题 ",
      { "$ref": "inputs.topic" },
      " 生成文章"
    ],
    "source": {
      "kind": "step",
      "stepId": "generate"
    }
  }
]
```

- 变量定义跟着产出步骤走
- `defVar` 在该步骤执行后处理
- 变量 description 用于复用
- `defVar.value` 是当前调用的样本值，供生成/预览使用；落盘时删除，保留占位符与 producer 语义\n- `defVar.from` 不支持

### 2.6 `null` Intent

`null` 是空 Intent：

```text
无 prompt
无 skill
无 chain
无 executor
```

只承载：

```json
{
  "id": "reason-tone",
  "intent": "null",
  "metadata": {
    "caller": "chain",
    "defVar": [
      {
        "name": "tone",
        "type": "string",
        "description": "根据文章主题和 demo.style 的规则推理出的语气",
        "source": {
          "kind": "reasoning"
        }
      }
    ]
  }
}
```

执行时：

- 不产生 `IntentResult`
- 只处理 `defVar` / `defConst`
- `defVar.source.kind=reasoning` 的变量靠 description 推理产生
- 不能提供步骤 result 的 `from`

---

## 3. 变量描述形态

不再有 `production.strategy`。变量如何产生，由 `defVar.description` 的形态决定。

### 3.1 description 是数组：内联

```json
{
  "name": "article",
  "type": "string",
  "description": [
    "根据主题 ",
    { "$ref": "inputs.topic" },
    "、语气 ",
    { "$ref": "variables.tone" },
    " 生成文章"
  ],
  "source": {
    "kind": "step",
    "stepId": "generate"
  }
}
```

复用：

- 解析数组模板
- 只把模板中引用到的池值交给 Agent/LLM/人
- 上下文小、可静态校验

### 3.2 description 是对象：显式 needs

```json
{
  "name": "article",
  "type": "string",
  "description": {
    "needs": [
      "inputs.topic",
      "variables.tone"
    ],
    "desc": "根据主题和语气生成文章"
  },
  "source": {
    "kind": "step",
    "stepId": "generate"
  }
}
```

复用：

- 按 `needs` 精确打包上下文
- `desc` 可以是自由描述
- Agent 根据 `desc` 和 `needs` 推断“主题”等隐含概念

### 3.3 description 是字符串：无显式 needs

```json
{
  "name": "tone",
  "type": "string",
  "description": "根据文章主题推理出的语气",
  "source": {
    "kind": "reasoning"
  }
}
```

适合不需要引用具体池值的简单描述。

### 3.4 形态决定策略

```text
description: [ ... $ref ... ]     -> inline
description: { needs, desc }      -> packed / 显式 needs
description: "..."                -> 无 needs 的简单描述
```

不再需要 `production` 字段。

---

## 4. 当前调用 vs 复用

### 4.1 当前调用

变量可以临时赋值：

```json
{
  "name": "article",
  "type": "string",
  "description": "根据主题生成文章",
  "source": { "kind": "step", "stepId": "generate" },
  "value": "本次调用生成的文章"
}
```

或：

```json
{
  "name": "article",
  "type": "string",
  "description": "根据主题生成文章",
  "source": { "kind": "step", "stepId": "generate" },
  "from": { "$ref": "steps.generate.data.text" }
}
```

`value` / `from` 只用于当前调用。

### 4.2 落盘

删除：

```text
value
from
```

保留：

```text
name
type
description
source
```

### 4.3 复用

- 调用方提供变量值：直接使用
- 没有提供，但 `source.kind=step`：可以重新执行 source step
- 没有提供，`source.kind=reasoning`：按 description 让 Agent/LLM/人推理
- 变量没有 `defVar`：校验失败

---

## 5. 规则依赖下的参数限制

当：

```json
"generationMode": {
  "allowBareLiterals": false
}
```

则：

```text
step.arguments 不能直接写裸字符串/数字/布尔
必须使用：
  inputs.*
  constants.*
  variables.*
  或它们的结构组合
```

所有字面量必须先 `defConst`。

所有复用推理值必须先 `defVar`。

### 示例

```json
{
  "id": "render",
  "intent": "output",
  "metadata": {
    "caller": "chain",
    "defConst": [
      { "name": "print", "value": "print" },
      { "name": "lparen", "value": "(" },
      { "name": "rparen", "value": ")" }
    ]
  },
  "arguments": {
    "template": [
      { "$ref": "constants.print" },
      { "$ref": "constants.lparen" },
      { "$ref": "variables.article" },
      { "$ref": "constants.rparen" }
    ]
  }
}
```

---

## 6. 目标链格式

```json
{
  "name": "demo.article",
  "parameters": [
    { "name": "topic", "type": "string" }
  ],
  "chain": {
    "steps": [
      {
        "id": "generate",
        "intent": "demo.generate_article",
        "metadata": {
          "caller": "chain",
          "defVar": [
            {
              "name": "article",
              "type": "string",
              "description": [
                "根据主题 ",
                { "$ref": "inputs.topic" },
                " 生成文章"
              ],
              "source": {
                "kind": "step",
                "stepId": "generate"
              }
            }
          ]
        },
        "arguments": {
          "topic": { "$ref": "inputs.topic" }
        }
      },
      {
        "id": "render",
        "intent": "output",
        "metadata": {
          "caller": "chain",
          "defConst": [
            {
              "name": "prefix",
              "value": "文章：\n"
            }
          ]
        },
        "arguments": {
          "template": [
            { "$ref": "constants.prefix" },
            { "$ref": "variables.article" }
          ]
        }
      }
    ]
  }
}
```

没有：

```text
chain.constants
chain.variables
generationMode
constantReasons
```

---

## 7. 任务

### V1 `generationMode` 对象解析

- [ ] Parser 接受字符串或对象
- [ ] 对象直接作为 `ruleDependent` 规则
- [ ] 支持字段：
  - `requireVariableDescription`
  - `allowBareLiterals`
- [ ] 不落盘
- [ ] 旧字符串 `ruleDependent` 保持默认规则

### V2 删除链级常量/变量块

- [x] `IntentChain.constants` 移除
- [x] `IntentChain.variables` / `ChainVariable` 移除
- [x] `$ref constants.*` / `variables.*` 仍可用
- [x] 旧 `chain.constants` / `chain.variables` 兼容代码已删除；旧字段作为未知字段静默忽略
- [x] 生成器固定值写入步骤 `defConst`，不写 `chain.constants`

### V3 `defConst` / `defVar`

- [x] ChainStep.metadata 支持 `defConst` / `defVar`
- [x] defConst 在步骤参数前登记；defVar 在结果后登记
- [x] 定义按步骤顺序生效
- [x] 先定义后使用
- [x] 重名/与 inputs 冲突报错
- [x] `defVar.value` 当前调用样本值；落盘删除\n- [x] `defVar.from` 不支持

### V4 `null` Intent

- [x] 内置空 Intent `null`
- [x] 允许无 prompt/skill/chain/executor
- [x] 执行只处理 defs，不产生 result
- [x] `source.kind=reasoning`

### V5 变量来源

- [x] `source.kind=step` + `stepId`
- [x] `source.kind=reasoning`
- [x] 使用未定义变量报错
- [x] 错误信息包含 source step
- [ ] 提供重新执行 source step 的入口（暂未自动重跑）
- [x] 不能在后面才“猜”变量来源

### V6 description 形态

- [x] description 数组：解析 `$ref` 内联模板
- [x] description 对象：读取 `needs` / `desc`，校验 needs 路径
- [x] description 字符串：无 needs 的简单描述
- [x] 不再有 `production` / `strategy` / `include`
- [x] 变量级 description 形态落盘，作为复用规则

### V7 严格字面量

- [x] `allowBareLiterals=false` 时拒绝裸值
- [x] 所有字面量必须 defConst
- [x] 所有推理值必须 defVar
- [x] 错误信息指出缺失的 def
- [x] output template 作为展示文本豁免

### V8 复用

- [x] 调用方提供变量
- [x] 未提供时按 source 取步骤结果或明确失败
- [x] 不把当前调用值写入链
- [x] 不把 source step 结果误当常量
- [ ] 自动重新执行 source step

### V9 文档和测试

- [x] 更新字典
- [x] 更新模板
- [x] 落盘 JSON 示例（TODO 内）
- [x] inline 测试
- [x] packed / needs 校验
- [x] null 推理变量测试
- [x] 使用未定义变量测试
- [x] 旧链字段作为未知字段静默忽略的测试

---

## 8. 待确认

- [ ] `defVar.source` 是否必须显式；能否从所在步骤推导
- [ ] `source.stepId` 与 `from` 是否合并
- [ ] `null` Intent 的正式名字是 `null` 还是 `nullIntent`
- [ ] description 对象的 `needs` 是否允许 `steps.*`
- [ ] description 字符串在没有 `needs` 时是否只能用于 reasoning 变量
- [ ] 重新执行 source step 的 API 与失败语义
- [ ] 变量值由调用方提供时是否仍执行 source step
- [ ] `generationMode` 对象缺少字段时的默认值
- [x] 旧链 `constants` / `variables` 不再兼容；加载时作为未知字段忽略

---

## 9. 提示词设计

### 9.1 当前提示词系统

当前有三层：

```text
设置里的 systemPrompt
+ 已保存 Intent 目录
+ executableIntentSchemas 工具 schema
+ 用户消息/历史
```

`runAgentAuthoring()` 使用硬编码的 system prompt，要求模型返回完整 Intent JSON。

`runSkillAuthoring()` 使用另一个硬编码 prompt，只返回 skill 文本。

`runGeneration()` 走普通 `runPromptText()`，不注入生成规则。

`__ulincore_meta` 已经存在于工具 schema，但描述只提 tags/Intent，没有提
`defConst` / `defVar` / `caller`。

### 9.2 当前问题

- 作者化 prompt 仍是旧结构：`chain = { constants, variables, steps }`
- 没有 `defConst` / `defVar`
- 没有 `null`
- 没有 description 的三种形态
- 没有 `allowBareLiterals`
- 没有 `generationMode` 规则对象
- 没有告诉模型“变量在产出步骤之后定义”
- seed/ruleDependent 的普通工具回合没有定义指令

### 9.3 作者化 system prompt 草案

```text
You author exactly one complete ULinCore Intent as JSON.

Return ONLY one JSON object. No markdown.

Top-level fields:
name, description, parameters, prompt, skill, chain, executor.
Do not return generationMode, caller, tags, or generation rules.

chain must be:
{ "steps": [ ... ] }

Do not use chain.constants or chain.variables.

Each step:
{
  "id": string,
  "intent": string,
  "arguments": object,
  "metadata": {
    "caller": "chain",
    "defConst": [...],
    "defVar": [...]
  },
  "constraints": { "when": [...], "because": string }
}

metadata.caller must be "chain".

defConst item:
{ "name": string, "value": any, "description": optional string }

defVar item:
{
  "name": string,
  "type": string,
  "description": string | template | { "needs": [...], "desc": string },
  "source": {
    "kind": "step" | "reasoning",
    "stepId": optional string
  }
}

Variables are produced by the step that creates them.
Put defVar on the producing step itself; omit source.stepId for the current step result.
Never declare all variables at the beginning.

null step:
{ "id": ..., "intent": "null", "metadata": { "caller": "chain", "defVar": [...] } }
null is only for reasoning variables with source.kind=reasoning.

references are only:
{"$ref":"inputs.name"}
{"$ref":"constants.name"}
{"$ref":"variables.name"}
{"$ref":"steps.id.data..."}

If rules.allowBareLiterals is false:
- no raw literals in step.arguments
- every literal must be defined by defConst
- every reusable reasoning value must be defined by defVar

The final output should use an output step with a template.

Existing intents:
<insert catalog>

Builtin executors:
builtin.read_file, builtin.list_dir, builtin.write_file,
builtin.search_text, builtin.output
```

### 9.4 生成回合 system prompt 草案

```text
You are executing a ULinCore generation turn.

Use tools with concrete values for this execution.

When a value must be reusable:
- fixed literals: defConst on the step
- step-produced values: defVar on that same step; omit source.stepId
- reasoning-only values: null step with source.kind=reasoning
- do not put definitions at the beginning
- descriptions must explain how to reproduce the variable at reuse

A step-produced variable:
{
  "metadata": {
    "caller": "chain",
    "defVar": [{
      "name": "...",
      "type": "...",
      "description": "...",
      "source": {"kind":"step"}
    }]
  }
}

If the value cannot be reused as a fixed literal, it must be a variable,
not a constant.

Use description templates with $ref for inline dependencies.
Use { "needs": [...], "desc": "..." } when explicit context is required.

Finish by calling output yourself.
```

### 9.5 需要改的提示词位置

#### 9.5.1 当前未覆盖的提示词

这些位置目前都没有新规则：

- [ ] `UlinCoreSettings` 默认 `systemPrompt`
- [ ] `UlinCoreMasterAgent` 的两处 fallback `systemPrompt`
- [ ] `runAgentAuthoring()` 的硬编码 system prompt
- [ ] `runSkillAuthoring()` 的硬编码 prompt
- [ ] `runGeneration()` / `runPromptText()` 的生成期附加提示
- [ ] `startStep()` 的 system prompt 追加规则（仅生成回合）
- [ ] `startStep()` 的 `Saved intents` 提示仍只讲 `$ref inputs.*`
- [ ] `UlinCoreModelProtocol::metadataSchema()` 的 description
- [ ] `metadataSchema()` 的 properties：`defConst` / `defVar` / `caller` / `output Intent`
- [ ] 工具 schema 的 `null` Intent
- [ ] `IntentStore::catalogText()` 的能力标签（缺 `null`、defs 信息）
- [ ] `null` / `output` 的 tool description
- [ ] 生成期规则对象的 user message 注入
- [ ] `output Intent` 的 user message 注入
- [ ] 校验失败后的 repair prompt
- [ ] Agent 内容读取标签说明：`asPrompt` / `asSkill` / `withSkill`
- [ ] Agent 定义/保存标签说明：`Intent` / `save` / `defineOnly`
- [ ] `withSkill` 必须 `asPrompt` 的提示
- [ ] `snapshot` / `agentDependent` 不需要规则对象的提示
- [ ] 字典与模板中的提示词说明

#### 9.5.2 提示词分层

```text
基础 systemPrompt
  + 生成规则 / 作者化规则（强制追加，不能靠 settings）
  + 已保存 Intent 目录
  + 工具 schema（含 metadata）
  + 规则对象 JSON
  + output Intent
  + 用户目标
```

#### 9.5.3 关键原则

- `systemPrompt` 可以被用户覆盖，但生成规则必须由 Kernel 追加
- 工具 schema 的 description 也是提示词
- `metadataSchema` 必须显式列出 defs/caller，不能只靠 `additionalProperties`
- 校验失败后的错误信息应告诉模型下一步怎么修
- 普通工具回合和作者化回合必须用不同的提示词

### 9.6 关键限制

prompt 不能只靠自然语言“请定义变量”：

- Kernel 必须做静态校验
- prompt 只负责让模型少犯错
- 真正的拒绝必须来自 `validateTagSet` / chain 校验 / defs 作用域校验

### 9.7 按生成策略分提示词

提示词不能只有一套，应按 `generationMode` 分策略。

| 模式 | 提示词策略 | 内容 |
|---|---|---|
| `snapshot` | 最简 | 执行任务、使用工具；不要求 defs、不要求 Intent 作者化 |
| `ruleDependent`（字符串） | 基础规则 | 普通工具回合 + 默认规则；提示“生成结果会被捕获” |
| `ruleDependent`（对象） | 规则驱动 | 只注入本次启用的规则片段 |
| `agentDependent` | 作者化 | 说明目标 + 返回完整 Intent；不进入 seed 工具循环 |

#### snapshot

```text
Execute the task with tools.
The current tool calls will be captured as a snapshot chain.
No defVar / defConst / Intent authoring is required.
```

不要在 snapshot 提示词里提：

- defVar
- defConst
- allowBareLiterals
- null
- output Intent

否则模型会做多余的事。

#### ruleDependent 字符串

```text
Execute the task with tools.
The result will be captured as a rule-dependent chain.
Use $ref inputs.* when a value comes from a parameter.
```

#### ruleDependent 对象

提示词由规则对象动态拼装，不是写死长提示。

例如：

```json
"generationMode": {
  "requireVariableDescription": true,
  "allowBareLiterals": false
}
```

只注入：

```text
Variables must have descriptions.
Do not use bare literals in step.arguments.
Every literal must be defined by defConst.
Every reusable reasoning value must be defined by defVar.
```

如果某个规则没开，就不应该出现对应段落。

#### agentDependent

```text
You author one complete ULinCore Intent.
Return only the Intent JSON.
Use the response schema for field structure.
Do not execute tools.
```

作者化不需要工具循环提示；需要：

- 目标
- 参数
- 可用 Intent
- 完整 Intent schema
- defVar / defConst 规则
- 不落盘 generationMode

### 9.8 规则驱动提示词片段

规则依赖的提示词应该由片段组成：

```text
base
+ allowBareLiterals=false ?
    "no bare literals; use defConst"
+ requireVariableDescription=true ?
    "every defVar needs description"
+ description shape = array ?
    "description is a $ref template"
+ description shape = object ?
    "description uses needs/desc"
+ output Intent ?
    "final step must be output with template"
```

规则对象是提示词的输入，不是提示词的复制品。

### 9.9 验收

- [ ] snapshot 提示词不出现 defVar / defConst / allowBareLiterals
- [ ] ruleDependent 字符串使用基础提示词
- [ ] ruleDependent 对象只出现已启用规则的片段
- [ ] agentDependent 使用作者化提示词，不进入工具循环
- [ ] 作者化返回的 Intent 不含 chain.constants / chain.variables
- [ ] 变量定义出现在产出步骤之后
- [ ] 所有 step.arguments 无裸字面量（allowBareLiterals=false）
- [ ] description 数组/对象/字符串三种形态都能解析
- [ ] null 步骤能产生 reasoning 变量
- [ ] 生成回合能通过 null 记录 defs
- [ ] 后续使用未定义变量会被拒绝

---

## 10. 系统提示词模块

### 10.0 实现进度

- [x] 新增 `UlinCorePromptContract.h`
- [x] 新增 `UlinCorePromptBuilder.h/.cpp`
- [x] 加入 `ULin Hub.vcxproj`
- [x] `startStep()` / `runAgentAuthoring()` / `runSkillAuthoring()` 改走 Builder
- [x] MasterAgent / Settings 默认 systemPrompt 改走 Builder
- [x] `generationMode` 对象解析为 `generationRules`
- [x] Protocol metadata schema 增加 caller/defConst/defVar
- [x] 内置 `null` Intent 与 `[null]` 目录标签
- [x] `temp/ulincore_prompt_test.cpp` 验证 snapshot / rule / authoring
- [x] defConst / defVar 步骤级解析并入作用域
- [x] defConst 在步骤参数前登记；defVar 在结果后登记
- [x] null 步骤执行时应用 defs
- [x] `allowBareLiterals=false` 基础校验
- [x] `defVar.value` 当前调用样本值，落盘剥离；`from` 不支持
- [x] 生成器把固定值写入步骤 `defConst`，不再写 `chain.constants`
- [x] `description` 数组/对象/字符串形态与 `needs` 路径校验
- [x] `defVar.source.kind=step/reasoning` 校验
- [x] 未解析变量错误包含 source step
- [x] chain 结构体字段完全删除；旧链字段不再兼容
- [x] 生成器固定值写入步骤 `defConst`
- [ ] source step 自动重新执行入口（后续增强，不影响当前 source/失败语义）
- [x] Release x64 链接到 `temp/ulin-build`（0 error；未启动新实例）

### 10.1 目标

所有实际运行时的 system prompt 必须经过同一个模块生成，不能散落在 Kernel 里。

```text
UlinCorePromptBuilder
```

模块负责：

- 按阶段选择策略
- 拼接用户 systemPrompt
- 追加强制 Intent 规则
- 按 generationMode / rules 生成片段
- 拼接 Intent 目录
- 提供默认 systemPrompt
- 生成修复提示

### 10.2 模块位置

建议：

```text
include/shared/common/agent/ulincore/prompt/UlinCorePromptBuilder.h
src/shared/common/agent/ulincore/prompt/UlinCorePromptBuilder.cpp
```

如果暂时不想加文件，也可以先放在：

```text
intent/UlinCorePromptBuilder.*
```

但它是独立职责，最终应单独目录。

### 10.3 API 草案

```cpp
enum class PromptPhase {
    Chat,
    Generation,
    Authoring,
    SkillAuthoring
};

struct PromptContext {
    PromptPhase phase = PromptPhase::Chat;
    QString baseSystemPrompt;   // 用户设置，可为空
    QString generationMode;     // snapshot / ruleDependent / agentDependent
    QJsonObject rules;          // generationMode 对象里的规则
    QString intentCatalog;      // IntentStore::catalogText()
    bool hasOutputTemplate = false;
    bool agentContentRead = false;
};

class UlinCorePromptBuilder
{
public:
    static QString buildSystemPrompt(const PromptContext& context);
    static QString buildRuleFragments(const QJsonObject& rules);
    static QString buildRepairHint(const QString& validationError);
    static QString defaultSystemPrompt();
};
```

### 10.4 阶段策略

| 阶段 | 策略 |
|---|---|
| Chat | 基础提示 + Intent 目录 + `$ref` 提示 |
| Generation / snapshot | 极简：执行任务、捕获链；不提 defs |
| Generation / ruleDependent | 基础规则 + 已启用规则片段 |
| Authoring / agentDependent | 作者化提示 + 完整 Intent schema |
| SkillAuthoring | 只写 skill 文本 |

### 10.5 调用点改造

- [x] `UlinCoreKernel::startStep()`
- [x] `UlinCoreKernel::runPromptText()`（走 `startStep()`）
- [x] `UlinCoreKernel::runGeneration()`（规则对象已接入）
- [x] `UlinCoreKernel::runAgentAuthoring()`
- [x] `UlinCoreKernel::runSkillAuthoring()`
- [x] `UlinCoreMasterAgent` 的 fallback systemPrompt
- [x] `UlinCoreSettings` 的默认 systemPrompt

改造后：

```text
Kernel 不再出现硬编码 prompt 字符串
所有 systemPrompt 都从 UlinCorePromptBuilder 取
```

### 10.6 规则片段

只拼接已启用的规则：

```text
base
+ allowBareLiterals=false
    no bare literals / use defConst
+ requireVariableDescription=true
    every defVar needs description
+ description 是数组
    description is a $ref template
+ description 是对象
    description uses needs/desc
+ output Intent 存在
    final step must use output
```

不要生成未启用规则的文字。

### 10.7 用户提示词边界

- 用户 systemPrompt 只能作为 `baseSystemPrompt`
- 强制规则由 Builder 追加，不能被用户设置覆盖
- Authoring 阶段可以忽略用户 systemPrompt，使用作者化固定提示
- SkillAuthoring 使用独立固定提示

### 10.8 修复提示

校验失败时，Builder 生成：

```text
Your generated Intent violated: ...
Fix: ...
```

例如：

```text
allowBareLiterals=false: step render has a raw literal.
Define it with defConst and reference it with $ref constants.name.
```

修复提示不是 system prompt，而是工具错误内容的一部分；但它也应该由同一个模块维护。

### 10.9 验收

- [x] Kernel 中不再有硬编码 system prompt
- [x] snapshot 不出现 defVar / defConst 说明
- [x] ruleDependent 只出现启用规则的片段
- [x] agentDependent 使用作者化 prompt
- [x] 用户 systemPrompt 作为 base，强制规则由 Builder 追加
- [x] 新增 `temp/ulincore_prompt_test.cpp` 覆盖 snapshot / rule / authoring
- [x] prompt 变更只改 Builder，不改调用点

### 10.10 与协议层的交接

PromptBuilder 和 `UlinCoreModelProtocol` 不能各写一套字段和规则。

#### 职责划分

| 内容 | 归属 |
|---|---|
| system prompt 正文 | PromptBuilder |
| 生成阶段/模式说明 | PromptBuilder |
| 规则片段 | PromptBuilder |
| 修复提示 | PromptBuilder |
| 工具函数名、wire name | Protocol |
| 工具 JSON Schema | Protocol |
| `__ulincore_meta` 结构 | Protocol |
| `metadata` 字段类型/必填/枚举 | Protocol |
| Intent 的 description / catalog | IntentStore，Protocol 放 schema，Builder 拼接 |
| 字段名/模式名/规则名常量 | 共享 Contract |
| `generationMode` 对象 | Parser/Kernel，Builder 读规则 |
| `output Intent` | Kernel/Parser，不进工具 schema |
| `caller` | Kernel 注入/校验，不要求模型填写 |

#### 共享 Contract

建议新增：

```text
UlinCorePromptContract.h
```

只放常量和结构，不放 Qt 逻辑：

```cpp
namespace UlinCore::PromptContract
{
    constexpr auto kMetadataKey = "__ulincore_meta";
    constexpr auto kCaller = "caller";
    constexpr auto kDefConst = "defConst";
    constexpr auto kDefVar = "defVar";
    constexpr auto kOutputTemplate = "output Intent";

    enum class Phase { Chat, Generation, Authoring, SkillAuthoring };
    enum class GenerationMode { Snapshot, RuleDependent, AgentDependent };
}
```

PromptBuilder 和 Protocol 都 include 它。

#### 工具 schema 必须覆盖的字段

- [x] `caller`
- [x] `tags`
- [x] `Intent`
- [x] `defConst`
- [x] `defVar`
- [x] `null` Intent
- [x] `output` Intent
- [x] `generationMode` 不进入工具字段，只作为 `/it` 调用元数据

#### 提示词必须说明的内容

- [x] 什么时候用 `defConst`
- [x] 什么时候用 `defVar`
- [x] `defVar` 必须在产出步骤之后
- [x] `description` 的数组/对象/字符串形态
- [x] `source.kind=step` / `reasoning`
- [x] `allowBareLiterals=false`
- [x] `null` 的语义
- [x] `output Intent` 的最终输出
- [x] Agent 的 `asPrompt` / `asSkill` / `withSkill`
- [x] Agent 定义 + `save`
- [x] `withSkill` 必须 `asPrompt`

#### 交接验收

- [ ] PromptBuilder 提到的字段在 Protocol schema 中都有
- [ ] Protocol schema 中的字段在 PromptBuilder 中有语义说明
- [ ] `metadataSchema` 的 description 不再是旧的 tags/Intent 文案
- [ ] `null` / `output` 的 tool description 与 Builder 规则一致
- [ ] 不出现“提示词要求 X，schema 不接收 X”
- [ ] 不出现“schema 允许 Y，提示词从不解释 Y”
- [ ] 增加契约测试：字段名/模式名/规则名一致性

---

## 11. 变更记录

| 日期 | 变更 |
|---|---|
| 2026-11-26 | 新增 PromptContract / PromptBuilder；所有 systemPrompt 调用点接入 |
| 2026-11-26 | 增加 snapshot / ruleDependent / authoring / skill 策略提示 |
| 2026-11-26 | `generationMode` 对象解析为 `generationRules`；不落盘 |
| 2026-11-26 | Protocol metadata schema 增加 caller/defConst/defVar；增加 `null` 内置 Intent |
| 2026-11-26 | PromptBuilder 与 Protocol 交接矩阵、共享 Contract、验收项 |
| 2026-11-26 | 删除链级 constants/variables/ChainVariable；旧链兼容代码全部删除 |
| 2026-11-26 | defConst 参数前登记 / defVar 结果后登记；description needs/source 校验 |
| 2026-11-26 | 生成器固定值改为步骤 defConst；新增旧链负向与 bare literal 测试 |
| 2026-11-26 | 删除旧 toolCalls/toolCallId/toolName 和旧 model settings 兼容 |
| 2026-11-26 | 新增复杂工程示例 JSON / JSON5 / Markdown，并实际跑通 eng.inspect、eng.reason |
| 2026-11-26 | Prompt / parser / output / examples 测试通过；Release x64 链接到 temp/ulin-build |

---

## 12. Agent 占位符与复用期推理

### 12.1 当前状态

当前复用时**没有触发 Agent 思考**。

执行期只做：

```text
绑定 inputs
应用 defConst
应用 defVar
  1. value
  2. from
  3. bound 调用方提供
  4. source.step 的已执行结果
缺值 -> unresolved variable 错误
执行步骤
```

不会调用模型。

Prompt / Skill 链步骤在执行时仍然跳过，不会产生嵌套模型回合。

因此：

```text
source.kind=reasoning 只是声明，不是运行时推理入口
```

### 12.2 不再需要 `&agent` 占位符

Agent 直接调用 `output` Intent 并自己写 `template`。

`template` 由 Agent 组合：

```json
"template": [
  "审计结论：\n",
  { "$ref": "steps.step_1.data.text" },
  "\n目录：\n",
  { "$ref": "steps.list.data.text" }
]
```

规则：

```text
字符串 = 展示文本
$ref   = inputs / constants / variables / steps
不能用 &agent
```

不再有 `&agent` 占位符，也不需要占位符解析。

### 12.3 真正产生新内容需要 defVar

如果 Agent 需要写出一段新的审计结论，不是选引用，而是产生值：

```json
{
  "name": "audit_conclusion",
  "type": "string",
  "description": {
    "needs": ["steps.step_1", "steps.step_3"],
    "desc": "根据读取内容和搜索结果写出审计结论"
  },
  "source": {
    "kind": "agent"
  }
}
```

这需要新增：

```text
source.kind=agent
```

以及执行期的 Agent 变量解析器。

### 12.5 任务

- [x] 不再使用 `&agent` 占位符；Agent 直接调用 output
- [x] `output.template` 只允许字符串和 `$ref`
- [x] 删除 `outputTemplate` 自动追加
- [ ] 新增 `defVar.source.kind=agent`
- [ ] 执行期 Agent 变量解析器
- [ ] 防止链内 Agent 调用无限递归
- [ ] Agent 调用预算/超时
- [ ] 失败时明确报 unresolved agent variable

### 12.6 边界

```text
Agent 调用 output = 组合已有字符串和 $ref
defVar.source.kind=agent = 产生新值
```

两者不能混为一谈。

---

## 13. 生成期实时作用域

### 13.1 已实现

生成期现在有实时 scope：

```text
inputs
constants（本步骤 defConst）
variables（前序步骤 defVar）
```

每次工具调用：

```text
apply defConst
-> resolveArguments($ref)
-> execute
-> apply defVar（当前步骤结果）
```

因此 Agent 生成期可以写：

```json
"path": { "$ref": "inputs.entry" }
```

工具实际收到的是解析后的路径。

`output` 调用里的：

```json
{ "$ref": "variables.read_content" }
```

也会在生成期解析，不会再把 `$ref` 原样打印。

### 13.2 严格模式

`allowBareLiterals=false` 时：

- 非 output 工具调用不能有裸字面量
- 必须使用 `$ref` 或本步骤 `defConst`
- 裸字面量直接失败，不会偷偷执行

### 13.3 限制

生成期工具调用可以自带：

```json
"metadata": {
  "stepId": "read"
}
```

`stepId` 由 Agent 自己填写，Kernel 用它：

- 作为最终的 ChainStep.id
- 写入生成期 scope.steps
- 允许后续 `$ref steps.read.data.text`
- 允许 `defVar.source.stepId="read"`

如果 Agent 没填 `stepId`，Kernel 仍回退到 `step_1`，但生成期无法用 `steps.*` 引用它，因为 Agent 不知道自动 id。

所以生成期要引用步骤结果时：

```text
metadata.stepId = "read"
-> $ref steps.read...
```

`defVar.source.kind=reasoning` 仍只是声明；生成期没有模型内嵌推理变量解析。

---

## 14. 生成期参数契约修正

### 14.1 不再渲染 Goal

生成期不把 prompt 里的 `$ref` 渲染成值。

模型看到：

```text
Goal template:
["读取文件 ",{"$ref":"inputs.entry"},...]

Generation inputs:
{"root":"...","entry":"..."}
```

这样模型能看到 `inputs.entry` 这个名字，而不是只看到一个具体路径。

### 14.2 工具 schema 允许 $ref

生成期工具 schema 的每个参数现在是：

```text
anyOf:
  原类型
  { "$ref": string }
```

之前 schema 只写 `type:string`，模型按 schema 填字面量是“合法”的；系统提示却要求 `$ref`，两者冲突。

现在生成期 schema、Goal template、inputs 映射和系统提示一致。

### 14.3 输入优先级：不静默归一化

裸字面量不会被偷偷替换成 `$ref`。

第一次写：

```json
"path": "C:/.../intent.json5"
```

会失败：

```text
bare literal at read_file.path; use $ref inputs.entry or defConst
```

Agent 必须自己改成：

```json
"path": { "$ref": "inputs.entry" }
```

### 14.4 重名常量需要显式 override

如果确实需要一个和参数同名的常量（例如参数叫“我们”，但另一个地方也需要常量“我们”），第一次会被拒绝：

```text
defConst 我们 collides with inputs.我们; use $ref inputs.我们,
or add "forceConst": true to intentionally define a separate constant
```

Agent 第二次必须显式写：

```json
{
  "name": "我们",
  "value": "我们",
  "forceConst": true
}
```

才允许创建独立常量。

`forceConst` 的语义：

```text
这个常量是固定值，不随同名/同值参数变化
```

它不是绕过 input 校验的开关。如果值应该跟着参数变化，必须用 `$ref inputs.name`。

不允许第一次就静默成功，也不允许自动把参数值改成常量。

### 14.5 错误可操作

裸字面量错误包含具体路径：

```text
bare literal at read_file.path; use $ref or defConst
```

重复常量：

```text
defConst intentPath already exists with a different value
```

### 14.6 熔断

连续三次相同工具错误，或本回合累计 6 次工具失败，直接失败：

```text
too many tool failures (last: ...)
```

不再把 `maxSteps` 全部耗在同一个错误上。

默认 `maxSteps` 提高到 48。

### 14.7 静态输出拒绝

ruleDependent 生成结果必须：

- 至少有一个成功的工作步骤（非 output / 非 null）
- 有 output 步骤
- output.template 至少引用一个 `steps.*` 或 `variables.*`

否则拒绝：

```text
generated output must reference steps.* or variables.*
```

这样模型不能把整段答案写进 defConst 再伪装成 output。

### 14.8 仍然存在的问题

- 模型可能仍然先尝试字面量
- 但会收到带路径的错误
- 输入值不能再用 defConst 复制
- 相同错误三次会停止
- 生成期 `steps.*` 需要 Agent 自己给 `metadata.stepId`
