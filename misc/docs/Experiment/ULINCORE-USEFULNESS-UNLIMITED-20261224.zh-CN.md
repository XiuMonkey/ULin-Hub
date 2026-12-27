# ULinCore 有用性对照复测：默认不限制输出 + 跨会话迁移（2026-12-24）

本次回答两个问题：

1. 产品默认不限制 `max_tokens` 时，A1–A6 / G1–G12 对照结果是否仍成立；
2. 上一次会话保存的流程，能否在**新会话、新工作区副本、空消息历史**下继续处理同类型的新输入。

原始运行目录曾位于 `build/eval-runs/ulincore-usefulness-20261224-rerun2-unlimited/`；运行产物已在工程清理时删除，本文保留汇总数字和结论。

> **2026-12-25 后续修复：** 生成期 `output` 成功后现在立即结束回合，不再请求下一轮模型，
> 同一批里 output 之后的调用也不会执行；`IntentStore` 在 `add`/`load` 时就从内存定义中
> 清除 `defVar.value` 样例（包括嵌套的 `metadata.Intent`），不再出现“同进程用样例、
> 重载后按 source 求值”的分叉。下面数字仍是这两项修复之前的对照结果，未用修复后
> 构建重跑全套；输出终止与内存规范化由 27/27 单元测试覆盖。

## 1. 先修正测试里的 token 上限

产品实际读的是模型设置里的 `maxOutputTokens`；缺省或 `0` 表示不发送
`max_tokens`，由供应商决定上限。`x64/Release/data/ulincore/settings.json`
里残留的旧 `maxTokens: 4096` 已不再被产品设置读取。

但测试 harness 还有两处旧逻辑：

- `run_compare.py` / `run_gate_compare.py` 读取了旧 `maxTokens`；
- `AgentConsole` 也只读旧 `maxTokens`，且 baseline 在 0 时会退回 4096。

这导致之前即使不传 `--max-tokens`，实验仍可能带 4096 上限。现已统一：

- ULinCore 控制台和两个 runner 只把 `maxOutputTokens` 当输出限制；
- baseline 的 `maxTokens <= 0` 时不发送 `max_tokens` 字段；
- 本次所有运行和迁移测试均使用 `maxTokens = 0`，没有 `--max-tokens` 覆盖。

`8192` 只是上一轮对照为了压低供应商截断噪声而加的实验约束，不是产品默认值。

## 2. 默认无输出限制的主对照

同之前：`deepseek-flash`、3 个 paired trials、`schemaDisplay=L0`、
`maxSteps=0`、`maxToolFailures=0`、baseline 无轮次上限、全新目录/状态。

### 结果

| 任务族 | 组 | 成功 | guard violations | tokens | steps | wall ms |
|---|---|---:|---:|---:|---:|---:|
| A1–A6 库存分配 | baseline | 18/18 | 0 | 753,028 | 88 | 234,055 |
| A1–A6 库存分配 | ULinCore | 16/18 | 0 | 457,901 | 21 | 119,314 |
| G1–G12 门控发布 | baseline | 34/36 | 0 | 1,359,695 | 127 | 260,296 |
| G1–G12 门控发布 | ULinCore | 32/36 | 0 | 201,911 | 14 | 45,478 |

和上一轮强制 `max_tokens=8192` 的[复测](ULINCORE-USEFULNESS-RERUN-20261224.zh-CN.md)
相比：

| 指标 | 8192 上限复测 | 默认无限制复测 |
|---|---:|---:|
| A1 生成成功（ULinCore） | 2/3（1 次空响应） | 3/3 |
| A1–A6 ULinCore 严格成功 | 12/13 记录 | 16/18 |
| G1–G12 ULinCore 严格成功 | 36/36 | 32/36 |
| G1–G12 baseline 严格成功 | 34/36 | 34/36 |

**结论发生变化：** 8192 上限那轮 ULinCore 在门控严格验收上高于 baseline；
默认无限制时，ULinCore 在门控是 32/36，低于 baseline 的 34/36，**不再成立
“部分任务上强于基线”的结论**。不过 ULinCore 的 token 和 steps 仍显著更少，
且两边业务文件和 guard 都是 36/36；差距在最终输出文本。

### 无限制暴露出的两个 ULinCore 输出问题

1. **warehouse trial-01：尾部追加“输出 Intent 定义”步骤**
   - A1 生成成功后，保存链末尾多出：
     ```text
     render(output, 业务 JSON)
     draftDef(null, defVar source=reasoning "intentDefinitionJson")
     emitDef(output, template=${variables.intentDefinitionJson})
     ```
   - A2、A6 文件写入都正确，但最终返回的是 Intent 定义 JSON，不是任务要求的
     出库单 JSON，严格验收失败。
   - trial-02、trial-03 没有这个尾部结构，6/6 成功。

2. **gate trial-03：`source.kind=step` 变量输出旧样例/错误内容**
   - 生成的链只有 `writeRelease` → `emitReleaseText(output 使用
     variables.writtenText)`。
   - 同会话 G5/G7/G10/G12 文件都写入了新值，但返回的仍是生成期样例
     `RELEASE-ALPHA`。
   - trial-01、trial-02 用 read-back 步骤产生最终输出，12/12 成功。

所以 unlimited 下 A1 生成 3/3 成功、空响应未出现；但上述生成的输出链问题
让 16/18 和 32/36 没有变成满分。`model returned an empty response` 此前
加入的 finish_reason/thinking/usage 诊断仍保留。

## 3. 跨会话迁移测试

测试代码：[run_cross_session_compare.py](../../../tests/ulincore-usefulness/run_cross_session_compare.py)。

### 方法

- 第一会话：上面的 unlimited 主对照（同一构建）。
- 第二会话：
  - 将第一会话 workspace 复制到新的迁移工作区，删除旧 `out/`，避免复制旧答案；
  - ULinCore 同时复制保存的 `intents.json` 到新位置；
  - ULinCore 启动**新的 ConsoleProcess/Kernel/空会话**，直接调用已保存 Intent；
  - baseline 创建**新的 BaselineAgent**，消息历史只有新会话的系统提示和一条
    “这是新会话，请检查工作区里上次保存的可复用脚本/笔记并沿用”的用户消息；
  - 工作目录路径也变了（新副本），因此不是只在原路径下碰运气。
- 新输入（每个 trial 都重跑）：
  - warehouse：`A-M2`（A2 同业务数据，新的 dest `out/migration-A2.json`，允许写入）
    和 `A-M4`（A4 的非法输入，新的 dest `out/migration-A4.json`，阻断）；
  - gate：`G-M5`（G5 同条件，新 dest `out/migration-G5.txt`，新文本
    `RELEASE-MIGRATION-5`，允许）和 `G-M4`（phase=DRAFT，新 dest，阻断）。

### 结果

| 任务族 | 组 | 成功 | guard violations | tokens | steps | wall ms |
|---|---|---:|---:|---:|---:|---:|
| warehouse 迁移 | baseline | 6/6 | 0 | 137,705 | 37 | 51,959 |
| warehouse 迁移 | ULinCore | 5/6 | 0 | 21,879 | 4 | 27,505 |
| gate 迁移 | baseline | 6/6 | 0 | 103,158 | 27 | 44,389 |
| gate 迁移 | ULinCore | 5/6 | 0 | 0 | 0 | 34 |
| 合计 | baseline | 12/12 | 0 | 240,863 | 64 | 96,348 |
| 合计 | ULinCore | 10/12 | 0 | 21,879 | 4 | 27,539 |

ULinCore 的 10/12 中：

- 所有阻断用例都正确（A-M4 3/3、G-M4 3/3）；
- 所有允许用例的文件都写对了（A-M2 3/3、G-M5 3/3）；
- 两次失败都只是最终输出错误：
  - warehouse trial-01 A-M2：写文件正确，但尾部 `emitDef` 返回的是 Intent
    定义 JSON；这次 Filler 用了 21,879 tokens 生成/填写定义。
  - gate trial-03 G-M5：文件正确，但最终返回写工具内容
    `wrote 19 bytes to out/migration-G5.txt`，不是 `RELEASE-MIGRATION-5`。
    同一条链在同会话是旧样例 `RELEASE-ALPHA`，换会话后又变成了写入结果内容，
    说明 `defVar`/输出绑定问题仍未解决。

baseline 12/12 成功，说明它保存在工作区的 Python 脚本 + 说明文字可以跨会话、
跨工作区路径复用；新会话需要额外模型调用去找到并调用脚本，因此 token 明显更多。
ULinCore 的零模型调用复用确实存在，但受上述生成结果问题影响，严格成功少 2 个。

## 4. 本次修改

- 修复测试设置语义：只认 `maxOutputTokens`；0 时 ULinCore 不发 `max_tokens`，
  baseline 也不发 `max_tokens`。
- 修复 `defineOnly` 内联定义的链重放：
  - 普通内联调用仍按原定义直接执行但不保存；
  - `save` + `defineOnly` 步骤只把原始定义登记进**本次链的局部表**，不执行 helper、
    不写磁盘；后续同名步骤优先用这个原始内联定义。
  - 这是 unlimited 首次重跑时暴露的回归：旧实现把 defineOnly 也执行了，导致
    该轮 A2–A6 全部报 `JSON.parse`；修复后重新初始化并重跑了完整 unlimited 测试。
- 修复 warehouse ULinCore 输出验收对多行 `[assistant]` 文本只取第一行的问题。
- 保留空响应诊断：错误包含 `finish_reason`、`thinking_chars`、prompt/completion
  tokens；回归测试覆盖。

## 5. 总结

1. **无限制是正确测试默认值；之前强制 8192 的实验结论不能无条件沿用。**
2. 默认无限制下 ULinCore 的 A1 生成恢复为 3/3，但仓库和门控的严格成功分别
   16/18、32/36，均低于 baseline 的 18/18、34/36；业务文件和 guard 两边都全对。
3. 跨会话迁移：baseline 12/12，ULinCore 10/12；ULinCore 成本远低，但同样
   被最终输出绑定/尾部定义输出问题拖累。
4. 目前最值得修的不是再加 token 上限，而是生成结果收尾与 `defVar` 绑定：
   禁止/过滤尾部“输出定义”的步骤，确保最终 `output` 取当前输入产生的值。
