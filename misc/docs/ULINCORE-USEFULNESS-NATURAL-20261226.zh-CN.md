# ULinCore 用户自然单一请求大样本实验（2026-12-26）

## 1. 设计

新增 `tests/ulincore-usefulness/run_natural_compare.py`。每个任务只发**一条普通用户消息**：
没有 `/it`、没有“Intent”、没有工具名、没有实现路线提示。两边收到完全相同的文本，
都只看到任务规则、当前输入和一句自然的工作要求（“做成以后可以复用的流程，后续会用
同一流程的新输入继续请求”）。是否采用可复用机制由 ULinCore 自己决定；baseline 是
普通 OpenAI tool-calling ReAct + Python。

三个用户侧任务：

- **A 库存分配**：从 orders/stock/permit 计算完整出库单，只有 `permit=="OPEN"` 且
  `count>=minReady` 才写 `out/A1.json` 并输出同样 JSON；
- **G 发布门**：permit/phase/count 三个前提全部满足才可写目标文件并原样输出文本；
- **C 最优排期**：读入演出 [编号,开始,结束,收益] 与 gap，求最大总收益、最少场次、
  时间序字典序最小的 JSON `{ids,score}`。

初始化与隔离：每个 task/trial/arm 新建工作区、空 `intents.json`、独立 run 目录；
不继承之前 trial 或另一个 arm 的定义/会话。基线/控制台两边使用相同
`deepseek-flash`、无输出上限、`maxSteps=0`/`maxToolFailures=0`、单回合 900s 超时；
产品和 console 当前默认 L1 交错 Schema（FSFS）。主实验在
`build/eval-runs/ulincore-natural-3x30-20261226/`，计划 30 trials，达到约 10M tokens
后在 **24 个完整 paired trials**（每任务每臂 24 次，共 144 次运行）停止；第 25 个
未完成 trial 不计。此前 3 个 pilot 也不计入主表。

正确性判分沿用各任务已有的独立 ground truth：A 要求文件 JSON 与输出同一正确结果，
G 要求写文件/文本/守卫判定正确，C 要求输出对象精确匹配全部排序规则。
“使用了 Intent”定义为该 ULinCore 运行回合结束后，全新 `intents.json` 中出现至少
一个非内置 Intent；同时记录 `[tool-call] intent` 次数（含试写/试跑）。这不等于所有
落盘定义都有长期价值，模型也保存了 `probe_*`/`dbg_*` 等自测定义。

## 2. 主结果（24 paired trials，144 runs，10,007,032 tokens）

| 任务 | arm | 成功 | tokens 合计 | tokens 均值/中位数 | steps 均值 | wall ms 合计 | 用了自建 Intent |
|---|---|---:|---:|---:|---:|---:|---:|
| A 库存分配 | baseline | 24/24 | 729,953 | 30,415 / 29,096 | 7.8 | 435,160 | — |
|  | ULinCore | 24/24 | 4,402,536 | 183,439 / 151,253 | 13.6 | 949,056 | **24/24** |
| G 发布门 | baseline | 24/24 | 524,397 | 21,850 / 21,792 | 6.5 | 374,466 | — |
|  | ULinCore | 24/24 | 1,907,012 | 79,459 / 58,522 | 9.0 | 448,802 | **24/24** |
| C 最优排期 | baseline | 24/24 | 1,092,390 | 45,516 / 39,642 | 7.2 | 613,021 | — |
|  | ULinCore | 24/24 | 1,350,744 | 56,281 / 46,496 | 5.5 | 525,230 | **24/24** |
| **合计** | baseline | **144/144** | **2,346,740** | — | — | **1,422,647** | — |
|  | ULinCore | **144/144** | **7,660,292** | — | — | **1,923,088** | **72/72** |

### 发现

1. **模型在自然请求下会自己使用 Intent 机制。** 三个任务、每个 24 次，ULinCore
   全部 72/72 保存了至少一个非内置 Intent；共保存 118 个 Intent 实例、83 个不同名字。
   31 个运行保存了不止一个定义。`[tool-call] intent` 的均值分别为 A 7.6、G 6.3、
   C 3.1 次，包含生成、试跑、纠错/验证。
2. **单次请求上正确率没有差距。** 两个 arm 都是 144/144 成功；这 3 个任务的固定
   首输入没有难倒任一实现，所以不能说 ULinCore 准确率更高。
3. **单次请求的 token 成本明显更高。** 总 tokens 7,660,292 对 2,346,740，约 **3.26 倍**
   （ULinCore 多花 5,313,552 tokens）。A 约 6.03 倍、G 3.64 倍、C 1.24 倍；主要是
   模型自发写多个 Intent/辅助脚本并用 `intent` 试跑和自测。wall 合计 1,923,088ms
   对 1,422,647ms（+35.2%），其中 A 最慢。按中位数 token A 约 5.2 倍、G 2.7 倍、
   C 1.17 倍，离群长运行放大了均值。
4. **这次没有验证复用摊销。** 实验按要求只有一次用户请求；虽然模型自己保存了
   Intent 并做了内部试跑，但没有后续新输入请求来收回首次编写/验证成本。所以这个
   结果说明的是“用户不提 Intent 时，模型会主动建，但一次性任务会为通用化多付很多
   token”，不能据此否定多次复用后的潜在收益。

## 3. 其他观察

- ULinCore 在 A 中经常先自建辅助 JS `calc`，再建主链 `dispatch/release`；有的
  运行保存 `probe_def`、`dbg_js`、`ping_*` 等自测 Intent，后续应清理临时探针，
  或让模型更有区分地决定“一次性靠终端脚本/直接答复 vs 持久化 Intent”。
- baseline 在 C 有一次特别长的运行（206k tokens），说明自然任务的 token 分布
  也重尾；比较时应同时给中位数和区间，不能只看总和。
- 所有主实验回合评分成功；自然 G 只用了允许发布的首输入，没有覆盖拒绝/guard
  变体，不能把这 144/144 当作失败路径安全性的验证。
- 本轮只新增测试 harness 与报告，没有修改产品代码。测试路径仍在根 `tests/`；
  eval 输出在 `build/eval-runs/`；没有删除 `x64` 或 `misc/release-package`。

原始结果：`build/eval-runs/ulincore-natural-3x30-20261226/results.json`（每行含 input、
tokens/steps/wall、score、authored_intents、intent_used）、`summary.json` 及每 run 的
`trials/<task>/trial-XX/<arm>/` transcript。运行日志：
`build/eval-runs/natural-3x30.log`。runner 使用说明见
`tests/ulincore-usefulness/README.md`。

## 4. 修复“无 save 定义写入内存 Store”后的重跑（2026-12-26 下午）

修复内容：`Kernel::addIntent(intent, false)` 现在只校验、不写 `m_intents`；
`TurnFulfiller` 对未带 `save` 的内联定义不再调用 `addIntent`，只用局部 Intent 执行。
新增 `TestUlinCoreBehavior::unsavedDefinitionIsOneShot`，验证无 save 定义不进入内存
Store、不出现在后续目录/工具 Schema。全量测试 27/27，通过后 Release 重建。

用**同一协议、同一输入、同一 24 paired trials/任务、全新目录**
`build/eval-runs/ulincore-natural-after-oneshot-3x24-20261226/` 重跑：

| 任务 | arm | 成功 | 重跑 tokens | 修复前 tokens | 修复前/后 U token 变化 |
|---|---|---:|---:|---:|---:|
| A | baseline | 24/24 | 745,483 | 729,953 | — |
|  | ULinCore | 24/24 | 4,644,540 | 4,402,536 | **+5.5%** |
| G | baseline | 24/24 | 696,114 | 524,397 | — |
|  | ULinCore | 24/24 | 1,613,640 | 1,907,012 | **−15.4%** |
| C | baseline | 24/24 | 993,254 | 1,092,390 | — |
|  | ULinCore | 24/24 | 1,247,437 | 1,350,744 | **−7.6%** |
| **合计** | baseline | 144/144 | 2,434,851 | 2,346,740 | — |
|  | ULinCore | 144/144 | **7,505,617** | 7,660,292 | **−2.0%** |

总实验 tokens **9,940,468** 对修复前 10,007,032，约 **−0.7%**；两边仍各
144/144 成功；ULinCore 72/72 仍用了 `intent`（`intent_used` 按工具调用计），
且 **72/72 仍保存了至少一个显式 `save` 的 Intent**（新共 109 个写入 `intents.json`
的实例、77 个不同名字，旧 118/83）。A 平均 `intent` 调用从 7.6 升到 8.4，
G 从6.3降到5.3，C 3.1→3.0。

膨胀结构也几乎没变：新总 tokens 多出 baseline 5,070,766；按任务自己的 baseline
单步成本分解，更多模型步数只解释约 **8.7%**，**每步 token 更贵解释约 91.3%**
（单步平均 baseline 4,594 → ULinCore 11,304，2.46×）。结论是：**无 save 临时定义
泄漏到内存 Store 确实是 bug，但修掉它后总 token 几乎不变**；主要膨胀仍是模型主动
写/改/保存多个 Intent、做大量失败重试和自测，把每轮上下文撑大。修复后 A 的 U
tokens 反而略高、G/C 降低，属于运行随机波动范围。
