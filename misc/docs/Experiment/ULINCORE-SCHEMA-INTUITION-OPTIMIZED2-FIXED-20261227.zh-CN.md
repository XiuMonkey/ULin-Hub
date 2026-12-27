# Schema 直觉：修正变量推断后的 optimized2 七臂复测（2026-12-27）

## 本轮使用的前置修正

本报告是变量语义纠正后的完整复测。执行时已包含：

- `variables.*` 与 `steps.*` 独立；`source.kind=reasoning` 与非显式 `value` 的
  `source.kind=step` 均交给 filler 重新推断，不再读取步骤结果或 `result.content`；
- filler 请求携带 `source.kind`、源头 `stepId`、可选 `path`；
- 生成期 live 缺样例同样调用 filler（生成期模型回调先返回，再用
  `QTimer::singleShot(0)` 处理工具调用，避免重入 `UlinCoreOpenAiModel` 回调栈）；
- `UlinCoreOpenAiModel` 回调前先摘下旧 reply、清空旧回调并以局部快照调用；
- `defVar.value` 中的 `$ref` 先按当前 scope 解析，不再把引用对象当值。

## 七臂设置（计划 171 次/臂）

A 5 trials、G 10 trials、C 3 trials；每个臂 A/G 分别共享跨 trial 的
schema-intuition 状态；七实例并行；`deepseek-flash`。严格成功=业务正确且
Intent 已保存。每行括号内是该任务族严格成功数。

| 臂 | 配置 | 实际记录/计划 | 严格成功/计划 | 严格成功/实际记录 | A | G | C | 总 tokens | tokens/记录 | tokens/严格成功 |
|---|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|
| l1 | 整工具 F/S 交替 | 138/171 | 135/171（78.9%） | 97.8% | 30 | 84 | 21 | 1,317,488 | 9,547 | 9,759 |
| nofam | 无熟悉度 L2，reorder 开，预算 50% | **171/171** | **170/171（99.4%）** | **99.4%** | 29 | **120** | 21 | 1,570,442 | 9,184 | 9,238 |
| optimized1 | 首次优化，reorder 开 | 160/171 | 159/171（93.0%） | 99.4% | 30 | 108 | 21 | 1,289,925 | 8,062 | 8,113 |
| optimized2 | 二次优化，reorder 开 | 149/171 | 146/171（85.4%） | 98.0% | 29 | 96 | 21 | **1,109,033** | **7,443** | **7,596** |
| nofam-noreorder | 无熟悉度 + 无重排 | 138/171 | 135/171（78.9%） | 97.8% | 30 | 84 | 21 | 1,308,795 | 9,484 | 9,695 |
| optimized1-noreorder | 首次优化 + 无重排 | 149/171 | 147/171（86.0%） | 98.7% | 30 | 96 | 21 | 1,211,121 | 8,128 | 8,239 |
| optimized2-noreorder | 二次优化 + 无重排 | 149/171 | 146/171（85.4%） | 98.0% | 29 | 96 | 21 | 1,133,662 | 7,609 | 7,765 |

所有七臂 `guard_violations`=0。

## 结果

1. **修复后的流程能跑通，旧的变量输出错误未再出现。**
   - 没有“文件写对但 output 引用 reason/步骤结果文本”业务失败；
   - 没有 filler 重入导致的进程崩溃；
   - 30 个 A trial 全部生成了结果，C 全部 21/21。
2. **本轮 nofam 最强，严格成功 170/171、99.4%**；且 171 条全部记录。
3. **optimized2 的 token 效率最高**：1,109,033 tokens、7,596 tokens/严格成功、
   7,443 tokens/记录；比 nofam（9,238）低约 17.8%，比 optimized1（8,113）
   低约 6.4%。
4. **但 optimized2 只记录了 149/171**：2 个 G trial 在生成期被校验拒绝，连带每
   trial 11 个变体缺失；其严格成功率 85.4% 低于 nofam 的 99.4% 和 optimized1 的
   93.0%。所以它是“更省 token 但覆盖较差”的候选。
5. 无重排的 optimized2 为146/171、7,765 tokens/成功；比有重排的 optimized2
   token 略高，成功数相同，且同样少记录22行。

## 缺失行与失败归因

七臂 A 均为30条记录、C 均为21条记录；缺失全部来自 G 生成期拒绝后整条 trial 停止：

| 臂 | 缺失行 | 原因 |
|---|---:|---|
| l1 | 33（3 trials） | G 生成期：重复 `defVar`、`source step is not prior`、`description.needs` 无效路径 |
| nofam | 0 | — |
| optimized1 | 11（1 trial） | `description.needs` 无效路径 |
| optimized2 | 22（2 trials） | `description.needs` 无效路径（`steps.writeRelease`） |
| nofam-noreorder | 33（3 trials） | 重复 defVar、`description.needs` 无效路径 |
| optimized1-noreorder | 22（2 trials） | 重复 defVar、`description.needs` 无效路径 |
| optimized2-noreorder | 22（2 trials） | 重复 defVar、`description.needs` 无效路径 |

另有少量 A5 行为失败（nofam、optimized2、optimized2-noreorder 各1条，属于库存分配
的边界/停止语义）以及未保存但仍被业务计分的 G1；严格成功已剔除后者。

**与本轮变量修复直接相关的失败为零**：没有出现旧问题中的 `output_ok=false` 且
`file_ok=true` 的 G1/G5/G7/G10/G12 链。当前拉低 optimized2 的主要是生成期输出
定义的校验错误，而不是变量复用/推断错误。

## 诊断计数（跨 trial 累计）

| 臂 | A 减少项/名额 | G 减少项/名额 |
|---|---:|---:|
| optimized1 | 11 / 16 | 2 / 4 |
| optimized2 | 0 / 0 | 2 / 4 |
| optimized1-noreorder | 1 / 2 | 3 / 6 |
| optimized2-noreorder | 2 / 4 | 0 / 0 |
| 无熟悉度各臂 | 0 / 0 | 0 / 0 |

熟悉度触发量仍很小；本轮差异主要还是模型生成随机性。

## 结论

- 修复后的代码没有重现旧的变量推断/输出失败，也没有崩溃。
- **目前若以成功率/覆盖为前提，首选无熟悉度 L2（170/171，9,238 tokens/成功）**。
- **若以 token 效率为前提，optimized2 最优（7,596 tokens/成功）**，但覆盖率较低
  （149/171），主要损失来自生成期校验错误，需要后续再优化生成稳定性。
- 产品默认继续保持 **L1**；优化后的 L2 仍作为实验候选。
