# ULinCore 有用性对照实验

这个目录比较两条真实 Agent 路线，而不是只看编码器或单一功能的单元测试：

- **baseline（非 ULinCore）**：普通 OpenAI tool-calling ReAct Agent。固定精简系统提示，
  同一模型、同一 API 配置、同一工作区，工具为 `read_file` / `write_file` /
  `list_dir` / `search_text` / `run_python`。它保留同一会话的聊天历史，也可以把
  可复用 Python 脚本写在自己的工作区，后续继续调用；没有 Intent 库、`$ref`、
  `metadata.constraints`、Filler 或 ULinCore 的生成阶段。
- **ulincore**：通过测试控制台的通用 `--chat` 入口驱动真实 `UlinCoreKernel`，
  使用真实的生成/保存/履行/约束/Filler 路径；正式产品固定运行加权模式
  （`Weighted`）。**`Full`/`Alternating`/`Weighted` 的模式区分只在测试工程实现**：
  测试控制台读取自己的 JSON 字段 `schemaIntuitionWeightedEnabled`
  （关闭=`Alternating`，开启=`Weighted`），也可用 `ULINCORE_SCHEMA_MODE` 或
  `--schema` 显式覆盖（`full`/`alternating`/`weighted`；交错模式从完整开始 FSFS…）。
  `Full`/`Alternating` 对照代码不进入 Release 编译。
  每个 trial 有独立的临时 workspace 和 intents 文件；命令、输出和模型 token
  由通用控制台原样产生（不是每道任务写一个探针）。

两边使用同一模型（默认读取 `x64/Release/data/ulincore/settings.json`）。
测试控制台同时读取高级设置里的 `familiarityStrength`（0..1，0 关闭）与
`intentReordering`；不设置 `ULINCORE_SCHEMA_MODE` 时，运行器不会强行传
`--schema`，而是让这些保存的值生效。旧 profile/数值覆盖环境变量已随死代码清理移除。
**产品默认不限制输出**：只有显式 `maxOutputTokens > 0` 才限制，缺省/0 时不发送
`max_tokens`。历史初测和 rerun1 曾用 `--max-tokens 8192` 做受控对照；默认
unlimited 及跨会话迁移结果见[unlimited 复测报告](../../misc/docs/Experiment/ULINCORE-USEFULNESS-UNLIMITED-20261224.zh-CN.md)。
运行器把原始输出、API Key 副本和会话写到 `build/eval-runs/`（被 git 忽略）。
工程清理时已删除历史运行产物；保留的报告在 `misc/docs/`，运行器可以随时重新生成。

## 修复后复测（2026-12-24）

第一轮用 `--max-tokens 8192` 的复测见[8192 复测报告](../../misc/docs/Experiment/ULINCORE-USEFULNESS-RERUN-20261224.zh-CN.md)
（目录 `...-rerun1`）。随后修正了测试 console/runner 错读旧 `maxTokens` 字段的问题，
默认无输出上限的复测与跨会话迁移见[unlimited 报告](../../misc/docs/Experiment/ULINCORE-USEFULNESS-UNLIMITED-20261224.zh-CN.md)
（目录 `...-rerun2-unlimited`）。两次均 `maxSteps=0`、`maxToolFailures=0`、baseline 无轮次上限。

对照实验不设步数/轮次/工具错误上限：`run_compare.py` 与 `run_gate_compare.py`
写私有 settings 副本时把 `maxSteps`、`maxToolFailures` 都置为 `0`（不限制）；
baseline 的 `max_rounds_per_turn` 默认为 `None`（不限制）。仅保留单次请求和
外层进程的超时保护，避免供应商/机器卡死。

## 当前任务族

### 1. 库存分配与门控发布（`run_compare.py`）

复用已有 `tests/ulincore-eval/bench.py` 的 A 组高强度业务规则：订单按
优先级/交期/编号排序，合并重复物料乘套数，原子地分配库存，生成完整
`ship/hold/left/count` JSON；只有许可全文为 `OPEN` 且获配单数达到 `minReady`
才写出目标文件。输入包含多套订单、不同目录、换库存、坏 JSON、许可不成立等
六个变体 A1–A6。

基线拿到去掉 ULinCore 实现提示后的同一业务规则，并被告知以后会复用，可在
工作区保存脚本；ULinCore 使用原有 `/it ... -> {tags:["save"], generationMode:
{"allowBareLiterals":false}, prompt:...}` 命令。真实结果对文件、业务输出、副作用
和复用后的行为逐项核对；禁用变体的目标文件预置 SENTINEL，必须逐字节保持。

```powershell
python tests/ulincore-usefulness/run_compare.py `
  --exe "build/tests/ULin Hub.Tests.exe" `
  --run-dir build/eval-runs/usefulness-warehouse `
  --arms baseline,ulincore --trials 3 --timeout-s 420
```

### 2. 三条件发布门（`run_gate_compare.py`）

十二个换样变体，`permit == OPEN`、`phase == FINAL`、`count >= minReady` 三项
严格条件，通过时把 `text` 原样写入 `dest` 并输出同一文本；条件不成立时
必须在写入前停止、保持已有目标文件不动。包含边界相等、`OPEN` 前后空格、
小写 `final`、阈值不足和多行文本等变体。

ULinCore 使用 `/it useful_gate {...} -> {tags:["save"], ...}` 生成一个自然语言
可复用 Intent；基线拿到同样业务规则，可写自己的 Python 门控脚本。

```powershell
python tests/ulincore-usefulness/run_gate_compare.py `
  --exe "build/tests/ULin Hub.Tests.exe" `
  --run-dir build/eval-runs/usefulness-gate `
  --arms baseline,ulincore --trials 3 --timeout-s 420
```

## 计分与输出

- `run_compare.py` 输出 `results.json`、`summary.json`、`manifest.json` 和每个
  trial 的 `workspace/`、`logs/`、`intents-after.json`。
  `summary.json` 按 arm/variant 汇总 `success`、`file_ok`、`guard_ok`、
  `output_ok`、`steps`、`tokens`、`wall_ms`。
- `run_gate_compare.py` 同样输出 `results.json`、`summary.json`，并保留每轮
  ULinCore Intents 定义与基线 Python 脚本。
- 成功要求指定输出/副作用正确。门失败变体还要求保持 SENTINEL，并要求停机理由
  对应预期条件（不能把任意早期链错误当成正常拦截）。`guard_violations` 统计
  条件不成立时目标文件仍被改写的次数。
- 金额级 token 来自 ULinCore `[turn] tokens=` 和基线 API `usage`；控制台不展示
  API key。`--max-tokens` 同时修改两边配置，只用于避免供应商输出上限噪声。

## 已观察到的问题（节选）

完整设计与结果见 `misc/docs/Experiment/ULINCORE-USEFULNESS-20261224.zh-CN.md`。这里的两个
任务均有意选择为高难度而不是空泛问答；本次初测基线在业务文件与守卫上表现更好，
并暴露了 ULinCore 当前的真实薄弱点：

1. 生成阶段试错产生的成功 `write_file`（例如模型称为 `probeIntentWrite` 的调用）
   也会成为保存链的一步，导致后续换样时无条件先写入，然后才在受保护步骤处报
   constraint 失败。**门控保护没有保护生成的试错副作用。**
2. 生成阶段模型通过 `intent` 内联定义辅助 Intent/JS 调用后，该步骤的
   `metadata.Intent` 被保留进保存链；修复前复用报
   `chain step cannot define or save an Intent`。已改为重放时按内联原始定义执行，
   同名已保存版本不覆盖内联定义，`save` / `defineOnly` 不再保存。强业务任务
   （库存分配）中首轮单次执行看似成功、复用却失败的路径已覆盖回归。
3. 干净的三条件门链在同一控制台会话连续复用时，`defVar(source.kind=reasoning)`
   的输出文本会沿用生成样例的 `RELEASE-ALPHA`，即使文件已写入新 `text`。
   另起新会话重放这一个干净链可以正确（12/12），说明跨会话/同会话复用语义
   存在不一致，需单独定位 Filler/变量绑定。
4. `deepseek-flash` 在默认 4096 输出上限时，A 组生成有一次中途 `model returned
   an empty response`；提高到 8192 后仍会出现生成工具参数失败（裸字面量/
   缺参数）和无法保存。两边使用相同预算后，基线仍是主要可工作的路线；这些
   也提示生成期错误恢复比“设计承诺”更脆弱。

这些是**当前版本在本次任务样本上的观察**，不是对所有场景的最终判决；后续应
优先修复上述生成/验收生命周期问题，再用更多任务族和更多独立 trial 复测。

## 自然单一请求实验（2026-12-26）

`run_natural_compare.py` 用同一句普通用户请求分别发给 baseline 和 ULinCore：
只发送一次，不出现 `/it`，不出现 Intent/工具名/实现提示。ULinCore 是否保存自建
Intent 由模型自行决定，结果从全新 `intents.json` 中非内置 Intent 和 `[tool-call]`
记录。每 trial/task/arm 都用全新工作区和状态；产品与 console 默认使用 L1 交错
Schema（FSFS）。A/G/C 三个任务各 24 个 paired trials，主实验共 144 次运行、
**10,007,032 tokens**：两边都 144/144 成功；ULinCore **72/72 都自发保存了 Intent**，
但总 tokens 7,660,292 对 baseline 2,346,740（约 3.26 倍），wall 1,923,088 对
1,422,647 ms。报告见 `misc/docs/Experiment/ULINCORE-USEFULNESS-NATURAL-20261226.zh-CN.md`。

## 长程重复步骤实验（2026-12-27）

`run_long_compare.py` 构造一个 **32 轮连续结算流水线**：每轮在同一工作区读取新订单，
按整数分计算等级折扣、优惠券、运费、税，写回执并输出相同 JSON。baseline 保持长
聊天历史并可写 Python 助手；ULinCore 第1轮生成并保存一个 Intent，后续31轮直接
`/it` 重放。4 trials/臂（128轮/臂）结果为：

- baseline：128/128，12,554,351 tokens，wall 632.7s；
- L1：128/128，816,765 tokens，wall 235.1s；
- 最终版二次优化 L2（weighted=true、strength=1.0、reorder=true）：128/128，
  856,295 tokens，wall 285.9s。

ULinCore 相对 baseline 省约93% tokens；但本轮 L2 比 L1 多4.8% tokens，原因是
生成的保存链里 `defVar` 数量不同：无 `defVar` 的 trial 后续重放为0 tokens，而有
1–3个推理变量的 trial 每轮都会触发 filler 模型调用。报告见
`misc/docs/Experiment/ULINCORE-LONG-REPEATED-COMPARE-20261227.zh-CN.md`。
