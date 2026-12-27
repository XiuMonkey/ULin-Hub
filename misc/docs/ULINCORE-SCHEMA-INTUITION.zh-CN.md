# 直觉系统 · Schema 直觉（2026-12-26）

Schema 直觉负责**给 Intent 的各个元数据项打直觉标记并排序**，而不是修改 Intent
或直接在协议层做策略判断。协议层只按独立标记组装 schema。

> 命名约定：历史实验记录里的编号代号只属于当时报告；当前代码与产品使用
> `SchemaIntuitionMode::{Full, Alternating, Weighted}`。产品只编译并运行
> `Weighted`（加权元数据暴露）；`Full` / `Alternating` 仅测试工程编译。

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

`refresh(tools, config, contextTokens)` 的 `Weighted` 模式
（2026-12-27 晚起为产品稳定默认，使用最终版二次优化 `familiarityStrength=1.0`）：

1. 对每个会自动注入公共元数据的工具，按**纯 base weight** 计算每个元数据项的权重；
   对每个项汇总所有适用工具的 base weight 得到 `demand[k]`。
2. 总完整名额 = `ceil(N * itemCount * exposureBudgetRatio)`（最终二次优化默认预算
   0.4；历史首次优化/基线为0.5）。按各 `demand[k]`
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

`SchemaIntuitionMode::Full` 全部完整；`Alternating` 保留旧的整工具交替基线供测试
对照；这两个模式不进入 Release。`simplifiedSchemaShape` 旧实验开关只影响旧基线/
全简版对照，不再改变 `Weighted` 逐项分配。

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
- `TestSchemaDisplay`：Full/Alternating 基线、专用 Schema 不参与、协议按逐项 expose 编码、
  `tags.save` 可完整暴露而另一 tag 简版、Kernel 默认加权请求。
- 全量测试 **29/29** 通过（2026-12-26）。

## 六臂消融（2026-12-27）

第一轮（旧语义：熟悉度影响权重）中 **无熟悉度 + 无重排 + 每项暴露比固定 0.5**
最优：154/171 严格成功、7,953 tokens/严格成功；但下一轮未复现。
随后熟悉度改为只影响暴露比并要求连续多次成功（见上节），做了第二轮 171 次/臂：
**无熟悉度 + 权重比例 + 重排开** 最优（154/171、8,108 tokens/严格成功）；
新完整 L2 149/171、仅关重排 139/171；固定 0.5 实验组 127/171、无重排 129/171。
详见[旧语义六臂消融](Experiment/ULINCORE-SCHEMA-INTUITION-ABLATION-20261227.zh-CN.md)与
[熟悉度→暴露比复测](Experiment/ULINCORE-SCHEMA-INTUITION-RATIOFAM-20261227.zh-CN.md)。

新增实验开关：`ULINCORE_SCHEMA_FAMILIARITY_PROFILE=full|gentle|moderate|optimized|optimized2|off`、
`ULINCORE_SCHEMA_REORDER=0`、`ULINCORE_SCHEMA_EXPOSURE_RATIO=0.5`，以及
`ULINCORE_SCHEMA_FAMILIARITY_DISCOUNT/_HALFLIFE/_GRACE`。
`ULINCORE_AGENT_SCHEMA_INTUITION` 指定 console 的状态文件；benchmark 的
`ULINCORE_SCHEMA_INTUITION_STATE` 可让多个 trial 共用同一文件。
当时的产品默认仍为 L1；2026-12-27 晚已切换为最终版二次优化 L2。

## 共享状态与诊断（2026-12-27）

`AgentConsole` 已接入 `setSchemaIntuitionPath`，harness 可在多个 trial 间共享
schema-intuition 状态。`SchemaIntuitionDiagnostics` 持久化 `refreshes`、
`weightedRefreshes`、`familiarityThresholdHits`、`familiarityReducedItems`、
`familiaritySlotsRemoved`、`maxStreak`、`reducedByItem`。共享状态四臂中完整 L2
仅出现 A 1 次/G 9 次减少项、共移除 A 2/G 14 个完整名额；所有 `tags.*` 未触发。
说明熟悉度仍只是偶发微调，不能解释本轮 146/171 的波动性表现。详见
[共享状态+诊断实验](Experiment/ULINCORE-SCHEMA-INTUITION-SHAREDSTATE-20261227.zh-CN.md)。

诊断结构与 `diagnostics` 持久化仅测试工程编译（随 `ULINCORE_TEST_SCHEMA_VARIANTS`）；
Release 不计数、不读取、不写出该字段。

## optimized 熟悉度（2026-12-27）

`optimized` profile：`grace=1`、`discount=0.15`、半衰期6000；连续次数改为统计
该元数据项**自己的连续成功使用**（无关字段的成功调用不清零），并增加总影响上限
`maxLogDiscount=ln(2)`，熟悉度最多把该项完整名额约减半。六臂共享状态复测中
`optimized + 无重排` 达到 161/171、7,571 tokens/严格成功，为当轮最高；但
`optimized + 有重排` 只有 123/171，波动与 reorder 影响很大，当时默认仍为 L1。详见
[优化熟悉度复测](Experiment/ULINCORE-SCHEMA-INTUITION-OPTIMIZEDFAM-20261227.zh-CN.md)。

## optimized2：token 导向第二轮（2026-12-27）

`optimized2` profile：`grace=1`、`discount=0.20`、半衰期12000、
`maxLogDiscount=ln(2.5)`（最多约减60%），并把全局完整名额比例
`exposureBudgetRatio` 从50%收紧到40%。七臂共享状态复测中 optimized2 达
162/171、7,215 tokens/严格成功；相对首次优化 tokens/成功 -7.7%，但仍高于
L1 的6,681（+8.0%）。首次优化的 tokens/成功7,817，无熟悉度8,849。
详见[二次优化复测](Experiment/ULINCORE-SCHEMA-INTUITION-OPTIMIZED2-20261227.zh-CN.md)。

变量推断语义修正后的七臂完整复测见
[修正后 optimized2 七臂复测](Experiment/ULINCORE-SCHEMA-INTUITION-OPTIMIZED2-FIXED-20261227.zh-CN.md)：
无熟悉度 L2 为 170/171（9,238 tokens/严格成功），optimized2 为 146/171、
7,596 tokens/严格成功；后者 token 效率最高但生成期拒绝导致覆盖率较低。

## 产品高级设置（2026-12-27）

ULinCore 设置页的“运行时”页签已更名为“高级”，新增连续的 `familiarityStrength`
（0..1）与 `intentReordering`。`schemaIntuitionConfigForStrength()` 将力度映射为参数：
0 关闭熟悉度；0.5 精确对应首次优化；1 精确对应二次优化；中间值分段线性插值。
详见 [ULinCore 指南](ULINCORE-GUIDE.zh-CN.md) 的“本地数据”一节。

**2026-12-27 最终产品默认**：`familiarityStrength=1.0`、`intentReordering=true`——
即加权模式（最终二次优化参数）作为固定稳定实现；高级设置可调低力度或关闭重排。
`SchemaIntuitionConfig` 自身默认也改为该稳定档（`Weighted`、力度1.0 对应参数）。
产品设置、QML bridge 与 Release 编译都不再包含模式切换；`Full`/`Alternating`
算法与测试开关只在定义 `ULINCORE_TEST_SCHEMA_VARIANTS` 的测试工程中编译，由测试
控制台 `--schema full|alternating|weighted` / `ULINCORE_SCHEMA_MODE` 选择。

### 设置驱动的四臂性能对照（2026-12-27）

通过新设置字段（而非旧 profile 环境变量）跑完 baseline / L1 / 二次优化 L2 /
无重排二次优化 L2：

- **单次大型任务**（库存分配 A1，每臂5次全新任务）：baseline 143,353 tokens、
  wall 85,267ms，全部5/5成功；L2-opt2 505,549 tokens、wall 126,168ms、5/5；
  L1 577,764 tokens；无重排 L2 582,515 tokens。单次任务上 baseline 比 ULinCore
  便宜约3.5倍，ULinCore 需要为首次 Intent 生成付开办费。
- **重复任务**（A2–A6 + G2–G12，每臂计划135次）：baseline 4,273,471 tokens、
  wall 629,342ms；L2-opt2 113,696 tokens、wall 53,234ms、严格成功111/113；
  L1 130,851 tokens；无重排 L2 143,453 tokens。重复阶段 ULinCore 相对 baseline
  约省97% tokens。
- **A+G 全量**：baseline 4,681,632 tokens、149/150严格成功；L2-opt2 1,095,420
  tokens、124/150、wall 309,931ms；L1 1,276,994 tokens、114/150；无重排 L2
  1,168,161 tokens、123/150。L2-opt2 比 L1 省14.2% tokens，无重排比有重排多6.6%。

详见[设置驱动四臂对照报告](Experiment/ULINCORE-SCHEMA-SETTINGS-EVAL-20261227.zh-CN.md)。

### 长程重复任务对照（2026-12-27）

新增 `run_long_compare.py`：同一长程任务连续32轮，每轮新的结算订单，读取→整数
结算→写回执→输出；baseline 保持长聊天历史，ULinCore 首轮生成后31轮直接重放。
4 trials/臂（128轮/臂）：

- baseline：128/128、12,554,351 tokens、wall 632,660ms；
- L1：128/128、816,765 tokens、wall 235,051ms；
- 最终版二次优化 L2：128/128、856,295 tokens、wall 285,855ms。

L1/L2 相对 baseline 都省约93% tokens，但本轮 **L1 比 L2 更省**（L2 tokens +4.8%、
wall +21.6%）。L2 首轮生成更便宜（tokens −13.7%），后续重放却更贵（+25.7%）；
原因是生成链中的 `defVar` 需要每轮 filler 模型调用：L1 4个 trial 的 defVar 数为
0/2/2/0，L2 为1/0/1/3；defVar=0 的 trial 后续31轮为0 tokens，defVar越多重复
成本越高。详见[长程重复任务报告](Experiment/ULINCORE-LONG-REPEATED-COMPARE-20261227.zh-CN.md)。
