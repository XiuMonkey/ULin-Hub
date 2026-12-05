# ULinCore 工程能力测试示例

配套文件：

```text
misc/docs/Template/ULINCORE-ENGINEERING-EXAMPLES.json
misc/docs/Template/ULINCORE-ENGINEERING-EXAMPLES.json5
```

`.json` 是可直接导入的严格 JSON；`.json5` 带注释，方便阅读。

---

## 1. 导入 Intent

把 `ULINCORE-ENGINEERING-EXAMPLES.json` 的数组内容合并到 ULinCore 数据目录的：

```text
intents.json
```

注意：

- 不要使用 `chain.constants` / `chain.variables`
- 常量在步骤 `metadata.defConst`
- 变量在产出步骤 `metadata.defVar`
- 没有 `constantReasons`
- 没有 `production`

---

## 2. 复杂执行：eng.inspect

`eng.inspect` 会：

```text
read_file(entry)
-> 从 read 结果定义 excerpt
-> eng.style 复核步骤（执行时跳过）
-> null 定义 tone（source=reasoning）
-> list_dir(root)
-> 条件 search_text(root, needle)
-> output 拼接 tone/excerpt/list/search
```

> 下面的路径是绝对路径。若当前工作区不是仓库根，需要开启 full access；
> 否则会得到 `path escapes workspace`。也可以把 root/entry 改成工作区内的相对路径。

调用时 **tone 不是参数，是变量**，必须额外传入：

```text
/it eng.inspect {"root":"C:/Users/Playe/Documents/ULin/ULin Hub/misc/docs","entry":"C:/Users/Playe/Documents/ULin/ULin Hub/misc/docs/Dictionary/ULINCORE-DICTIONARY.zh-CN.md","topic":"规则依赖","needle":"defVar","tone":"严谨、简洁"}
```

预期：

- `read` 成功
- `excerpt` 从 `steps.read` 取值
- `style` 跳过，不产生 `steps.style`
- `tone` 使用调用方传入的值
- `list` 使用 `defConst maxEntries=2000`
- `search` 使用 `defConst maxResults=20`
- `render` 输出所有片段

### 失败测试

不传 `tone`：

```text
/it eng.inspect {"root":"C:/Users/Playe/Documents/ULin/ULin Hub/misc/docs","entry":"C:/Users/Playe/Documents/ULin/ULin Hub/misc/docs/Dictionary/ULINCORE-DICTIONARY.zh-CN.md","topic":"规则依赖","needle":"defVar"}
```

预期：

```text
unresolved variable: tone
```

---

## 3. 纯 null 推理：eng.reason

`eng.reason` 没有任何真实执行步骤，只有：

```text
null defVar brief
output
```

`brief` 的 description 是：

```json
{
  "needs": ["inputs.topic"],
  "desc": "围绕主题生成一段三句话以内的摘要；复用时重新生成"
}
```

调用时必须传入 `brief`：

```text
/it eng.reason {"topic":"规则依赖与提示词架构","brief":"规则定义在步骤 metadata 中，变量在产出步骤之后登记，复用时不依赖链级大块。"}
```

不传 `brief`：

```text
/it eng.reason {"topic":"规则依赖与提示词架构"}
```

预期：

```text
unresolved variable: brief
```

---

## 4. Agent 内容读取

### asPrompt + withSkill

```text
/it eng.style {"caller":"agent","tags":["asPrompt","withSkill"]}
```

预期：

- 读取 `eng.style.prompt`
- 读取 `eng.style.skill`
- 不启动新的模型回合

### asSkill

```text
/it eng.style {"caller":"agent","tags":["asSkill"]}
```

预期：

- 只读取 skill

---

## 5. ruleDependent 生成

```text
/it eng.generated {"root":"C:/Users/Playe/Documents/ULin/ULin Hub/misc/docs"} -> {
  "caller": "user",
  "generationMode": {
    "allowBareLiterals": false,
    "requireVariableDescription": true
  },
  "tags": ["save"],
  "prompt": [
    "列出目录 ",
    { "$ref": "inputs.root" },
    " 中的文件，并搜索 defVar。"
  ]
}
```

预期生成的链：

- 固定值进入步骤 `defConst`
- 参数进入 `$ref inputs.*`
- 不存在 `chain.constants`
- 不存在 `generationMode`

保存后重新读取该 Intent，确认：

```text
没有 chain.constants
没有 generationMode
步骤 metadata 有 defConst
```

---

## 6. agentDependent 生成

```text
/it eng.authored {"topic":"规则依赖"} -> {
  "caller": "user",
  "generationMode": "agentDependent",
  "tags": ["save"],
  "prompt": [
    "为 ",
    { "$ref": "inputs.topic" },
    " 设计一个可复用的检查 Intent。"
  ]
}
```

预期：

- 默认先进入工具工作回合，捕获真实调用后再固定成 chain Intent
- 只有额外带 `rawGen` 时才跳过工具工作、由模型直接返回完整 Intent JSON
- 保存后的 Intent 不含 `generationMode`

---

## 7. snapshot 生成

```text
/it eng.snapshot {"path":"C:/Users/Playe/Documents/ULin/ULin Hub/misc/docs/Dictionary/ULINCORE-DICTIONARY.zh-CN.md"} -> {
  "caller": "user",
  "generationMode": "snapshot",
  "tags": ["save"],
  "prompt": [
    "读取 ",
    { "$ref": "inputs.path" },
    " 并记录当前调用。"
  ]
}
```

预期：

- 步骤参数保留当前调用值
- 不产生 defs
- 不产生 `generationMode`

---

## 8. 负向测试：旧结构不再兼容

不要使用：

```json
{
  "chain": {
    "constants": {},
    "variables": [],
    "steps": []
  }
}
```

现在只读取：

```json
{
  "chain": {
    "steps": []
  }
}
```

旧的 `constants` / `variables` 不会被迁移，也不会报错；
它们和任意未知字段一样被直接忽略。

---

## 9. 负向测试：变量使用顺序

错误：

```json
{
  "steps": [
    {
      "id": "render",
      "intent": "output",
      "arguments": {
        "template": [{ "$ref": "variables.tone" }]
      }
    },
    {
      "id": "defs",
      "intent": "null",
      "metadata": {
        "defVar": [
          {
            "name": "tone",
            "type": "string",
            "description": "too late",
            "source": { "kind": "reasoning" }
          }
        ]
      }
    }
  ]
}
```

预期：

```text
$ref not found: variables.tone
```

---

## 10. 负向测试：allowBareLiterals

生成调用：

```text
/it eng.bare {"path":"."} -> {
  "caller": "user",
  "generationMode": {
    "allowBareLiterals": false
  },
  "tags": ["save"],
  "prompt": "列出当前目录。"
}
```

如果生成结果在非 `output` 步骤中留下裸字面量：

```text
bare literal in step.arguments: ...
```

必须改成：

```json
"metadata": {
  "defConst": [
    { "name": "path", "value": "." }
  ]
},
"arguments": {
  "path": { "$ref": "constants.path" }
}
```

---

## 11. 检查落盘

保存后检查：

```text
1. 没有 generationMode
2. 没有 chain.constants
3. 没有 chain.variables
4. defVar 没有 value / from
5. defConst 有 value
6. defVar 有 description/source
7. 每个 variables.* 都能在之前的步骤找到 defVar
```
