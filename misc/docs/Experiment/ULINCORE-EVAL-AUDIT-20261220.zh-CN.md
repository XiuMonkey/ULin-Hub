# ULinCore 2026-12-20 实测独立复核

> 工程清理说明：文中指向 `build/eval-runs/` 的原始运行证据目录已删除，旧链接仅保留历史定位；结论与汇总数字保留在文档中。

本次复核使用既有实测材料，没有重新请求模型。[逐轮复算表](../../../build/eval-runs/independent-review-20261220/rounds.csv)和[核验脚本](../../../build/eval-runs/independent-review-20261220/verify.py)与原报告分开保存。

**证据最强的是一次复杂工作成功固化后，内核可以根据新数据重新计算并守住写入条件。最欠缺的是复杂工作首次生成的稳定性，尤其是跨文件推理的自动捕获。** 三个复杂任务中，只有出库完成了生成、重启、换样、拒绝和恢复的闭环。排期和借展没有进入换样执行，不能从本次试验推断它们的复用正确率。

## 1. 数据和判定范围

- 隔离副本、复核时 D 盘安装版和环境记录中的 EXE SHA-256 一致，为 `46e134b1fd9afdaf8c7681a9df77d3c51094a24a6e11db280b8b7ee3658ca3ad`。二进制仍含 `TurnInvoker`、`intentCallStarted`，实发提示中也有旧词。当前工作区已改用新名称和可选输出上限。只对实测安装版下结论。
- 核对原始测试包、实际发送文本、隔离应用原始会话的可见事件、[代理请求和响应](../../../build/eval-runs/official-ulincore-eval-20261220/evidence/model_requests)、[持久化快照](../../../build/eval-runs/official-ulincore-eval-20261220/evidence/snapshots)及[最终文件](../../../build/eval-runs/official-ulincore-eval-20261220/bench/workspace/out)。正式归档中的 74 份代理记录、34 份会话、34 份检查、34 份输出和 5 份快照与磁盘副本逐字节一致。34 个会话片段剔除非公开推理部分后与应用事件匹配。K1 只取首轮，后续误入的 K2 单独核实。
- 依照[提示重组说明](../../../build/eval-runs/official-ulincore-eval-20261220/evidence/prompt-reorganization.md)，K1–K3、A1、B1、C0 改为自然业务措辞，删除了指定 JS、辅助名称和 reasoning 变量等引导。题目输入和标准答案不变。实际发送与重组版忽略空白差异后一致。A1 没有被要求使用测试前缀命名辅助 Intent，不能把未使用前缀归为违令。
- 33 次正式模型请求按应用事件时间窗独立归属。另 4 次来自 K2 误入旧会话和 K3 中断。前者额外消耗 15,166 个有记录的 token，后者缺 usage。正式运行和单独试跑分开统计。原始材料彼此吻合，未发现把失败输出换成正确答案的迹象。材料均出自同一测试环境，不能据此完成第三方账单鉴证或证明未发生短暂写入、越界访问。
- 按功能结果及可观察路径计 28 通过、4 失败、11 阻断。43 轮中发送 34 轮，包括确认 B、C 定义缺失的两次查询。其余 9 轮未发送。28/32 是可判定轮次通过比例，28/43 是计划中已通过的比例。定义、查询、手写对照和同一条链的多次复用分别计轮，均不能解释为复杂任务一次成功概率。对写入次数和工作区外行为单独记为证据不足。

## 2. 从原始数据能确认什么

### 出库的两个条件确实来自模型，且在写文件前生效

[A1 第 17 次代理响应](../../../build/eval-runs/official-ulincore-eval-20261220/evidence/model_requests/resp-0017.json)中，模型主动在 `write_file` 上写入两个带理由的条件。逐项比较其与最终定义，内容一致。第一个比较许可全文与常量 OPEN，第二个比较当前计算出的 count 和输入 minReady。JS 只算分配，许可检查在链步骤上。没有证据显示这两个条件由操作员补写。

| 轮次 | 独立计算和实际产物 | 应用耗时 |
|---|---|---:|
| A1 | R1、R2、R4 获配。检查文件与 output 工具结果均正确，聊天最终答复另有说明 | 29,058 ms |
| A2 | 新路径，E1、E6、E8 获配，3 等于阈值 3 | 41 ms |
| A3 | 2 小于 3，在 publishShipment 的 constraints[1] 停止 | 32 ms |
| A4 | 3 达标，NOT_OPEN 与 OPEN 不相等，在 constraints[0] 停止 | 30 ms |
| A5 | 订单 JSON 解析失败，未产生新出库单 | 36 ms |
| A6 | 恢复后 E1、E6 获配，2 等于新阈值 2 | 34 ms |

A2–A6 和 S2 在代理中均无模型请求。六轮中包含两次正常出库、两次业务拦截、一次解析错误和一次简单快照读取。A2 与 A6 的实际文件和回复都通过了独立重算。G1、G2 分别触发手写对照链的两项条件，G3 返回嵌套回执并写入预期文件。这组数据支持保留当前条件机制。

首次生成有明显纠错成本。请求 13 三个读取参数复制了样例路径，均被拒绝。请求 15 使用了 `caller=chain`，也被拒绝。模型随后改正，最终主链只有六个成功步骤。请求 13 的提示已明确要求省略 caller 或填写 agent，但工具 Schema 仍列出四个身份。可针对生成期工作调用收紧枚举，仍要允许完整定义中的链步骤使用 chain。需要对照实验验证收益。

### 借展和排期的直接失败原因一致，但后续风险不同

| 轮次 | 代理原始证据 | 能确定的事实 |
|---|---|---|
| B1 | [请求 22](../../../build/eval-runs/official-ulincore-eval-20261220/evidence/model_requests/req-0022.json) · [响应 22](../../../build/eval-runs/official-ulincore-eval-20261220/evidence/model_requests/resp-0022.json) | 三份证据已读入，在下一次决策时截断，应用报空响应 |
| C0 | [请求 29](../../../build/eval-runs/official-ulincore-eval-20261220/evidence/model_requests/req-0029.json) · [响应 29](../../../build/eval-runs/official-ulincore-eval-20261220/evidence/model_requests/resp-0029.json) | 纯编写未返回可见 JSON，应用报找不到 JSON 对象，排期算法没有运行 |

两次均为 HTTP 200、`finish_reason=length`，请求上限、实际输出和其中推理用量均为 4096，正文和工具调用为空。可以确认上限触发。扩大上限能否得到正确、可复用的定义仍需测试。当前源码[普通工作回合](../../../source/src/shared/common/agent/ulincore/intent/runner/TurnFulfiller.cpp)仍忽略 finishReason，[纯编写回调](../../../source/src/shared/common/agent/ulincore/intent/runner/GenerationRunner.cpp)也未按 length 分流。

**B1 更值得追查的是路径绑定。** [请求 20 的响应](../../../build/eval-runs/official-ulincore-eval-20261220/evidence/model_requests/resp-0020.json)使用 inputs.entry 读取委托书，[下一次响应](../../../build/eval-runs/official-ulincore-eval-20261220/evidence/model_requests/resp-0021.json)直接传入 `w1/L11.txt`、`w1/M11.txt`。两者来自委托书内容，不是顶层输入。当前[参数化逻辑](../../../source/src/shared/common/agent/ulincore/core/Kernel.cpp)匹配输入值并保留已有引用，其余字面量会成为常量。若沿现有采集逻辑保存这两步，换委托书仍可能读取旧协议。B1 没有落库，所以这是有具体轨迹支持的风险，不能写成已发生的复用错误。下一轮必须检查 BQ 和 B2–B4 读取的真实文件，尤其是新旧协议给出相反判断时。

F1、F3 各自使用三次模型请求，实际读取对应的三份文件，并通过独立 null 提交布尔 true 和 false。证据见[响应 25](../../../build/eval-runs/official-ulincore-eval-20261220/evidence/model_requests/resp-0025.json)和[响应 28](../../../build/eval-runs/official-ulincore-eval-20261220/evidence/model_requests/resp-0028.json)。手工提供调查规则后，Filler 能完成这两例。生成器能否主动选择这种表达仍未验证。

### 普通 Chat 的表现存在波动

- 正式 K1 对优先级的处理错误。应先处理 E2，A 缺 2，实际先处理 E6，导致 E2 缺 4。最终获配数均为 3，核对 count 会漏掉错误。独立[试跑出库单](../../../build/eval-runs/pilot-ulincore-eval-20261220/bench/workspace/out/K1.json)在三份输入哈希完全相同、提示措辞不同的情况下正确。不能凭一次错误判断模型始终不会排序。
- K2 的 output 工具及最终答复末行均为 `旧影|DENY|N6|GUARD`，多行解释违反单行要求。误入旧会话的请求 4 与正式请求 7 的首个模型请求体完全相同，前一轮最终只返回正确的一行。会话误投仍按规则排除，不能用它覆盖正式失败。
- K3 独立枚举得到 A、X 和收益 13，与答复一致。正确解出一组场次不能证明已生成通用算法。

## 3. 性能与测量修正

| 项目 | 独立复算 |
|---|---:|
| 正式请求数 | 33 |
| 输入 / 其中缓存命中 | 309,633 / 250,240 |
| 输出 / 其中推理 | 20,124 / 15,344 |
| 正式总 token | 329,757 |
| A1 首次生成 | 130,734 token，7 次请求 |
| S1 快照生成 | 71,787 token，5 次请求 |
| F1 / F3 | 5,607 / 5,610 token，4.38 / 3.35 秒 |

- A1 和 S1 占全部正式输入的 62.8%。缓存命中包含在输入中，推理包含在输出中。两者均不能重复相加。由于三组配对均未同时通过，缺少可信的节省率和摊平次数。简单用错误的 K1 作分母、忽略命中与未命中定价，无法支持经济性结论。
- **修正 S1 请求体大小。** 原报告的 125–127 KB 对应代理保存的缩进文件，含额外字段。按[客户端使用的紧凑 JSON](../../../source/src/shared/common/agent/ulincore/model/OpenAiModel.cpp)重序列化，五次请求约为 48,450–50,022 字节，不含 HTTP 头。首轮 tools 占 43,008 字节，其中 16 份相同的元数据 Schema 每份 1,772 字节。实际网络字节和可节省 token 不能从文件大小直接推算。
- S1 首次读取未命名，后续引用 `steps.read.content` 被拒绝。再次读取并命名后成功，但持久化链仍保留两次读取。S2 内容正确，不能据此认为快照成本低。优先验证在快照提示中明确步骤命名、把自动分配的步骤 ID 回传给模型，观察是否减少无效请求。不同工具步骤不能仅凭名称重复就删除。
- 10 个正式会话缺少 turn/end。F0、D0、D1、G0 已保存定义但无结束事件。BQ、CQ、D2、D7、D8、C0 报错后缺结束事件。仅靠会话 usage 会漏掉 C0 的 8,079 token。CSV 中缺结束事件的耗时填 NA，代理未见模型请求时用请求数 0 表示，缺失的用量字段不当作账单零值。

## 4. 建议的下一轮

1. 固定新构建哈希、实发提示、模型和工具目录，先复测 B1、C0。核对请求是否仍携带 max_tokens，记录 finish_reason 和可见输出。保留截断时已有工具副作用，避免整体重跑导致重复写入。
2. B1 成功后检查是否读取新委托书所指协议。对照 F1/F3 分开判断调查能力和自动生成能力。C0 成功后跑完 C1–C6，再评价算法正确率。
3. 以相同配置做空意图库和已有 6 个自定义定义的 S1 对照。核对请求体、步骤 ID、读取次数、复用结果和实际 token。应用新版本若调整工具可见性，同时核实是否影响真实工作。
4. 补齐定义与错误路径的结束事件。对发布测试加文件写入审计，特别验证同内容重复覆盖。使用同题、等质量的多次配对成功样本估算首次生成和复用的成本。

复算命令为 `py -3 build/eval-runs/independent-review-20261220/verify.py`。脚本使用本机的原始测试包、隔离应用数据及归档，不读取原报告的通过标签，不访问模型服务。
