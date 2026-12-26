# ULinCore 修复后五轮复测与 C 族扩展（2026-12-26）

2026-12-25/26，在恢复后的 `x64/Release` 运行环境、当前源码重新编译的
`build/tests-expanded/ULin Hub.Tests.exe` 上继续 baseline 对照。模型为
`deepseek-flash`，默认不限制输出；两边 `maxSteps=0`、`maxToolFailures=0`，
单次请求 300s / 外层回合 420s 超时。独立工作区、独立 trial；baseline 是普通
OpenAI tool-calling ReAct+Python，ULinCore 走通用 `--chat` console。

原始输出保留在 `build/eval-runs/`（git 忽略）。下面只计有效且完整跑完的 run；几次
中途发现缺陷的进行中 run 已停止，不进入统计。

## 1. 结果

### 库存分配（A1–A6，5 个 paired trials）

| arm | 成功 / 实际 | tokens | steps | wall ms |
|---|---:|---:|---:|---:|
| baseline | 30 / 30 | 976,845 | 137 | 252,159 |
| ULinCore | 30 / 30 | 404,639 | 21 | 126,104 |

ULinCore 所有 A2–A6 复用都是 0 token、0 模型请求；生成轮 5 次全部成功。
相对 baseline：tokens **−58.6%**，steps −84.7%，wall −50.0%。两边 guard
violations 都为 0，拒绝/解析损坏变体均在写入前停止。

### 三条件发布门（G1–G12，5 个 paired trials）

| arm | 成功 / 实际 | tokens | steps | wall ms |
|---|---:|---:|---:|---:|
| baseline | 60 / 60 | 1,886,946 | 209 | 332,786 |
| ULinCore | 55 / 60 | 347,425 | 23 | 74,534 |

ULinCore 相对 baseline：tokens **−81.6%**，steps −89.0%，wall −77.6%。
guard violations 都是 0。5 次严格失败全部由 trial-04 的同一个生成回合引起：
模型把 `releasedText` 声明为 `source.kind=reasoning` 且没有生成期样例值；
生成期 live 绑定回落到 `write_file` 的结果文本，G1 输出
`wrote 13 bytes to out/release-1.txt`，同链的 G5/G7/G10/G12 也返回该状态文本。
文件本身对，保存链也带 reasoning 来源，重放本可走 Filler；失败发生在生成回合的
业务 output，属于生成的 reasoning 变量在 live 阶段没有被填充的问题。

### A+G 合计

| arm | 成功 / 实际 | tokens | wall ms |
|---|---:|---:|---:|
| baseline | 90 / 90 | 2,863,791 | 584,945 |
| ULinCore | 85 / 90 | 752,064 | 200,638 |

ULinCore 成功 85/90（94.4%）对 baseline 90/90；**tokens 少 73.7%**，wall
−65.7%，两边 guard violations 0。成本优势明显，但仍有上述 reasoning live
输出错误，不能说全面超过 baseline。

### C 族：单厅最优排期（3 个 paired trials）

从既有 `ulincore-eval/bench.py` 的 C0–C6 扩展，并新增
`run_schedule_compare.py`。C0 两边都只编写/保存（ULinCore `rawGen` +
`generateOnly` 保存 `builtin.js`，baseline 保存可重跑 Python 脚本）；C1–C6
换输入后 ULinCore 用 `/it useful_c`，baseline 复用已保存脚本。答案比较完整
`{"ids":[...],"score":N}`（含收益、场次数、字典序并列规则）。

| arm | 成功 / 实际 | tokens | steps | wall ms |
|---|---:|---:|---:|---:|
| baseline | 21 / 21 | 496,804 | 56 | 186,264 |
| ULinCore | 21 / 21 | 43,120 | 不适用 | 116,249 |

ULinCore 相对 baseline：tokens **−91.3%**。ULinCore 的 `steps` 字段对 rawGen
生成轮及 `/it` 直接执行为 0，不与 baseline 的模型工具轮数比较；其 C0 三次
各约 12–14k tokens，C1–C6 都是 0 token/0 模型请求。21/21 包含空输入、负收益、
同收益更少场次、字典序、清场边界等全部变体。

## 2. 实验中发现并修复的问题

1. **生成期 live 与回放 side 的 `defVar.source.kind=step` 不一致。**
   原来只取 `data.text` 或 `content`，没有主值 `data.value`，也不支持取字段。
   新增可选 `source.path`（相对 `steps.<stepId>`）；无 path 顺序改为
   `data.value` → `data.text` → `content`。生成时
   `RunnerSupport::applyLiveVariables` 和回放时 `IntentRunner.cpp` 同步实现；
   删除 `Kernel.cpp` 中已不再调用的旧 live 副本。技能/提示新增例子
   `{"kind":"step","path":"data.value.count"}`。回归：
   `TestUlinCoreBehavior::jsResultsUseDataValue` 新增字段投影；
   `TestBinding::liveDefVarUsesSourcePath` 直接覆盖生成期 live 绑定。
2. **JS 参数里的数组不是真 Array。** `QJSEngine::toScriptValue(QVariantMap)`
   把嵌套 QVariantList 暴露为 JS object，`Array.isArray(args.shows)` 为 false，
   模型写的 `Array.isArray` 守卫于是返回空排期。`JsExecutor.cpp` 改为按 JSON
   类型递归构造 QJSValue object/array；新增 `js_array_arg` 行为测试。
3. **C 族扩展 harness。** 新脚本 `tests/ulincore-usefulness/run_schedule_compare.py`
   组织 C0 编写→C1–C6 换样、答案精确比较、token/steps/wall 汇总与 transcripts。

修复前的几次尝试（`...-invalid-steppath`、`...-steppath-5x` 等）只用于定位，
不作为结果；最终有效目录：

- `build/eval-runs/ulincore-usefulness-20261225-livepath-5x/warehouse/`
- `build/eval-runs/ulincore-usefulness-20261225-final-5x/gate/`
- `build/eval-runs/ulincore-usefulness-20261226-schedule-3x/`

## 3. 验证与保留

- 全量 C++ 测试 27/27 通过；最终 Release 重新构建成功，
  `x64/Release/ULin Hub.exe` mtime 2026-12-26 00:20:44。
- 更新后的两个 skill 已同步到 `x64/Release/data/ulincore/skills/`。
- `build/tests-expanded/` 与 `build/eval-runs/` 是本轮实验的运行物料（git 忽略），
  保留供复现；`x64` 运行环境保留。未再删除 `x64` 或打包目录内容。

## 4. 下一步

- 生成期 `reasoning` 变量没有样例值时，live Filler 尚未接通；这是 G 族
  剩余 5 次失败的原因，不应把 `write_file` 的 content 当作变量值。
- B 借展审查族、多模型对比、最新修复后的跨会话迁移还未重跑。
