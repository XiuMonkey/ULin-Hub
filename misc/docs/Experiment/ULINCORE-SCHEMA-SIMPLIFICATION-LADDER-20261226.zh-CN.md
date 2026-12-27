# ULinCore L1 简版 Schema 精简梯度实验（2026-12-26）

## 1. 目的与实现

当前 L1 的“简版”只是去掉 description 的完整 __ulincore_meta 骨架。按预想继续
精简并观察退化边界，新增 `SimplifiedSchemaShape`（`SchemaIntuitionConfig` 的实验开关，
默认仍为 `DescriptionsStripped`；2026-12-26 晚些时候已迁到 `intuition/SchemaIntuition`）：

需要区分：所谓“完整版”并不是把最初的长描述直接塞在每个工具里。
`generationMetadata()` 通过 `collectMetadataRules()` 先把长说明抽到生成 system
prompt 的 `<metadata_rules>` 中，每个工具的完整版只留短说明/占位；L1 简版又
`stripSchemaDescriptions()` 去掉这些短说明，仅保留根节点的“见完整工具”指针。
因此 L1 的边际收益本来就只来自剩余的短说明，而结构骨架在此之前已压缩过一次。

1. `skeleton`：当前 L1。保留全结构（properties/required/enum/additionalProperties/items），
   只移除字段说明，根 description 指向最近完整工具。
2. `keys`：只保留 type:"object"、五个顶层字段名（空对象 schema）和参照提示；
   删除嵌套结构、类型、required、enum、additionalProperties。
3. `reference`：只保留 {type:"object", description:"...完整定义见工具X..."}。
4. `omit`：简版工具完全不注入 `__ulincore_meta`，只保留 stepId 和业务参数。

选择由 console 的 `--schema-shape` 或环境变量 `ULINCORE_SCHEMA_SHAPE` 控制；
对照 harness 启动 ULinCore 时继承该环境变量。实验当时 schema 规则和实际拼接在
model/protocol（`SchemaDisplay` + `ModelProtocol::encodeToolSchemas`），未搬到 prompt。
后续 Schema 直觉重构后，详略标记的决策改由 `intuition/SchemaIntuition` 负责，协议只消费标记。

实验使用生成期才会用到的显式 `/it` 工作流：A 库存分配 5 trials、G 发布门 5 trials、
C 排期 3 trials；只跑 ULinCore arm（baseline 不使用 ULinCore schema，不受该变量影响）。
每形态独立新目录 `build/eval-runs/ulincore-schema-shapes-20261226/<shape>/`，
schema L1 固定从完整开始 FSFS，deepseek-flash、无输出/步数上限。

## 2. 结果

“完整成功”= 业务判分成功且 Intent 实际保存成功，未执行/生成拒绝的变体不计成功；
计划数每个形态均为 A30 + G60 + C21 = **111**。

| 简版形态 | 记录运行数 | 完整成功 / 计划 | A 完整成功 | G 完整成功 | C 完整成功 | 总 tokens | tokens / 完整成功 |
|---|---:|---:|---:|---:|---:|---:|---:|
| **skeleton（当前）** | 111/111 | **111/111 (100%)** | 30/30 | 60/60 | 21/21 | 828,412 | **7,463** |
| keys | 95/111 | 80/111 (72.1%) | 24/30 | 35/60 | 21/21 | 1,129,337 | 14,117 |
| reference | 89/111 | 83/111 (74.8%) | 30/30 | 32/60 | 21/21 | 744,350 | 8,968 |
| omit | 111/111 | 94/111 (84.7%) | 26/30 | 47/60 | 21/21 | 815,241 | 8,673 |

各形态总 tokens 的差异不能直接当作成本优势：keys/reference 有生成失败提前停止，
少了未执行的变体；参考/omit 的每完整成功 token 均高于 skeleton。

## 3. 退化到哪

**边界就在 skeleton 之后：四种形态中只有当前 skeleton 保持 111/111 完整成功，
任意进一步精简都退化。** 退化的最早信号在 G 发布门（有 3 条自然语言条件约束、
多个 defVar 与 write_file），A 次之；C 排期（rawGen 原生 JS）四档均 21/21，
对元数据 schema 不敏感。各更激进形态之间并非单调排序，样本只有 5/5/3 trials，
不能把 keys < reference < omit 的次序当成稳定结论。

观察到的退化机制：

- **keys**：丢掉嵌套结构后模型开始猜错字段类型/路径。
  - A trial-04 生成期重复声明 defVar `allocation` 被拒，A 只完成 25/30 记录（其中1条A1不可保存）；
  - G 只记录49/60；trial-02/03 的 G1/G5/G7/G10/G12 等业务 output 错（文件往往正确）；
  - G trial-04 的 G5/G7/G10/G12 报 `unresolved variable releaseDest: path not found:
    steps.writeRelease.data.value.path; available fields: bytes, path` — 模型以为所有 step
    都返回 `data.value`，把 `write_file` 的返回结构猜错了；
  - G trial-05 生成期 `defVar deliveredText description.needs has invalid path` 被拒，
    只完成 G1，剩11变体缺失。
- **reference**：删除字段名/类型后仍能写出一些链，但生成更易产生非法 defVar。
  - A 30/30、C 21/21 完整；
  - G 两次生成被拒（重复 defVar `releaseText` / `finalText source.kind` 无效），
    记录38/60；trial-04 的 G5/G7/G10/G12 output 错；完整成功32/60。
- **omit**：完全不注入元数据 schema，覆盖率高（111/111记录）但业务正确率最低。
  - A 26/30、G 47/60，C 21/21；
  - G trial-01 的 G5/G7/G10/G12 报 `unresolved variable writeStatus: path not found:
    steps.writeDest.data.text`（模型猜 write_file 有 data.text）；
  - 多个 trial 的 G1/G5/G7/G10/G12 输出错误（target file 常已写对，
    说明模型会做动作但不知道 output/结果结构应如何取）。

结论：**当前 L1 skeleton 是已验证的最精简可用档；再删结构就开始在 G 上退化。
如果继续，不应改简版形状，而应尝试别的维度（例如交错密度、把规则从 system prompt
移到 schema）并重新做同样梯度。** 产品默认保持 `DescriptionsStripped` (skeleton)，
新开关只用于实验。

## 4. 验证

- 新增 `TestSchemaDisplay::simplifiedSchemaShapesProgressivelyDropStructure`，覆盖
  keys 只有顶层名、reference 只有根 type/description、omit 不注入元数据的编码结果；
  原 L0/L1 骨架与业务参数测试保持通过。
- 全量 C++ 测试 **27/27** 通过（clean rebuild 以避免 SchemaDisplayPlan 布局变化导致旧 obj）。
- 新增 console `--schema-shape` / `ULINCORE_SCHEMA_SHAPE`；harness manifest 记录 shape。
