# Schema 直觉：以减少 token 为目标的第二轮优化 · 七臂复测（2026-12-27）

## 二次优化（`optimized2` profile）

目标是**在不明显损失成功率的前提下进一步减少 token**，相对首次 `optimized`：

- 熟悉度保留更长：`familiarityHalfLifeTokens` 6000 → **12000**；
- 折扣更强：`familiarityDiscount` 0.15 → **0.20**；
- 影响上限：`familiarityMaxLogDiscount` ln(2) → **ln(2.5)**（最多减约 60% 完整名额；
  原上限约 50%）；
- 继续保持连续第 2 次成功使用起才考虑、无关调用不清零 streak；
- **全局完整 schema 预算**：`exposureBudgetRatio` 从 50% → **40%**，即 L2 全部
  元数据项的完整名额从约 `N*M/2` 收到 `ceil(N*M*0.4)`。这是 token 目标的第二个
  独立手段，不能把优化后的全部差异都归因于熟悉度。
- 熟悉度仍不影响 effectiveWeight，只影响完整名额。

## 七臂设置（171 次/臂）

A 5 trials、G 10 trials、C 3 trials；所有 ULinCore 臂使用共享状态
（`ULINCORE_SCHEMA_INTUITION_STATE`，A/G 分别跨 trial 共享）。无熟悉度臂使用
`ULINCORE_SCHEMA_FAMILIARITY=0`；无重排臂仅额外 `ULINCORE_SCHEMA_REORDER=0`。
七实例并行，`deepseek-flash`；严格成功=业务正确且 Intent 已保存。

| 臂 | 配置 | 实际记录/计划 | 严格成功/计划 | A | G | C | 总 tokens | tokens/记录 | tokens/严格成功 |
|---|---|---:|---:|---:|---:|---:|---:|---:|---:|
| l1 | 整工具 F/S 交替 | 171/171 | 156/171（91.2%） | 30/30 | 105/120 | 21/21 | **1,042,270** | 6,095 | **6,681** |
| nofam | 无熟悉度 L2，reorder 开，预算 50% | 149/171 | 135/171（78.9%） | 30/30 | 84/120 | 21/21 | 1,194,596 | 8,017 | 8,849 |
| optimized1 | 首次优化，reorder 开 | 171/171 | 160/171（93.6%） | 29/30 | 110/120 | 21/21 | 1,250,777 | 7,315 | 7,817 |
| optimized2 | 二次优化，reorder 开 | 171/171 | **162/171（94.7%）** | 30/30 | **111/120** | 21/21 | 1,168,857 | 6,835 | 7,215 |
| nofam-noreorder | 无熟悉度 + 无重排 | 171/171 | 148/171（86.5%） | 30/30 | 97/120 | 21/21 | 1,240,067 | 7,252 | 8,379 |
| optimized1-noreorder | 首次优化 + 无重排 | 149/171 | 141/171（82.5%） | 30/30 | 90/120 | 21/21 | 1,270,621 | 8,528 | 9,012 |
| optimized2-noreorder | 二次优化 + 无重排 | 149/171 | 138/171（80.7%） | 30/30 | 87/120 | 21/21 | 1,224,958 | 8,221 | 8,877 |

所有七臂 `guard_violations`=0。

按任务族的总 tokens（A / G / C）：

| 臂 | A | G | C |
|---|---:|---:|---:|
| l1 | 484,571 | 522,216 | 35,483 |
| nofam | 491,679 | 659,033 | 43,884 |
| optimized1 | 507,725 | 704,925 | 38,127 |
| optimized2 | 564,714 | 567,811 | 36,332 |
| nofam-noreorder | 553,603 | 645,925 | 40,539 |
| optimized1-noreorder | 556,646 | 675,000 | 38,975 |
| optimized2-noreorder | 551,057 | 640,899 | 33,002 |

## Token 结论

- **第二轮优化的方向有效，但仍未超过 L1 的 token 效率。**
  - optimized2 相对 optimized1：总 tokens -6.5%，tokens/严格成功 -7.7%
    （7,817→7,215），严格成功 +2（160→162）。
  - optimized2 相对 l1：总 tokens +12.1%，tokens/严格成功 +8.0%；
    但严格成功比 l1 多 6 个（162 对 156）。
  - L1 仍是本轮的 token 最优：1,042,270 tokens（且本轮跑满 171 条）、
    6,681 tokens/严格成功。
- **无熟悉度 l2 比首次/二次优化都贵**：tokens/严格成功 8,849；首次优化降到
  7,817（-11.7%），二次优化进一步降到 7,215。
- 无重排组内部：nofam-noreorder（8,379）优于 optimized2-noreorder（8,877）和
  optimized1-noreorder（9,012）；但开启重排的 optimized1/2 本轮成功率与 token
  效率都更好，说明 reorder 与熟悉度/预算的交互仍不稳定。
- optimized2 的 token 节省主要出现在 G：G tokens 704,925→567,811（-19.5%）；
  A 反而 507,725→564,714（+11.2%）。总 tokens 下降主要来自 G 与 C。
- 注意 optimized2 同时改了熟悉度参数和全局 40% 预算，**不能把 -7.7% 的
  tokens/成功全部归功于熟悉度**；基线预算削减对每个字段都生效。

## 熟悉度诊断（共享状态累计）

| 臂 | A 减少项/名额 | G 减少项/名额 | G reducedByItem |
|---|---:|---:|---|
| optimized1 | 4 / 8 | 5 / 10 | constraints 2、defConst 2、defVar 1 |
| optimized2 | 9 / 29 | 6 / 12 | constraints 4、defConst 2 |
| optimized1-noreorder | 11 / 21 | 7 / 14 | constraints 4、defVar 3 |
| optimized2-noreorder | 4 / 8 | 7 / 14 | constraints 1、defConst 2、defVar 4 |
| 无熟悉度各臂 | 0 / 0 | 0 / 0 | — |

- optimized2 的 A 名额减少从 8→29，G 从 10→12，说明更长的半衰期、更高折扣和
  更高上限确实增加了触发量；但总触发量仍很小（A+G 15 项 / 41 个名额）。
- 本次 token 下降更直接的来源是全局完整名额从 50% 收紧到40%；
  若要单独判断熟悉度参数的贡献，需要下一步拆开预算与熟悉度分别做对照。

## 结论

- 以 token 为目标的第二轮优化：**optimized2 优于 optimized1（-7.7% tokens/成功），
  但尚未优于 L1（+8.0% tokens/成功）**。
- 以成功数为目标：optimized2 最高（162/171）。
- 当前推荐：
  - 纯 token 优先：保留 L1；
  - 成功优先且能接受约 12% 额外总 token：optimized2 是有力的新候选；
  - 产品默认暂不切换，先拆开“40% 预算”和“更强熟悉度”做下一轮。
