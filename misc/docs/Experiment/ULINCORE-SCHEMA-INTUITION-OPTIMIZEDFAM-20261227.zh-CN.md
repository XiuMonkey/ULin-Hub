# Schema 直觉：略微优化熟悉度触发与影响 · 六臂复测（2026-12-27）

## 优化点（`ULINCORE_SCHEMA_FAMILIARITY_PROFILE=optimized`）

相对上一轮的 `moderate`：

- 连续使用次数不再因为“本次成功调用没填该元数据”而清零：现在统计的是
  **该元数据项连续成功使用的次数**，无关字段的成功调用不会打断它
  （`familiarityResetStreakOnNonUse=false`）；
- 门槛保持：`familiarityGrace=1`，即连续第 2 次成功使用起才考虑降低；
- 影响略增：`familiarityDiscount=0.15`（原 0.12），半衰期仍 6000 tokens；
- 增加影响上限：log 折扣最大 `ln(2)`，即熟悉度最多把该项完整名额约减半，
  不会把热门字段一路压到 0；
- 熟悉度仍只影响暴露名额/暴露比，不影响 `effectiveWeight` 或选谁。

## 实验设置

六个实验实例并行：原有四臂 + 优化后 + 优化后无重排。均为
`ULINCORE_SCHEMA_INTUITION_STATE` 指定的跨 trial 共享状态（A/G 分别共享；
每个 trial 仍重建 Intent）。A 5 trials、G 10 trials、C 3 trials（171 次/臂），
`deepseek-flash`，全新 workspace；严格成功=业务正确且 Intent 已保存。

| 臂 | 配置 | 实际记录/计划 | 严格成功/计划 | 严格成功/实际记录 | A | G | C | tokens | tokens/严格成功 |
|---|---:|---:|---:|---:|---:|---:|---:|---:|
| l1 | 普通整工具 F/S 交替 | 149/171 | 133/171（77.8%） | 89.3% | 30/30 | 82/120 | 21/21 | 1,070,224 | 8,047 |
| original-full | 未修改完整 L2（moderate 熟悉度，reorder 开） | 149/171 | 138/171（80.7%） | 92.6% | 30/30 | 87/120 | 21/21 | 1,415,826 | 10,260 |
| l2-nofam | 无熟悉度 L2（权重比例，reorder 开） | 160/171 | 129/171（75.4%） | 80.6% | 30/30 | 78/120 | 21/21 | 1,311,772 | 10,169 |
| original-noreorder | 未修改完整 L2，仅关闭 reorder | 149/171 | 128/171（74.9%） | 85.9% | 30/30 | 77/120 | 21/21 | 1,469,667 | 11,482 |
| optimized | 优化熟悉度 L2（reorder 开） | 149/171 | 123/171（71.9%） | 82.6% | 30/30 | 72/120 | 21/21 | 1,149,825 | 9,348 |
| optimized-noreorder | 优化熟悉度 L2 + 关闭 reorder | **171/171** | **161/171（94.1%）** | **94.1%** | 30/30 | **110/120** | 21/21 | 1,218,853 | **7,571** |

所有六臂 `guard_violations`=0。

## Token 消耗拆分

| 臂 | 总 tokens | tokens/实际记录 | tokens/严格成功 | 相对 L1（tokens/严格成功） | 相对 L1（总 tokens） |
|---|---:|---:|---:|---:|---:|
| l1 | 1,070,224 | 7,183 | 8,047 | 基线 | 基线 |
| original-full | 1,415,826 | 9,502 | 10,260 | +27.5% | +32.3% |
| l2-nofam | 1,311,772 | 8,199 | 10,169 | +26.4% | +22.6% |
| original-noreorder | 1,469,667 | 9,864 | 11,482 | +42.7% | +37.3% |
| optimized | 1,149,825 | 7,717 | 9,348 | +16.2% | +7.4% |
| optimized-noreorder | 1,218,853 | 7,128 | **7,571** | **-5.9%** | +13.9% |

按任务族拆分的总 tokens（A / G / C）：

| 臂 | A（warehouse） | G（gate） | C（schedule） |
|---|---:|---:|---:|
| l1 | 492,190 | 541,601 | 36,433 |
| original-full | 638,846 | 738,935 | 38,045 |
| l2-nofam | 627,030 | 649,601 | 35,141 |
| original-noreorder | 623,548 | 809,661 | 36,458 |
| optimized | 461,963 | 653,068 | 34,794 |
| optimized-noreorder | 502,740 | 680,560 | 35,553 |

- 原始总 token：l1 最低（1,070,224），optimized-noreorder 为 1,218,853。
  但 l1 仅有 149/171 条记录，optimized-noreorder 跑满 171；按每条记录平均，
  optimized-noreorder 7,128 反而略低于 l1 的 7,183。
- 更可比的指标是 **tokens/严格成功**：optimized-noreorder 7,571，比 l1 的
  8,047 低 **5.9%**；其他 L2 臂均比 l1 高 16%–43%。
- token 主要集中在 G（gate）和 A（warehouse）：optimized-noreorder 的 G 为
  680,560（55.8%）、A 为 502,740（41.2%）；C 仅 35,553（2.9%）。
- 该 token 数是 harness 记录到的模型 turn tokens，不含被生成失败中断后未落盘
  的消耗，因此不能只看总 tokens 判断成本；tokens/成功与每记录均值为准更稳定。

## 诊断计数（共享状态累计）

| 臂 | A reduced items / slots | G reduced items / slots | G reducedByItem |
|---|---:|---:|---|
| l1 | 0 / 0 | 0 / 0 | — |
| original-full | 10 / 19 | 15 / 27 | constraints 8、defConst 1、defVar 6 |
| l2-nofam | 0 / 0 | 0 / 0 | — |
| original-noreorder | 1 / 3 | 6 / 10 | constraints 4、defConst 1、defVar 1 |
| optimized | 4 / 6 | 10 / 20 | constraints 1、defConst 5、defVar 4 |
| optimized-noreorder | 6 / 12 | 8 / 16 | constraints 3、defConst 4、defVar 1 |

- 优化后确实出现了更多对**标签**的熟悉度减免（`tags.save`、`tags.defineOnly`），
  不再只有 `constraints`/`defConst`/`defVar`；说明“统计该元数据项自己的连续成功使用”
  比“任意调用未填就清零”更能触发。
- 但触发次数仍然很少：optimized A+G 共 14 项 / 26 个名额，占总请求中的几百分之一级别。
  这些微小变化无法单独解释 optimized-noreorder 与 optimized 之间 38 个成功的差距；
  两者主要差别仍是 reorder 策略与模型随机性。
- 上限保护使 `tags.*` 即使被减免也不会被压到零；当前实现仍然不会减少 `Intent`
  之外所有字段的结构约束，只减少短说明名额。

## 观察

1. **最优本轮是 optimized-noreorder：161/171（94.1%）、7,571 tokens/成功，六臂最好。**
   但 optimized（有重排）只有 123/171；同一熟悉度策略、仅差 reorder，结果相差 38。
   说明工具排列对这轮影响极大，也说明顺序优化在有些情况下可能害处大于好处。
2. **原完整 L2 本轮 138/171，仍高于 l1 的 133/171；无熟悉度 l2 本轮只有 129/171**，
   波动依然很大，无法用单轮得出熟悉度稳定收益。
3. **所有臂的 C 都 21/21**，tokens 都在 34k–38k 附近；C 的 rawGen authoring 不经过
   `TurnFulfiller::startStep::refresh`，仍不受 schema 直觉决策影响。
4. 与上一轮共享状态的完整 L2（146/171）相比，本轮 optimized 只有 123/171，
   再次显示模型生成期随机性主导指标。

## 结论

- “熟悉度影响暴露比 + 连续成功使用”的思路现在**确实有触发**，但触发量仍小，
  并且是否收益高度受 reorder 与模型随机波动影响。
- 本轮最强候选是 **optimized 熟悉度 + 无重排**（161/171、7,571 tokens/成功）；
  建议把它作为下一轮独立复测候选。目前产品默认仍保持 **L1**，暂不把 L2 设为默认。
- 若继续优化，应该先固定/消除工具重排的方差，再做更多 trials；单轮差异不足以
  把 161 与其他臂区分开。
