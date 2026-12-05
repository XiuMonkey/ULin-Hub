---
name: ulincore-reusable-intent
description: Use when authoring or generating a reusable ULinCore Intent. Defines when a value must be a constant, when it must be a variable, how variables are produced, and how output must consume them.
---

# 构建可复用 ULinCore Intent

## 0. 目标

你不是在回答一次问题，而是在构建一个以后会被反复调用的任务。

当前输入只是第一组样例：

```text
entry = 当前文件
root  = 当前目录
topic = 当前主题
needle = 当前关键词
```

以后调用时这些值可能不同，所以：

```text
会随参数/当前任务变化的 -> variable
永远不变的             -> constant
```

---

## 1. 常量

常量是固定值。

它满足：

- 不随 inputs 变化
- 不随工具结果变化
- 换一次任务也不需要重新生成
- 只是语法、标签、固定策略、固定文案

### 常量例子

```json
{ "name": "lparen", "value": "(" }
{ "name": "print", "value": "print" }
{ "name": "sectionRead", "value": "一、读取文件" }
{ "name": "maxBytes", "value": 65536 }
{ "name": "maxResults", "value": 50 }
{ "name": "caseSensitive", "value": false }
{ "name": "separator", "value": "\n\n" }
```

这些可以写成：

```json
{
  "name": "maxResults",
  "value": 50
}
```

然后：

```json
{ "$ref": "constants.maxResults" }
```

### 特殊：同名常量

如果某个固定词和参数同名，但它的语义不是参数，例如参数叫“我们”，另一个固定文案也叫“我们”：

```json
{
  "name": "我们",
  "value": "我们",
  "forceConst": true
}
```

第一次不带 `forceConst` 会被拒绝，并提示：

```text
use $ref inputs.我们 if this value must follow the parameter,
or add "forceConst": true if it is an independent fixed constant
```

只有确定这个常量不能随参数变化，才加 `forceConst: true`。

---

## 2. 变量

变量是随任务变化、需要重新产生的值。

只要一个值**可能**因为参数、文件内容、目录内容、搜索结果、主题变化，它就应该定义为变量。

不要因为“当前这次算出来了”就把它变成常量。

### 变量例子

- 文件摘要
- 审计结论
- 风险判断
- 建议
- 语气
- 选中的文件/目录
- 搜索结果数量
- 过滤后的列表
- 根据工具结果写出的分析
- 当前任务的最终回答

### 正确：步骤结果变量

```json
{
  "id": "read-entry",
  "intent": "read_file",
  "metadata": {
    "caller": "chain",
    "stepId": "read-entry",
    "defVar": [
      {
        "name": "fileContent",
        "type": "string",
        "description": "读取 entry 得到的正文；复用时重新读取 inputs.entry",
        "source": { "kind": "step" }
      }
    ]
  },
  "arguments": {
    "path": { "$ref": "inputs.entry" }
  }
}
```

`defVar.value` 是当前调用的样本值，只用于生成期预览；落盘时删除。变量本身仍是占位符，复用时必须由步骤结果或运行时推理重新产生。

`defVar.from` 不支持。

### 正确：推理变量

```json
{
  "id": "audit-notes",
  "intent": "null",
  "metadata": {
    "caller": "chain",
    "stepId": "audit-notes",
    "defVar": [
      {
        "name": "auditNotes",
        "type": "string",
        "description": {
          "needs": [
            "variables.fileContent",
            "steps.list-root.data.text",
            "steps.search-needle.data.text",
            "inputs.topic"
          ],
          "desc": "根据文件内容、目录、搜索结果和主题重新生成审计结论"
        },
        "source": { "kind": "reasoning" }
      }
    ]
  }
}
```

### 错误：结论写成常量

```json
{
  "name": "auditConclusion",
  "value": "本项目结构清晰，规则一致..."
}
```

这是错误的。

因为换一个 entry/root/topic 后，结论应该变化。

---

## 3. 输出

`output` 是最终模板。

- 标题、分隔符、固定标签可以是常量
- 文件内容、目录内容、搜索结果、结论必须是变量或步骤引用
- 不能把当前任务的整段分析写进常量再输出

### 正确

```json
{
  "intent": "output",
  "arguments": {
    "template": [
      { "$ref": "constants.headerAudit" },
      { "$ref": "variables.auditNotes" },
      { "$ref": "constants.separator" },
      { "$ref": "variables.fileContent" }
    ]
  }
}
```

### 错误

```json
{
  "template": [
    "审计结论：",
    { "$ref": "constants.auditConclusion" }
  ]
}
```

如果 `auditConclusion` 是当前文件的分析结果，它必须是变量。

---

## 4. 工作流程

1. 读任务，确定哪些是 inputs
2. 调用真正需要的工具
3. 每个工具调用给一个唯一 `metadata.stepId`
4. 固定值用 `defConst`
5. 工具直接产出、可能变化的中间值用 `defVar`（source=step）
6. 需要综合推理的结论用 `defVar`（source=reasoning）
7. 用 `output` 引用这些变量和步骤结果
8. 自检

### 自检

```text
1. 这个值换一个 input 会变吗？
   会 -> variable
   不会 -> constant

2. 这个结论是不是当前文件/目录/搜索的产物？
   是 -> 不能写进 defConst

3. 每个 variables.* 是否先有 defVar？

4. 每个 stepId 是否唯一？

5. output 是否引用了任务变量，而不是只有常量？

6. 是否有工具结果只读不用？
   如果这个工具是证据来源，应该被输出或变量引用。
```

---

## 5. 常见错误

### 错误 1：把输入值复制成常量

```json
{ "name": "entryPath", "value": "C:/.../intent.json5" }
```

错误提示：

```text
use $ref inputs.entry
```

除非它确实是独立固定常量，才用：

```json
"forceConst": true
```

### 错误 2：把结论写进常量

```json
{ "name": "conclusion", "value": "整体结构一致..." }
```

换 entry 后不会变，复用时错误。

### 错误 3：引用未定义变量

```text
variable not defined: variables.auditNotes
```

先在该步骤：

```json
"defVar": [{ "name": "auditNotes", ... }]
```

再引用。

### 错误 4：stepId 重复

```text
duplicate agent stepId: read-entry
```

每个步骤用不同 id。

### 错误 5：只调用 output

```text
output requires at least one successful work step
```

先执行真正的工作。

---

## 6. 一句话判断

```text
换一个参数，它是否可能需要不同结果？
  是 -> variable
  否 -> constant
```

---

## 7. 统一 `intent` 工具（模型侧入口）

`/it <name> {arguments} -> {metadata}` 在模型侧映射为一个工具：

```json
{
  "name": "intent",
  "arguments": {
    "name": "intent_name",
    "arguments": { "path": "src" },
    "__ulincore_meta": {
      "tags": ["save"],
      "Intent": { "name": "intent_name", "description": "...", "parameters": [] }
    }
  }
}
```

规则：

1. 已有独立工具时，优先调用独立工具；它自带参数 schema。
2. Intent 没有独立工具、或需要定义/保存新 Intent 时，才用 `intent`。
3. `metadata.Intent` 是完整 Intent 定义，`Intent.name` 必须与 `name` 一致。
4. `tags` 决定语义：
   - `save`：保存定义；
   - `save` + `defineOnly`：只定义，不执行；
   - 执行 tag（`asPrompt` / `asSkill` / `withSkill`）不能和 `save` 混用。
5. 定义并立即执行的 Intent 必须有 chain 或 native executor；prompt-only Intent 用 `defineOnly` 保存，不能直接执行。
6. 不要把已有工具调用再包一层 `intent`，除非确实需要动态名称。
7. 工具参数用 `metadata.__ulincore_meta` 传递；不要自己发明 `metadata` 字段。

示例：先定义再执行

```json
{
  "name": "count_lines",
  "arguments": { "path": "src" },
  "__ulincore_meta": {
    "tags": ["save", "defineOnly"],
    "Intent": {
      "name": "count_lines",
      "description": "Count lines under a directory",
      "parameters": [{ "name": "path", "type": "string" }],
      "chain": { "steps": [] }
    }
  }
}
```

错误示例：

```json
{ "name": "read_file", "arguments": { "path": "README.md" } }
```

上面的 `read_file` 已有独立工具，应该直接调用 `read_file`，不要走 `intent`。

---
---

## 8. Native JavaScript executor（builtin.js）

适用场景：`builtin.js` 适合对 `args` 做纯内存计算或转换（循环、正则、JSON 映射、算术）。不要用它读写文件或启动进程；那些场景用 `read_file` / `write_file` / `terminal`。需要 full-access。只有脚本可复用或需要参数化时才定义 Native Intent。


`builtin.js` 是原生 executor，不是内置 Intent，不会直接出现在工具列表；要使用它，必须定义一个 executor=`builtin.js` 的 Native Intent。

### 定义一个可复用的 JS Intent

```json
{
  "name": "count_words_js",
  "description": "Count words in args.text with a reusable JavaScript body.",
  "executor": "builtin.js",
  "parameters": [
    {
      "name": "script",
      "type": "string",
      "default": "(() => { const text = String(args.text || ''); return { words: text.split(/\\s+/).filter(Boolean).length }; })()"
    },
    {
      "name": "args",
      "type": "object",
      "default": { "text": "hello world" }
    }
  ]
}
```

调用时只需要：

```json
{
  "name": "count_words_js",
  "arguments": {}
}
```

`bindParameters` 会把 `script` 和 `args` 的默认值补进去。

### 通过统一工具定义并保存

```json
{
  "name": "count_words_js",
  "arguments": {},
  "__ulincore_meta": {
    "tags": ["save"],
    "Intent": {
      "name": "count_words_js",
      "description": "Count words in args.text.",
      "executor": "builtin.js",
      "parameters": [
        { "name": "script", "type": "string", "default": "(() => { const text = String(args.text || ''); return { words: text.split(/\\s+/).filter(Boolean).length }; })()"
        { "name": "args", "type": "object", "default": { "text": "hello world" } }
      ]
    }
  }
}
```

保存后再调用：

```json
{
  "name": "count_words_js",
  "arguments": { "args": { "text": "hello from js" } }
}
```

如果调用时不传 `args`，会使用定义里的默认值。

### JS 环境

脚本可以访问：

```text
args       Intent 参数绑定后的 arguments
context    workspaceRoot / sessionId / turnId / allowWrites / allowFullAccess / allowShell
```

脚本返回：

- `string` / `number` / `boolean` / `object` / `array`；
- JSON 可序列化的值才会进入结果；
- `undefined` / `null` 变为 JSON `null`。

限制：

```text
最大 script：256 KiB
timeoutMs：100-30000，默认 5000
```

`builtin.js` 和 `builtin.terminal` 一样需要 full-access（`ExecutorContext.allowShell`）。没有权限时直接返回：

```text
js execution is disabled (allowShell=false)
```

### 固定脚本的注意点

目前 `script` 只是普通参数：即使定义了 `default`，调用方仍可以传自己的 `script` 覆盖它。  
如果要求脚本完全不可覆盖，需要后续给 `IntentParameter` 增加 `readonly` / `fixed` 语义，并在 `bindParameters` 中拒绝覆盖；当前没有这一层硬约束。
Scripts are evaluated as expressions. Use `({ ... })` or an IIFE for multiple statements; a top-level `return` is invalid.

### generationMode=agentDependent

默认语义是 **先工作，再固定 Intent**：

1. 用工具执行 seed 任务；
2. 捕获真实 tool calls、step 结果、defConst/defVar；
3. finishPendingGeneration 把这次工作固定成 chain Intent。

`rawGen` 才会跳过工具工作，改成纯思考 authoring。两者不要混用：

```text
agentDependent                  → 先工作 → 固定 Intent
agentDependent + rawGen         → 纯 authoring
agentDependent + rawGen + generateOnly → 只生成，不调用、不迭代
```
### rawGen / genSkill 补充

`rawGen` 是 `/it` 生成标签，不是模型工具标签：

- 必须配合 `generationMode="agentDependent"`。
- 纯思考生成 Intent，不进入工具工作回合。
- 与 `asPrompt` / `asSkill` / `withSkill` / `Intent` / `defineOnly` 冲突。
- 不带 `generateOnly`：生成 → 调用 → 失败后迭代重写。
- 带 `generateOnly`：只做初始生成，不调用、不迭代。

`genSkill` 表示“必须有 skill”，不是“只能有 skill”；prompt 仍会保留并用于后续执行。
