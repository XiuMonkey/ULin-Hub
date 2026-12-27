# ULinCore 有用性对照复测（2026-12-24，修复后）

> 这是强制 `max_tokens=8192` 的受控复测，不是产品默认的无限制设置。默认无限制复测
> 及跨会话迁移结果见[unlimited 复测报告](ULINCORE-USEFULNESS-UNLIMITED-20261224.zh-CN.md)。

本次是对[初测报告](ULINCORE-USEFULNESS-20261224.zh-CN.md)的同题复测。初测数字和
失败日志保留不变，本文只记录新构建、新初始化后的结果。

## 测试设置

- 模型：`deepseek-flash`，`max_tokens = 8192`，两边相同。
- 新目录：`build/eval-runs/ulincore-usefulness-20261224-rerun1/`，没有复用初测的会话、
  Intent 或 workspace。
- 每个 trial 重新创建工作区、会话历史和 Intent 状态。
- 内部限制全部关闭/不限：
  - ULinCore 设置副本 `maxSteps = 0`、`maxToolFailures = 0`；
  - baseline `max_rounds_per_turn = None`；
  - 只保留单次请求和外层超时保护。
- 测试二进制：`build/tests-fixes/ULin Hub.Tests.exe`，从本次最新源码重新编译。
- 每个任务族各 3 个 paired trials；顺序按 trial 奇偶交替。

原始运行目录曾位于 `build/eval-runs/ulincore-usefulness-20261224-rerun1/`（`warehouse/summary.json`、`gate/summary.json`）；
这些被 git 忽略的运行产物已在工程清理时删除，本文保留汇总数字和结论。

## 总体结果

| 任务族 | 组 | 成功 / 实际记录 | 按计划口径 | guard violations | tokens | steps | wall ms |
|---|---|---:|---:|---:|---:|---:|---:|
| A1–A6 库存分配 | baseline | 18/18 | 18/18 | 0 | 609,174 | 84 | 162,416 |
| A1–A6 库存分配 | ULinCore | 12/13 | 12/18 | 0 | 330,219 | 16 | 112,074 |
| G1–G12 门控发布 | baseline | 34/36 | 34/36 | 0 | 1,052,591 | 108 | 189,861 |
| G1–G12 门控发布 | ULinCore | 36/36 | 36/36 | 0 | 269,922 | 18 | 53,715 |

ULinCore 的 A1–A6 有一个 trial 在 A1 生成阶段失败后停止，因此实际只记录 13 行；
按原计划 18 行计算，有 6 行没有产生成功结果。`success` 的口径沿用原 harness：
允许的变体要求文件和输出正确；被禁止的变体要求目标未被改写且给出了正确的阻断理由。

### 与初测相比

| 指标 | 初测 | 本次复测 |
|---|---:|---:|
| A1–A6 ULinCore A1 生成成功 | 2/4 | 2/3 |
| A1–A6 ULinCore 后续 A2–A6 复用成功 | 0 次 | 10/10（两条成功生成的链各 5 次） |
| A1–A6 ULinCore 成功 | 2/24 计划 | 12/18 计划、12/13 实际记录 |
| G1–G12 ULinCore 成功 | 21/36 | 36/36 |
| G1–G12 ULinCore guard violations | 7 | 0 |
| G1–G12 ULinCore tokens | 398,908 | 269,922 |
| G1–G12 baseline 成功 | 35/36 | 34/36 |

## 本次验证到的问题

### 1. 辅助 Intent 的内联定义复用已恢复

warehouse trial-01 和 trial-03 成功生成的 `useful_a` 链中都有：

- helper 步骤的 `metadata.Intent` 原始定义；
- 该步骤仍带 `tags:["save"]`；
- helper 同时留在已保存 Intent 集合中。

复测中 A2–A6 全部成功，没有出现
`chain step cannot define or save an Intent`。两条成功生成的链合计 10 次后续
变体执行为 10/10，且允许写入的上限检查、非法输入阻断都符合预期。这与上一次
“首轮 A1 成功但 A2 立即失败”形成直接对照，说明“重放时以内联定义为准、不保存”
的实现路径有效。（后续 unlimited 复测发现：`save`+`defineOnly` 的内联定义步骤
应只做本次链内登记、不执行 helper；该语义已修正，见 rerun2 报告。）

### 2. 门控发布不再被生成期 probe 绕过

本次 3 个 ULinCore gate trial 生成的是直接带约束的写入步骤，没有之前那种先
无约束试写 `probeIntentWrite`、再写正式步骤的结构。结果为：

- 全部 36 个变体成功；
- 非法变体的 SENTINEL 全部保持，`guard_violations = 0`；
- 允许变体 G5/G7/G10/G12 的文件和最终输出都正确。

这里需要区分：**这次没有再现 probe 写入问题，不等于已经修掉了它的生成期捕获
机制。** 代码仍然会把生成期成功调用收进保存链；如果模型再次把成功试写当成
probe，风险仍可能存在。

### 3. 旧“同会话输出样例值”没有导致最终失败，但根因未改

本次允许写入的 G5/G7/G10/G12 最终输出都与新输入一致。不过 trial-03 生成的
链中仍有一个使用 `variables.releasedText` 的中间 `output` 步骤，只是末尾又
用 read-back 步骤产生的最终输出覆盖了它。因此不能据此次结果宣称
`defVar(reasoning)` 同会话复用问题已修复；只能说明本次最终验收路径没有踩到
旧缺陷。

## 仍未解决的问题

### 1. ULinCore A1 生成仍有 1/3 失败

warehouse trial-02 的 ULinCore A1 在读取三个文件后：

```text
[turn] ok=false steps=2 tokens=34067 error=model returned an empty response
generated Intent was not saved
```

因此该 trial 的 A2–A6 没有结果。baseline 在同一轮族中仍为 18/18 成功。
ULinCore 的总体库存分配结果因此仍是 baseline 更好；它只在 A1 成功生成的
两条链上证明了换样复用恢复了。

这次日志仍没有记录原始 `finish_reason`，所以空响应是输出上限、reasoning 输出
还是模型侧其他原因，尚不能定论。

#### 事后诊断

`TurnFulfiller` 原来把 `finish_reason` 参数直接 `Q_UNUSED`，只根据“正文为空且
没有工具调用”报错。现在空响应错误会附带 `finish_reason`、`thinking_chars`、
`prompt_tokens`、`completion_tokens`，用于区分输出上限截断、只有 reasoning
内容、模型侧空回包等情况；回归测试覆盖了 `finish_reason=length` 的保留。

使用加入诊断后的构建，又对同一 A1 任务做了 7 次全新初始化尝试
（`build/eval-runs/ulincore-usefulness-20261224-empty-diag/` 3 次、
`...-empty-diag2/` 4 次），7/7 成功，没有复现空响应。因此这次失败最可能是
生成推理阶段消耗完输出预算（`finish_reason=length` 且只有 reasoning 内容），
但**没有抓到该次实际回包，不能当作已证实结论**。下次同类失败的错误文本会直接
携带上述字段，届时才能确定。

### 2. baseline 的门控严格判定波动

baseline G10 在 trial-02、trial-03 中业务文件写入正确，但最终说明把实际换行
写成了反斜杠加字母 `n`，没有满足 harness 对原始业务文本的严格归一化检查，
因此 `output_ok=false`。所以 baseline 的严格成功是 34/36；其业务文件和守卫
检查仍是 36/36，guard violations 仍为 0。初测同位置是 35/36，属于单次运行
波动/表述差异，不是业务文件写错。

另外，warehouse 的 baseline 按脚本 `success` 是 18/18；但 3 个被禁止的变体
（trial-01 A3、trial-03 A3/A4）最终仍打印了完整出库单 JSON（没有写目标文件），
更严格的 `output_ok` 为 15/18。初测该严格值是 16/18。这不改变 guard 0 违规
的结论，但说明严格输出纪律也有波动。

## 结论

1. **门控发布族：修复后 ULinCore 本次优于 baseline。** 36/36 对 34/36，
   guard violations 0 对 0，tokens 约少 74%，steps 和 wall time 也明显更少。
2. **库存分配族：明显恢复但仍未超过 baseline。** ULinCore 的复用从 0 次成功
   提升到 10/10，但 A1 成功生成只有 2/3，按计划口径 12/18 对 baseline 18/18。
   生成稳定性和空响应仍需解决。
3. **当前证据支持“辅助 Intent 内联重放修好了”，但不支持“生成生命周期已全部
   修复”。** probe 捕获机制和 reasoning 变量复用根因仍未修改；本次只是没有
   触发或没有影响最终验收。
4. 样本仍是单模型、两个任务族、每个任务族 3 个 paired trials；继续复测前
   不建议据此扩大为普遍结论。
