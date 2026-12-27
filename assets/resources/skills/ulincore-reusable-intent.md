---
name: ulincore-reusable-intent
description: Build or generate a reusable ULinCore Intent. Covers constants, variables, output, unified intent tool, JS executor, and generation modes.
---

# 构建可复用 ULinCore Intent

当前请求只是样例。换参数后仍应成立的是 Intent；不成立的是本次输出。

## 1. 常量与变量

```text
随 inputs / 工具结果 / 任务变化 → variable
永远固定                          → constant
```

常量用 `defConst`，变量用 `defVar`。生成期调用工具时写在 `__ulincore_meta`（不要填写 `caller`，由内核确定）；编写完整定义时写在步骤的 `metadata`。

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

- `defConst` 在 step 执行前生效；`defVar` 在 step 执行后生效。
- 名字不能和 inputs / constants / variables 冲突。
- `defVar` 声明的 `variables.*` 与原始步骤结果 `steps.*` 是同级但独立的类型；变量不是某一步结果的别名。生成期或保存后的链复用时，没有现成 `value` 的变量由 filler 根据证据推断产生。
- `source` 说明推断依据：`source.kind = "reasoning"` 按 description 与上下文推理；`source.kind = "step"` 表示以 `source.stepId`（默认当前非 `null` 步骤）的步骤结果作为推断证据。`source.path` 可指明相关字段（如 `{"kind":"step","stepId":"calc","path":"data.value.count"}`），但变量仍然是推断后的值，不等于原始步骤结果。要直接引用原始结果，请使用 `steps.*`。
- `defVar.value` 只是当前生成期样例，保存时删除；要逐字复制输入，引用 `inputs.*` 或在 description 中明确由某个 step 证据推导。
- `write_file` 返回写入状态而不是正文，正文应引用 `inputs.*` 或原始来源。
- `defVar.value` 只是本次样例，落盘时删除。
- reasoning 的 `description` 可用 `{needs:[...],desc:"..."}`；`needs` 可引用 inputs/constants/variables、前序 steps，也可引用当前非 `null` 步骤自身（`steps.<当前stepId>`），因为该步骤成功返回后其结果才用于变量推理。
- 同值常量与 inputs 同名冲突时，只有确定它不随参数变化才写 `forceConst: true`。

错误：把输入的当前值复制成常量。正确：`{ "$ref": "inputs.entry" }`。
错误：把本次结论写死成常量。结论每次都要重新产生，必须是变量。

链步骤结果字段是 `steps.<stepId>.data.<field>`（或 `.content`）；普通 Chat 直接调工具不会解析 `$ref`，要在 Chat 里传字面值。`builtin.js` 的脚本应 `return { value: ... }`，履行结果统一从 `steps.<stepId>.data.value` 取值，例如 `steps.calc.data.value.count`。

### 执行条件 `when`

调用前先判断：下次输入或前一步结果变了，这一步还应该执行吗？

- 仍然要做，只是参数不同：用 `$ref` 传递变化的值，省略 `constraints`。
- 只有某个前提成立才应该做：先取得判断依据，再把 `when` 写在**依赖这个前提的步骤**上。即使本次前提已满足，复用时也需要重新判断。
- 只记录任务真正要求的前提。不要把本次恰好看到的值固定成条件，也不要给每一步机械地加“上一步成功”。

例如，索引含指定标记时才读取详情。先无条件调用 `read_file` 读取索引：

```json
{"stepId":"readIndex","path":{"$ref":"inputs.indexPath"}}
```

确认命中后，再调用 `read_file` 读取详情。在本次调用的 `__ulincore_meta.constraints` 中引用索引正文和输入标记：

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

生成时，独立工具和 `intent` 都支持顶层 `__ulincore_meta` 中的 `defConst`、`defVar`、`constraints`。独立工具直接接收业务参数，`intent` 只把业务参数放进 `arguments`。

编写完整 Intent 时使用 `"chain": [[step, ...]]`，条件写在对应步骤的 `metadata.constraints`。普通 Chat 直接调用工具时省略调用级条件；完整定义还可在有条件的步骤顶层写整数 `onFalse` 分支下标，条件为假时跳到目标分支首步，工作调用与 `__ulincore_meta` 不能携带它。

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
- 执行器在解析步骤参数、调用工具之前按顺序判断，所有条件都成立才执行。复用时任一条件为假，默认停止当前步骤及后续步骤；完整定义在触发步骤顶层写了 `onFalse` 时改为跳到目标分支首步，不返回原链，且只带进入触发步前的作用域。引用或求值错误始终报错，不会按假值跳转。
- 生成时如收到 `condition not met`，该调用未执行。根据已有结果重新判断任务允许的操作，保留必要的前提。若报引用不存在、类型或格式错误，修正引用或比较式后再试。

## 2. 输出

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
- 生成期请主动调用 `output` 完成输出。
- 生成期 `output` 成功调用后立即结束生成：不要再规划后续步骤，也不要再用 `output` 输出 Intent 定义代替任务结果。

## 3. 工作流

1. 读任务，确定 inputs。
2. 调真正需要的工具；在工具参数顶层填写唯一的 `stepId`，如 `{"stepId":"read","path":{"$ref":"inputs.path"}}`。它与 `__ulincore_meta` 同级。若工具已有同名业务参数，改用统一 `intent` 工具，业务值放在 `arguments.stepId`。
3. 固定值写 `defConst`；会变化/可复现的中间值写 `defVar`。
4. 推理结论用 `defVar(source=reasoning)`。
5. `output` 引用步骤和变量。
6. 用同一份工作定义去执行一次，确认结果。

自检：

```text
换参数会变吗？会 → variable
这个结论是本次文件/搜索/推理产物吗？是 → 不能进 defConst
每个 variables.* 都有 defVar 吗？
每个 stepId 唯一吗？
决定是否执行的前提都写在对应步骤上了吗？when 使用的值在执行前都可用吗？
output 引用了任务变量/步骤，而不是只有常量吗？
```

## 4. 常见错误

```text
输入值复制成常量       → use $ref inputs.*
本次结论写进常量       → defVar(source=reasoning)
引用未定义变量         → add defVar on producing step
stepId 重复            → unique id
只调用 output          → at least one work step first
```

## 5. 统一 intent 工具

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

- 优先调用独立工具。没有独立工具或需定义、保存 Intent 时用 `intent`。
- `stepId`、`__ulincore_meta` 与 `name`、`arguments` 同级。`__ulincore_meta.Intent` 携带完整定义，`Intent.name` 必须等于外层 `name`。`tags` 控制履行语义。
- `save` 落盘并供后续轮次/会话使用；不带 `save` 的内联定义只执行本次调用，不进入内存/磁盘 Store，后续不会出现在目录或工具 Schema。`save+defineOnly` 只定义不执行；`save` 不能和执行标签同用。
- 执行期可用 `tags:["getDef"]` 只读取定义；它必须是唯一标签；caller 可以带但不参与语义，其它 metadata 不允许。

## 6. Native JS executor

`builtin.js` 是原生 executor，不是内置 Intent。工作回合不能直接调用它；必须定义 Native Intent：

```json
{
  "name": "my_js",
  "description": "对 args 做纯内存计算",
  "executor": "builtin.js",
  "parameters": [
    { "name": "script", "type": "string", "default": "({ value: { ok: true } })" },
    { "name": "args", "type": "object", "default": {} }
  ]
}
```

- 适合纯内存计算/转换（循环、正则、JSON 映射、算术）。
- 未显式传 `args` 时，executor 会把顶层业务参数（除 script/timeoutMs）放进 `args`。
- 不读写文件、不启动进程、不联网；这些用 `read_file` / `write_file` / `terminal`。
- 需要 full-access。
- 脚本按表达式求值；多语句用 IIFE：`(() => { ...; return value; })()`；顶层 `return` 非法。
- 可复用固定脚本放进 `script` 的 default；履行时传 `{}` 即可。
- 调用方仍可覆盖 `script` 的默认值。
- 脚本按约定返回 `{ value: ... }`：履行结果直接使用这个对象，因此 `data.value` 是脚本的 value，不会变成 `data.value.value`。未带 `value` 的旧脚本由执行器把整个返回值放入 `data.value`（对象、数组、标量都如此）；`content` 是脚本原始返回值的文本表示。
- 生成期定义的辅助 Intent 若被捕获为链步骤，原始定义保存在该步骤的 `metadata.Intent`。重放时以内联定义为准，同名已保存版本不会覆盖它：普通内联调用（如 `tags:["save"]`）按原定义直接执行但不保存；`save` + `defineOnly` 的步骤只把原始定义登记到本次链调用内供后续同名步骤使用，不执行 helper、不保存，也不写入 `intents.json`。

## 7. 生成模式

```text
agentDependent                    先用工具完成工作，最终答复只返回一个与成功操作一致的完整 Intent JSON 对象
agentDependent + rawGen           纯思考 authoring；不带 generateOnly 时生成→执行→失败迭代
agentDependent + rawGen + generateOnly  只生成，不执行、不迭代
genSkill                          必须最终有 skill；prompt 保留用于后续执行
```

`rawGen` 必须配合 agentDependent，与 asPrompt / asSkill / withSkill / Intent 定义 / defineOnly 冲突。
