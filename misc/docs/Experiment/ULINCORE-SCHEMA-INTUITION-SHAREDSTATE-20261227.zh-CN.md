# Schema 直觉：共享状态 + 诊断计数四臂实验（2026-12-27）

## 为验证熟悉度补上的四项

1. **持久化 schema-intuition 状态**：`AgentConsole` 现在读取
   `ULINCORE_AGENT_SCHEMA_INTUITION`（默认与 intents 同目录的
   `schema-intuition.json`），并调用 `kernel.setSchemaIntuitionPath()`。
2. **跨 trial 复用同一状态**：harness 的 `ConsoleProcess` 在设置
   `ULINCORE_SCHEMA_INTUITION_STATE` 时把该路径传给每个 console；本轮 A/G 的
   5/10 个 trial 共享同一状态文件；每个 trial 的 Intent 仍重新生成/重新开始，
   但 familiarity、streak、基权、统计、诊断计数会跨 trial 保留。
3. **诊断计数持久化**：`SchemaIntuitionDiagnostics` 记录 `refreshes`、
   `weightedRefreshes`、`familiarityThresholdHits`、`familiarityReducedItems`、
   `familiaritySlotsRemoved`、`maxStreak`、`reducedByItem`，随
   `schema-intuition.json` 保存/加载。可直接看“熟悉度实际减少了多少次/多少名额”。
4. **真实多轮生成的机会**：保留已有 A5/G10/C3、每 trial 生成一次模型对话 +
   后续重放的结构，但跨 trial 的重复生成共享状态；不再只看单次生成区间。

## 四臂设置与结果（171 次/臂）

A 5 trials、G 10 trials、C 3 trials，全部使用共享状态（A/G 的 state 如
`<arm>/warehouse-state.json`、`<arm>/gate-state.json`）。约 00:57 启动的四臂：
l1、完整 L2（moderate 熟悉度）、无熟悉度 L2、无重排 L2（moderate 熟悉度）。

| 臂 | 实际记录/计划 | 严格成功/计划 | 严格成功/实际记录 | A | G | C | tokens | tokens/严格成功 |
|---|---:|---:|---:|---:|---:|---:|---:|---:|
| l1 | 149/171 | 134/171（78.4%） | 89.9% | 30/30 | 83/120 | 21/21 | 1,111,247 | 8,293 |
| 完整 l2 | 171/171 | 146/171（85.4%） | 85.4% | 30/30 | 95/120 | 21/21 | **1,110,970** | **7,609** |
| 无熟悉度 l2 | 160/171 | 144/171（84.2%） | 90.0% | 30/30 | 93/120 | 21/21 | 1,491,681 | 10,359 |
| 无重排 l2 | 171/171 | **149/171（87.1%）** | **87.1%** | 30/30 | 98/120 | 21/21 | 1,405,419 | 9,432 |

四臂 `guard_violations`=0。

## 诊断结果：熟悉度确实触发，但仍非常少

从共享状态文件最终 diagnostics（每个任务重复 trial 累计）：

| 臂 | A 的 weighted refreshes | A 减少项/名额 | G 的 weighted refreshes | G 减少项/名额 | G 减少分布 |
|---|---:|---:|---:|---:|---|
| l1 | 0 | 0 / 0 | 0 | 0 / 0 | —（L1 不使用 S） |
| 完整 l2 | 22 | 1 / 2 | 37 | 9 / 14 | constraints 5、defConst 4 |
| 无熟悉度 l2 | 32 | 0 / 0 | 41 | 0 / 0 | —（熟悉度关） |
| 无重排 l2 | 25 | 0 / 0 | 49 | 10 / 16 | Intent 1、constraints 6、defConst 1、defVar 2 |

- 即使共享状态跨 5–10 trials，`familiarityReducedItems` 也只有 A 1 次、G 9–10 次；
  `familiaritySlotsRemoved` 仅 A 2 个、G 14–16 个完整名额（在总数上很小）。
- 触发的项只有 `Intent`、`constraints`、`defConst`、`defVar`；所有 `tags.*`
  没有发生一次熟悉度降比。最大 streak 也只有 2–4。
- `familiarityThresholdHits`：完整 l2 的 A=4、G=6；无重排 l2 A=2、G=10。
  说明“达到连续门槛”虽然偶尔发生，但门槛到了后 familiarity 衰减、无后续刷新或
  名额 floor 没有变化，仍只剩极少数实际 reduce。
- `streak` 在每个成功工具调用后会按每个未填写的元数据项清零；即便跨 trial 保留了
  旧的 familiarity 数值，新的生成步骤中普通调用也会马上清掉它，所以共享状态也无法
  让大多数项连续积累。

## 解读

- 本轮完整 L2 跑满 171、146/171 成功、tokens/成功 7,609，是 token 效率最好的一臂；
  无重排 L2 149/171 是成功数最高。两者比 l1 的 134/171 看起来更好。
- 但**不能把这归功于熟悉度**：诊断证明它总共只减少了 A 2 个、G 14 个完整名额，
  且 L1 本轮实际记录只有 149/171（G 出现生成失败缺行），而上一轮同样的完整 L2
  在全新状态下只有 102/171。单轮 171 次仍被模型随机性主导。
- 无熟悉度 l2 本轮虽然 144/171，但 tokens 高达 1,491,681；tokens 也受模型步骤数
  随机影响，不能仅凭这一轮确定完整 l2 的 token 优势稳定。
- C 的 rawGen authoring 不经过 `TurnFulfiller::startStep::refresh`，本轮 C 没有
  生成 state 文件，也没被 schema 直觉的刷新覆盖；C 的差异属于噪声/无关路径。

## 结论

- 共享状态、诊断计数、跨 trial 机制都已真正接上；**诊断表明熟悉度机制仍然
  “能触发但触发量极少”，所以不能期望它带来明显的成功/token 收益。**
- 当前最稳的仍是 **L1 默认**；完整 l2 是值得继续复测的候选（本轮 146/171、
  7,609 tokens/成功），但需要更多 trial 或同一模型种子的配对，才能判断它与
  l1/无重排 l2 的差异是否真实。
- 若要熟悉度真正有用，下一步需要解决：
  1. streak 太容易被普通调用清零（可按“被展示且模型正确填写”的事件计温，
     而不是每次没填就清零）；
  2. 只对出现过的字段降比，且减少的名额应集中在仍可见的重复上下文，而不是
     少量全局名额；
  3. `tags.*` 几乎从未连续命中，需要单独的标签熟悉度策略。
