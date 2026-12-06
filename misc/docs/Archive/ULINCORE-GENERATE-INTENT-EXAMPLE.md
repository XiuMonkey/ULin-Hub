# 生成 Intent 的 `/it` 示例

这是一个**生成调用**，不是 Intent 模板。

目标：

```text
生成 eng.audit.docs
规则依赖
工作：读取文件、查看目录、搜索一次、给出审计结论
```

提示词只描述工作，不描述内核字段、defVar、defConst、chain 结构或模板语法。

---

## 直接执行

```text
/it eng.audit.docs {"root":"C:/Users/Playe/Documents/ULin/ULin Hub/misc/docs","entry":"C:/Users/Playe/Documents/ULin/ULin Hub/misc/docs/Template/intent.json5","topic":"规则依赖与提示词架构","needle":"defVar"} -> {
  "caller": "user",
  "generationMode": {
    "allowBareLiterals": false,
    "requireVariableDescription": true
  },
  "tags": ["save"],
  "prompt": [
    "读取文件 ",
    { "$ref": "inputs.entry" },
    "，查看目录 ",
    { "$ref": "inputs.root" },
    " 中的条目；只搜索一次 ",
    { "$ref": "inputs.needle" },
    "；结合主题 ",
    { "$ref": "inputs.topic" },
    "，整理审计材料。按顺序只执行读取、列目录、搜索各一次，不要执行额外工具。"
  ]
}
```

---

## 预期生成结果

保存后的 `eng.audit.docs` 应该能看出 Agent 自己完成了工作拆解：

```text
读取文件
查看目录
搜索关键词
整理审计材料
输出
```

重点不是某几个固定步骤名，而是：

- 真的调用了对应工具
- 顺序合理
- 生成结果可复用
- 没有 `chain.constants`
- 没有 `chain.variables`
- 没有 `generationMode`
- 固定参数由生成器处理
- 工具调用使用自己的 `metadata.stepId`，且唯一
- 跨步骤引用使用 `$ref steps.<stepId>`
- 如果出现额外变量，必须有可复用 description
- defVar.value 仅当前调用样本，落盘删除；from 不支持

不要求变量一定叫 `tone`，也不要求在提示词里指定 `defVar`。
如果 Agent 没有正确完成工作，应该由 Kernel 的生成校验拒绝，而不是把坏链保存下来。

---

## 执行刚生成的 Intent

```text
/it eng.audit.docs {"root":"C:/Users/Playe/Documents/ULin/ULin Hub/misc/docs","entry":"C:/Users/Playe/Documents/ULin/ULin Hub/misc/docs/Template/intent.json5","topic":"规则依赖与提示词架构","needle":"defVar"}
```

预期：

- 读取、目录、搜索正常执行
- 整理审计材料
- output 正常返回

如果生成链需要额外变量，错误会明确告诉缺哪个变量；不要在没有提示词指定的情况下假设它一定叫 `tone`。

---

## 验收点

```text
1. 生成调用成功并保存 eng.audit.docs
2. 保存文件没有 chain.constants / chain.variables
3. 保存文件没有 generationMode
4. 工具调用与工作描述一致
5. 固定参数正确进入 defConst
6. 如果有变量，必须有 description/source
7. 所有 variables.* 都有对应的先前 defVar
8. allowBareLiterals=false 下非 output 步骤没有裸字面量
9. defVar.value 仅当前调用样本，落盘删除；from 不支持
10. Agent 自定义 stepId 唯一，且 steps.<id> 能对应到 prior step
```

如果生成结果不满足这些条件，应该由生成校验拒绝并报错，而不是保存一个坏链。

---

## 路径说明

示例使用绝对路径；如果工作区不是仓库根，需要 full access。也可以把 `root` / `entry` 改成工作区内的相对路径。
