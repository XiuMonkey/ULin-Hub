# ULinCore 交错 Schema（L1）复测（2026-12-26）

## 1. 配置变化

- `SchemaDisplayConfig.level` 默认从 `L0Full` 改为 `L1Alternating`；
  `startWithFull` 仍为 `true`，所以每个请求的适用工具按 `FSFS…` 交替。
- 测试控制台 `ConsoleProcess` 从 `--schema l0` 改为 `--schema l1`；banner 已核对为
  `schema: L1 alternating, start=full (FSFS...)`。
- 初始化：新建有效目录 `build/eval-runs/ulincore-schema-l1-20261226/`，每个 trial
  使用全新工作区和全新 `intents.json`，不继承 L0 轮的任何定义/会话。模型仍为
  `deepseek-flash`，默认无输出上限，`maxSteps=0`、`maxToolFailures=0`，420s 超时。
- 全量 C++ 测试重新 clean build 后 27/27 通过；更新了默认 schema 的测试和名称；
  Release 重新构建成功（`x64/Release/ULin Hub.exe`，2026-12-26 00:51:31）。

## 2. 结果

| 任务族 | arm | 成功 / 实际记录 | 计划口径 | tokens | steps | wall ms |
|---|---|---:|---:|---:|---:|---:|
| A 库存分配（5 trials） | baseline | 28 / 30 | 28/30 | 1,267,865 | 148 | 296,858 |
|  | ULinCore | 30 / 30 | 30/30 | 363,555 | 20 | 122,649 |
| G 三条件门控（5 trials） | baseline | 59 / 60 | 59/60 | 2,019,944 | 191 | 339,903 |
|  | ULinCore | 38 / 38 | **38/60** | 320,597 | 27 | 97,352 |
| C 最优排期（3 trials） | baseline | 21 / 21 | 21/21 | 492,520 | 58 | 163,402 |
|  | ULinCore | 21 / 21 | 21/21 | 32,465 | 不适用 | 77,447 |

说明：ULinCore G 只记录了 38 轮，因为 trial-01 与 trial-04 的 G1 生成在保存前被拒绝，
run_gate_compare 按约定停止该 arm 的后续 11 个变体。两次拒绝都是同一类模型输出错误：
在链里重复声明同名 `defVar`（`releaseText`）或引用了后声明的重复定义；不是 22 个独立
业务失败，但按计划口径那 22 个变体未获得成功结果，所以 G 仍只能记 38/60。

ULinCore 已执行轮次全部通过：A 30/30，G 38/38，C 21/21。相对同轮 baseline：

- A tokens 少 **71.3%**；G 已执行记录少 **84.1%**；C tokens 少 **93.4%**；
- 三族已记录轮合计 baseline 108/111、ULinCore 89/89，tokens 3,780,329 → **716,617**
  （少 **81.0%**）；按计划口径 ULinCore 为 89/111；
- guard violations 两边均为 0。

### 与 L0 轮成本对比（非严格配对，只看数量级）

L1 的 ULinCore tokens 比上一份 L0 报告低：A 363,555 对 404,639（−10.2%）、
G 320,597 对 347,425（−7.7%，但 L1 少跑了 22 轮，不能直接比较）、
C 32,465 对 43,120（−24.7%）。baseline 同题重跑的 tokens/成功率也有明显随机波动
（如 A 1,267,865/28 对 L0 轮 976,845/30），所以这不足以单独证明 L1 带来稳定收益。

## 3. 失败与判分修正

- L1 G trial-05 的 G2/G9 业务行为正确（guard 保持 SENTINEL、条件因 `count < minReady`
  阻断），但模型的阻断说明用了“就绪样本数不足”，原 scorer 只认
  `count/minReady/获配单数/数量/门槛` 等词，误判为未说明原因。已给 G2/G9 增加
  “样本/就绪/不足/少于/低于/ready”等通用同义词，并用已保留 transcript 重新评分；
  ULinCore G 从 36/38 修正为 38/38（baseline 仍 59/60）。该修正只改判分，没有重跑模型。
- 其余 L1 观察到的问题是生成期的同名 defVar 重复声明，导致 G 两次生成被拒；
  另有 trial-05 baseline G10 严格文本检查失败（baseline 不走 ULinCore 的 schema，不受默认切换影响）。未在本轮修改同名 defVar 的生成期生命周期问题。

有效原始目录：`build/eval-runs/ulincore-schema-l1-20261226/`（含 warehouse、
gate、schedule、各自 summary/results/transcripts）。此前 L0 有效目录仍在
`build/eval-runs/ulincore-usefulness-20261225-livepath-5x/`、
`build/eval-runs/ulincore-usefulness-20261225-final-5x/`、
`build/eval-runs/ulincore-usefulness-20261226-schedule-3x/`。
