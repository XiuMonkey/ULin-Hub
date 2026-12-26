# 直觉系统 · Schema 直觉（2026-12-26）

Schema 直觉负责**给 Intent 的各个元数据项打直觉标记并排序**，而不是修改 Intent
或直接在协议层做策略判断。协议层只按独立标记组装 schema。

## 数据：Intent 定义与直觉状态分开

`UlinCoreIntentStore` / `intents.json` 保存 Intent 定义，不增加直觉字段。独立的
`UlinCoreSchemaIntuition` 在 `dataDir/schema-intuition.json` 保存自己的状态：

- `marks`：按 intent 名关联的 `SchemaIntuitionMark`
  - `expose`：Intent 是否作为工具暴露（当前规则全为 true，为后续策略留位）
  - `order`：直觉层算出的工具发送顺序，越小越前
  - `metadata`：逐项的 `SchemaMetadataMark { expose, metadataReference }`
- `baseWeights`：非内置 Intent 学到的当前基权（内置 Intent 用硬编码表）
- `familiarity` / `familiarityTokenAnchor`：全局元数据熟悉度与其 token 位置
- `usage`：按 intent × 元数据项记录的 `fullFilled/fullSeen/simplifiedFilled/simplifiedSeen`
- `version=2`（旧 v1 标记文件会被重算为 v2，避免沿用旧的 intent 级详略）

### 元数据项细化到“逐项”

`UlinCore::Intuition::schemaMetadataItemKeys()` 的键：

- 非标签元数据：`Intent`、`defConst`、`defVar`、`constraints`
- 每个标签独立一项：`tags.save`、`tags.defineOnly`、`tags.generateOnly`、
  `tags.genSkill`、`tags.rawGen`、`tags.getDef`、`tags.asPrompt`、
  `tags.asSkill`、`tags.withSkill`

**`tags` 不是整体。** 每个标签有自己的基权、有效权重、暴露/简版标记、使用统计和
熟悉度；协议只在对应标签的标记为完整暴露时，把该标签的短指导写进 `tags` 的
`description`。标签之间不共享一个“tags 已暴露”的布尔值。

`SchemaMetadataMark.expose=true` 表示该 intent-元数据项完整暴露（带说明）；
`false` 表示简版（去说明）。简版项在 `metadataReference` 中指向顺序中最近的完整
暴露工具，协议把指针写到该字段的 description。`expose=false` 不是禁用字段，
字段的结构骨架仍保留；协议不会因此改变校验、权限或可接受值。

## 权重

### 内置 Intent 基权（硬编码）

单位 0..1，按“该 Intent 对元数据/标签的需求度”预设；完整表在
`SchemaIntuition.cpp::builtinWeights()`。

| 内置 Intent | Intent | defConst | defVar | constraints | 标签 |
|---|---:|---:|---:|---:|---|
| read_file | 0.05 | 0.05 | 0.80 | 0.45 | 0.05/个 |
| list_dir | 0.05 | 0.05 | 0.65 | 0.40 | 0.05/个 |
| write_file | 0.05 | 0.10 | 0.65 | 1.00 | 0.05/个 |
| search_text | 0.05 | 0.05 | 0.65 | 0.40 | 0.05/个 |
| null | 0.05 | 1.00 | 1.00 | 0.05 | 0.05/个 |
| output | 0.05 | 0.10 | 0.80 | 0.70 | 0.05/个 |
| terminal | 0.05 | 0.05 | 0.50 | 1.00 | 0.05/个 |
| web_search | 0.05 | 0.05 | 0.65 | 0.45 | 0.05/个 |
| ask | 0.05 | 0.05 | 0.55 | 0.40 | 0.05/个 |
| intent（统一入口） | 1.00 | 1.00 | 1.00 | 0.90 | 逐标签不同* |

`intent` 的标签逐项权：save 1.00、defineOnly 0.60、generateOnly 0.55、
genSkill 0.65、rawGen 0.75、getDef 0.85、asPrompt 0.70、asSkill 0.70、withSkill 0.65。
普通内置工具的所有标签都很低（0.05），这是低优先级而不是禁用。

### 非内置 Intent：初始高基权 + 成功样本学习

非内置 Intent 的初始基权 **0.8**（高于多数内置低需求项）。`TurnFulfiller` 在
每次成功履行后调用 `observeSuccessfulUse(intentName, call.metadata, contextTokens)`，
传入的 `call.metadata` 是模型填写值，不含内核自动补齐字段。

对每个元数据项分别记录成功时的完整/简版展示与是否填写：
`fullSeen/fullFilled/simplifiedSeen/simplifiedFilled`。非内置 Intent 的当前基权只从
**完整暴露** 的成功样本估计，避免把简版下的漏填误学成“低需求”：

```
base = (4 * 0.8 + fullFilled) / (4 + fullSeen)
```

简版样本单独保存、审计，不参与上式（首版保守处理）。内置 Intent 的基权固定为
上表；其成功使用仍会贡献全局熟悉度。

## 全局熟悉度（首版仅跨工具共享，未做工具内局部熟悉度）

- `successful use of item`：模型在某次成功履行中实际填写了该项，就给该项的
  **全局** 熟悉度 +1（所有 Intent 共享；标签按单个 tag 分别计）。
- **熟悉度不再影响权重/选谁，只影响该项的暴露比（完整名额）。**
  base weight 完全不受熟悉度影响，`effectiveWeight` 仅表示长期需求。
- 熟悉度只在**连续多次成功使用**该项后降低暴露比：默认前 1 次成功使用免费
  （`familiarityGrace=1`，连续第 2 次起才考虑）；中间一次成功履行没有填写该项会
  重置连续次数。当前默认 moderate 档 `discount=0.12`：
  `fullCount[k] = floor(fullCount_before[k] * exp(-0.12 * max(0, familiarity-1)))`
  （仅在 `consecutiveStreak >= 2` 且 `familiarity>1` 时）。
  被降低的名额仍按**纯 base weight** 选谁完整暴露。
- 熟悉度随当前可见上下文的近似 token 距离衰减，半衰期 6,000 tokens；使用的是
  `contextTokenEstimate(session)`（消息正文/思考长度/4，仅需相对量）。
- 上下文变短/清空时（clear/restore 后下一次 refresh 的 token 数小于上次）清空
  熟悉度，原示例已经不可见便不再贡献。基础权重不受熟悉度变化影响。
- 实验可用 `ULINCORE_SCHEMA_FAMILIARITY=0`（或 `false`/`off`/`no`）暂停全局
  熟悉度：不影响暴露比、不累加、不衰减；usage 统计和非内置基权学习仍照常。
- `familiarityStreak` 也随状态持久化；上下文变短/清空时 familiarity 与 streak 一起清零。

## 暴露比、权重选择、交叉化

`refresh(tools, config, contextTokens)` 的 L2（实验档 `SchemaIntuitionLevel::L2Weighted`，
通过 `--schema l2` 启用；首轮真实对照未优于 L1，当前产品默认仍是 L1）：

1. 对每个会自动注入公共元数据的工具，按**纯 base weight** 计算每个元数据项的权重；
   对每个项汇总所有适用工具的 base weight 得到 `demand[k]`。
2. 总完整名额 = `ceil(N * itemCount / 2)`（完整/简版约 1:1）。按各 `demand[k]`
   用带上限的迭代比例分配把名额分给元数据项；`fullCount[k]` 即该项完整暴露次数。
   然后才应用熟悉度（如有连续成功）：按上述公式下调 `fullCount[k]`。最终
   `exposureRatios[k] = fullCount[k] / N` 是本轮实际暴露比；高需求项拿更多名额，
   低需求项拿更少，上限为 N。
3. 每项内部按 `effectiveWeight` 从高到低选出 `fullCount[k]` 个 Intent；权重相同时
   使用交错基线 `j*N/count` 并以项序号轮换相位，避免相同权重全部堆在固定一侧。
   `expose=true`（完整）加在选中项，其余为 `false`（简版）。
4. 选择完成后，局部交换搜索排列 Intent 顺序，使每项完整暴露在圆周位置上的间隔
   尽量均匀（最小化归一化间距方差）。无法让所有项都完美交替时，找整体最优折中；
   `mark.order` 与 `lastOrder()` 给出这个顺序，协议按该顺序发工具。
5. 对简版项，以最终顺序找最近完整暴露（前后等距优先前一份）作为
   `metadataReference`（wire name）；协议把完整字段说明或指向该工具的简版指针放进
   `__ulincore_meta`。

`SchemaIntuitionLevel::L0Full` 全部完整；`L1Alternating` 保留旧的整工具交替基线
供对照。`simplifiedSchemaShape` 旧实验开关只影响旧基线/全简版对照，不再改变 L2
逐项分配。

## 协议只消费两份数据

- `TurnFulfiller::startStep` 仍由 Intent 定义生成 `tools`；
  `schemaIntuition().refresh(...)` 独立计算 `marks`/`order`，复制到
  `ModelRequest::schemaIntuition`。
- `Protocol::encodeToolSchemas(tools, fullMetadata, marks, shape)`：
  - 按 `mark.order` 排序，`mark.expose=false` 不发出该工具；
  - 生成期 (`fullMetadata=true`)：按每个 `(intent, 元数据项)` 的 `expose` 选用
    完整字段或去说明的简版字段；`tags` description 只列暴露的 tag 提示；简版字段
    写入对应引用工具；
  - Chat/Filler 的 `fullMetadata=false` 路径仍使用原有 Chat 最小元数据，只应用
    Intent 暴露标记，不套用生成期逐项详略；
  - 业务参数、专用 Schema、stepId、权限与校验完全不由直觉层修改。
- `FillRunner` 只读调查请求也带 marks，使 intent 的暴露标记生效；它
  `fullToolMetadata=false`，不套用生成期详略。

原 `model/protocol/SchemaDisplay.{h,cpp}` 已删除。
## 验证

- `TestSchemaIntuition`：逐项基权与名额、逐标签权重/熟悉度/独立观察、全局熟悉度
  降权与衰减、非内置基权按完整暴露成功样本更新、独立文件 v2 持久化、真实 Kernel
  请求带 marks/order 且不改 Intent。
- `TestSchemaDisplay`：L0/L1 基线、专用 Schema 不参与、协议按逐项 expose 编码、
  `tags.save` 可完整暴露而另一 tag 简版、Kernel 默认加权请求。
- 全量测试 **29/29** 通过（2026-12-26）。

## 六臂消融（2026-12-27）

第一轮（旧语义：熟悉度影响权重）中 **无熟悉度 + 无重排 + 每项暴露比固定 0.5**
最优：154/171 严格成功、7,953 tokens/严格成功；但下一轮未复现。
随后熟悉度改为只影响暴露比并要求连续多次成功（见上节），做了第二轮 171 次/臂：
**无熟悉度 + 权重比例 + 重排开** 最优（154/171、8,108 tokens/严格成功）；
新完整 L2 149/171、仅关重排 139/171；固定 0.5 实验组 127/171、无重排 129/171。
详见[旧语义六臂消融](../ULINCORE-SCHEMA-INTUITION-ABLATION-20261227.zh-CN.md)与
[熟悉度→暴露比复测](../ULINCORE-SCHEMA-INTUITION-RATIOFAM-20261227.zh-CN.md)。

新增实验开关：`ULINCORE_SCHEMA_FAMILIARITY_PROFILE=full|gentle|off`、
`ULINCORE_SCHEMA_REORDER=0`、`ULINCORE_SCHEMA_EXPOSURE_RATIO=0.5`，以及
`ULINCORE_SCHEMA_FAMILIARITY_DISCOUNT/_HALFLIFE/_GRACE`。产品默认仍为 L1。
