# ULinCore 待办与验证清单

> 性质：工作待办，不是规范文档。
> 规范唯一来源：`misc/docs/Dictionary/ULINCORE-DICTIONARY.zh-CN.md`
> 模板：`misc/docs/Template/intent.json5`
> 生成型链式 Intent 改造（独立分支）：`misc/docs/ULINCORE-GENERATED-CHAIN-TODO.zh-CN.md`
> 归档文档只作历史参考，不作为验收依据。
>
> 基线：`main @ 7499031`，`Alpha-0.1.4a @ 62f96bd`，main 领先 tag 1 个提交。
> 工作树：已有未提交的 UI/Chat 改动与未跟踪产物，禁止覆盖或清理。
> 最后更新：2026-11-25
> 当前状态：T1 已完成核心；T2–T10 待做；生成链分支 C1–C7 已完成、C8–C9 部分完成。

---

## 1. 已完成

- [x] 阅读 `ULINCORE-DICTIONARY.zh-CN.md`
- [x] 阅读 `misc/docs/Template/intent.json5`
- [x] 走查 Intent / Parser / Binding / IntentStore / IntentCaller / Kernel
- [x] 走查 NativeExecutor / BuiltinExecutors / BuiltinIntents / MasterAgent
- [x] 走查模型协议与 wire name 三处使用点
- [x] 确认 `/it` 仍走 `session/prompt`，DSH 命令仍走 `commands/execute`
- [x] 确认当前 git 基线与未提交改动范围
- [x] 生成链分支 C1–C7 核心完成；C8–C9 部分完成（详见独立 TODO）
- [x] Release x64 构建通过（2026-11-25）

---

## 2. 优先级定义

| 级别 | 含义 |
|---|---|
| P0 | 会破坏核心 Intent 语义或产生错误持久化，应先修 |
| P1 | 契约不一致或存在明确边界漏洞，应尽快修 |
| P2 | 加固、补全、验证或较大设计项，可排期 |

---

## 3. 待办总览

| ID | 优先级 | 状态 | 任务 | 主要文件 |
|---|---|---|---|---|
| T1 | P0 | 已实现（待端到端） | 默认生成保留 parameters（无默认值），steps 使用池引用 | `UlinCoreKernel.*`、`UlinCoreBinding.*` |
| T2 | P1 | 待修 | Prompt-only Intent 定义后默认执行被错误拒绝 | `UlinCoreKernel.cpp` |
| T3 | P1 | 待修 | 模型工具边界的标签校验与 `/it` Parser 不一致 | `UlinCoreParser.cpp`、`UlinCoreKernel.cpp` |
| T4 | P2 | 待修 | `builtin.*` executor / Intent 的内置优先级保护 | `UlinCoreMasterAgent.cpp`、`UlinCoreIntentStore.cpp` |
| T5 | P2 | 待设计 | Intent 持久化版本、来源、时间、历史、删除、禁用、锁 | `UlinCoreIntent.*`、`UlinCoreIntentStore.*` |
| T6 | P2 | 待决策 | 是否支持 JSON5 输入 | `UlinCoreIntentStore.cpp` |
| T7 | P2 | 待验证 | Prompt-only Intent 的模型发现与执行细节 | `UlinCoreKernel.cpp`、`UlinCoreModelProtocol.*` |
| T8 | P2 | 待验证 | `genSkill` 提示词质量与生成结果 | `UlinCoreKernel.cpp` |
| T9 | P2 | 待补 | wire name 三处一致性的回归测试 | `UlinCoreOpenAiModel.cpp`、`UlinCoreModelProtocol.*` |
| T10 | P2 | 部分完成 | 小问题：重复判空、死分支、旧字段兼容审计 | `UlinCoreIntentCaller.cpp`、`UlinCoreKernel.cpp`、`UlinCoreTypes.cpp` |

---

## 4. 详细任务

### T1（P0）默认生成保留 parameters（无默认值），steps 使用池引用

**现象**

`runGeneration()` 推断了参数：

```cpp
generated.parameters = inferParameters(invocation.args);
```

但只把 `name` / `prompt` / `skill` 放进了 `m_generation*` 状态；`finishPendingGeneration()` 重新构造 Intent 时没有设置 `parameters`：

```cpp
Intent generated;
generated.name = name;
generated.description = ...;
generated.prompt = prompt;
generated.skill = skill;
```

同时 steps 直接保存模型调用时的具体实参：

```cpp
step.arguments = call.arguments;
```

**影响**

- 默认生成的 Intent 没有参数 schema；
- 后续调用无法要求调用方写齐参数，也无法可靠覆盖种子值；
- steps 固定为种子回合的值，例如始终读 `A`，即使调用方传 `B`；
- 与 `generationMode=agentDependent` / `generateOnly` / `genSkill` 路径不一致，这些路径都保留了 `parameters`。

**设计结论（已实现）**

- 保留 `parameters`，但自动推断的参数不写 `default`；调用方必须写齐。
- `chain.steps` 中与输入匹配的实参转成 `{"$ref":"inputs.name"}`。
- 无法匹配的固定值进入 `chain.constants`，steps 引用 `{"$ref":"constants.name"}`。
- 不再支持 `$param`。

**实现要点**

- [x] 在 `UlinCoreKernel` 保存 generation 参数。
- [x] `finishPendingGeneration()` 恢复 `parameters`。
- [x] 在 `UlinCoreBinding` 增加“实参 -> `$ref`”辅助逻辑。
- [x] 处理嵌套 object/array、重复值、参数缺失、参数值为 object 的情况。
- [x] 确保 `generateOnly` / `generationMode=agentDependent` / `genSkill` 不回归。
- [ ] 用真实模型/UI 做端到端验证。

**验收**

- [ ] 生成后 `intents.json` 中 `parameters` 非空且没有自动推断的 `default`。
- [ ] 生成步骤中 `path` 为 `{"$ref":"inputs.path"}`。
- [ ] 用 `{path:"A"}` 生成，再用 `{path:"B"}` 调用，实际读取 B。
- [ ] 默认生成、`generateOnly`、`generationMode=agentDependent`、`genSkill` 四条路径都有结果。

**验证用例**

```text
/it gen.read {path:"A"} -> {prompt:["读取 ", {"$ref":"inputs.path"}, " 并总结"]}
```

先检查生成的 Intent JSON，再执行：

```text
/it gen.read {path:"B"}
```

---

### T2（P1）Prompt-only Intent 定义后默认执行被错误拒绝

**现象**

定义型默认“定义并执行”，`defineOnly` 才只定义。但当前两处只允许 Chain/Native：

- `/it` 路径：`UlinCoreKernel.cpp` 约 `138-143`
- 模型工具路径：`UlinCoreKernel.cpp` 约 `805-812`

```cpp
if (!definition.hasChain() && !definition.hasNative()) {
    error("intent has no executable form; use defineOnly");
}
```

Prompt-only Intent 本身是合法可执行 Intent，按字典应能定义后立即按 prompt 执行。

**附带问题**

`addIntent(definition, save)` 在报错之前执行；失败调用仍会修改内存，`save=true` 时还可能落盘。

**实现要点**

- [ ] 可执行判断放宽为 `hasPrompt() || hasChain() || hasNative()`。
- [ ] 只有 skill、没有 prompt/chain/native 的定义仍然要求 `defineOnly`。
- [ ] 先校验再 `addIntent`，或失败时回滚。
- [ ] 定义型执行复用已有的 prompt/native/chain 分派，避免两套判断。

**验收**

- [ ] 只有 `prompt` 的定义型调用，不带 `defineOnly`，能在一轮内定义并执行。
- [ ] `defineOnly` 仍然只定义、不执行。
- [ ] 定义失败不改变 store，不产生持久化副作用。
- [ ] Chain/Native 定义行为不变。

**验证用例**

```text
/it def.prompt {topic:"A"} -> {Intent:{name:"def.prompt", prompt:"解释 [topic]"}}
```

---

### T3（P1）模型工具边界的标签校验与 `/it` Parser 不一致

**现象**

`/it` Parser 有完整冲突校验；模型返回的 `arguments.__ulincore_meta` 进入 `UlinCoreKernel::callIntent()` 后只做了部分校验。

当前模型侧可能接受或静默处理：

| 组合 | 当前风险 |
|---|---|
| `asPrompt + asSkill` | 走 `asSkill` 分支，不报冲突 |
| `asSkill + withSkill` | 走 `withSkill` 分支，不报冲突 |
| 已有 Intent + `save` | 可能被静默忽略 |
| `Intent` 定义 + 外部 `prompt`/`skill` | 外部值被忽略，而不是报错 |
| 未知 tag / 重复 tag | 模型侧没有统一拒绝 |

**影响**

同一套标签语义在 `/it` 和模型工具调用两个入口表现不一致；模型可以通过 `__ulincore_meta.tags` 触发未定义行为。

**实现要点**

- [ ] 抽一个共享的标签/元数据校验函数。
- [ ] Parser 与 `callIntent()` 都调用它。
- [ ] 统一检查未知 tag、重复 tag、互斥 tag、`save` 与执行语义、定义与外部 prompt/skill 覆盖。
- [ ] 保持 Parser 不查询 IntentStore；store 相关限制仍由 Kernel 判断。

**验收**

- [ ] 同一非法组合在 `/it` 与模型工具边界返回同类错误。
- [ ] `asPrompt + asSkill`、`asSkill + withSkill` 被拒绝。
- [ ] 执行已有 Intent 时 `save` 被拒绝。
- [ ] 定义 + 外部 prompt/skill 被拒绝。
- [ ] 未知/重复 tag 被拒绝。

---

### T4（P2）`builtin.*` executor / Intent 的内置优先级保护

**4.1 扩展可以注销 builtin executor**

`UlinCoreMasterAgent::RegisterExecutor()` 拒绝 `builtin.*`，但 `UnregisterExecutor()` 没有同样的保护。扩展可以删除 `builtin.read_file` 等内置执行器。

- [ ] `UnregisterExecutor()` 拒绝 `builtin.*`。
- [ ] 保留非 builtin ID 的正常注销。
- [ ] 增加注册/注销/查询的回归验证。

**4.2 用户定义可以覆盖内置 Intent**

`UlinCoreIntentStore::add()` 直接 `insert`；运行期定义同名 `read_file` 会覆盖内存中的内置 Intent。模板要求“内置 Intent 与用户 Intent 同名时以内置为准”。

- [ ] 明确内置优先级：拒绝覆盖、或 store 内区分来源并让查找优先内置。
- [ ] 生成型同名时仍按 Execution 处理，不产生覆盖。
- [ ] 失败定义不写入 store。

---

### T5（P2）Intent 持久化模型补全

当前 `intents.json` 是严格 JSON 数组，只有 Intent 字段本身；没有版本、来源、时间、历史、删除、禁用、锁。

- [ ] 设计 schema 版本与迁移策略。
- [ ] 增加来源标记：`builtin` / `user` / `generated`。
- [ ] 增加 `createdAt` / `updatedAt` / `revision`。
- [ ] 增加禁用、锁定、删除/历史策略。
- [ ] 保存时不要把内置 Intent 混入用户存储，或显式标记后过滤。
- [ ] 保持旧 `intents.json` 可加载。

---

### T6（P2）JSON5 支持决策

当前运行时只接受严格 JSON；模板本身是 JSON5，仅供人编辑。

- [ ] 明确产品是否要求运行时接受注释、尾逗号、单引号。
- [ ] 如果支持，选择 JSON5 解析器或实现受控预处理。
- [ ] 如果不支持，在错误信息和文档中明确“模板需转严格 JSON 后落盘”。
- [ ] 不允许静默忽略语法错误。

---

### T7（P2）Prompt-only Intent 的模型发现与执行验证

`executableToolSchemas()` 会把 Prompt-only Intent 放进工具表；`callIntent()` 会把展开后的 prompt 作为 `IntentResult` 返回。需要一次真实模型回合确认：

- [ ] 模型是否能看到并正确选择 Prompt-only Intent。
- [ ] 工具描述/参数 schema 是否足够。
- [ ] 返回 prompt 文本后，模型是否按预期继续执行。
- [ ] `skill` 在默认 Prompt-only 执行中是否应参与；当前默认只展开 `prompt`。
- [ ] 与 `asPrompt` / `withSkill` 的行为边界是否清晰。

---

### T8（P2）`genSkill` 提示词质量验证

- [ ] 用固定目标测试生成的 skill 是否可复用、非空、无 Markdown 包装。
- [ ] 验证 `genSkill + generateOnly` 只生成、不执行。
- [ ] 验证 `genSkill + generationMode=agentDependent` 生成后执行。
- [ ] 验证外部 skill 被禁止。
- [ ] 建立最小质量 rubric，而不是只看“非空”。

---

### T9（P2）wire name 三处一致性回归

静态检查已确认三处都使用协议函数：

- 工具 schema：`Protocol::encodeToolSchemas()` -> `wireName()`
- assistant 历史：`Protocol::wireName(call.name)`
- 模型返回：`Protocol::intentNameFromWire(...)`

- [ ] 增加测试：合法名原样保留。
- [ ] 增加测试：含点号名称编码为 `intent_<base64url>`。
- [ ] 增加测试：以 `intent_` 开头的合法名称也能正确往返。
- [ ] 增加测试：非法/空 wire name 不崩溃。

---

### T10（P2）小问题清理

- [x] `UlinCoreIntentCaller.cpp` 有两处重复的 `if (!executor)`，删除一处。
- [ ] `UlinCoreKernel::runParsed()` 中未知 Intent 的 Prompt 分支在 Generation 提前返回后不可达，确认后清理。
- [ ] `UlinCoreTypes.cpp` 仍读取旧字段 `toolCalls` / `toolCallId` / `toolName`；确认只是历史数据兼容，不重新引入核心 ToolCall 类型。
- [ ] `Role::IntentResponse` 映射到 wire `tool` 是协议兼容，确认不产生 `Role::Tool`。

---

## 5. 已知缺口（Backlog）

这些是当前已知但尚未排期的项：

- [ ] Intent JSON 仍是严格 JSON，不支持 JSON5。
- [ ] Prompt-only Intent 的模型发现细节仍需真实模型验证。
- [ ] Intent 持久化没有版本/来源/时间/历史/删除/禁用/锁。
- [ ] 生成型 steps 的参数符号化已实现，仍需端到端验证。
- [ ] `genSkill` 的提示词质量需要评估。
- [ ] main 可能领先 tag，改动前必须重新确认 git 基线。
- [ ] 归档文档可能过时，不得覆盖当前字典。

---

## 6. 验证矩阵

| ID | 场景 | 期望 |
|---|---|---|
| V1 | Release x64 构建 | 0 error，必要 warning 可解释 |
| V2 | Prompt-only 定义并执行 | 一轮内定义并执行 |
| V3 | 生成型 A/B 参数 | parameters 无 default；steps 使用 `$ref`；B 覆盖 A |
| V4 | `/it` 标签冲突 | Parser 明确报错 |
| V5 | 模型 `__ulincore_meta` 标签冲突 | Kernel 明确报错 |
| V6 | 四个 builtin executor | 正常执行；错误 ID 报未知 |
| V7 | Chain `$param` | 父参数正确传入 steps |
| V8 | `asPrompt` / `asSkill` / `withSkill` | 符合字典矩阵 |
| V9 | 扩展注册/注销 builtin | 注册和注销都被拒绝 |
| V10 | `intents.json` 保存/重载 | 不丢字段；旧格式可加载 |
| V11 | DSH `/command` 与 ULinCore `/it` | 分别走 `commands/execute` 与 `session/prompt` |
| V12 | 禁止项搜索 | 无新的 `ToolCall` / `ToolResult` / `Role::Tool`；`QmlBridge` / `ChatController` 不解析 `/it` |

### 测试环境说明

- 仓库当前没有独立 `tests/` 目录。
- `UlinCoreEchoModel` 支持脚本化一次 IntentCall，可用于确定性生成/执行回路。
- 模型侧 `__ulincore_meta` 标签测试需要临时测试模型或最小测试目标。
- 测试代码是否落库，需在实现前确认。

---

## 7. 构建与运行

构建：

```powershell
"C:\Program Files\Microsoft Visual Studio\18\Community\MSBuild\Current\Bin\MSBuild.exe" "source\ULin Hub.vcxproj" /p:Configuration=Release /p:Platform=x64 /m
```

运行：

```powershell
x64\Release\ULin Hub.exe
```

改动后至少执行：

1. 上述构建命令；
2. 启动应用；
3. 跑 V2、V3、V4、V5、V6、V8；
4. 检查 `data/ulincore/intents.json`；
5. 检查启动日志中的 `[UlinCore] intent mode=...`。

---

## 8. 工作约束

- 不恢复 `ToolCall` / `ToolResult` / `Role::Tool`。
- 不把 `/it` 解析放进 `QmlBridge` 或 `ChatController`。
- 不把 DSH `/command` 与 ULinCore `/it` 混在一起。
- `steps` 只引用 Intent 名，不直接引用 executor。
- `executor` 只接收绑定后的 `QJsonObject`，不解析 `/it`。
- 不覆盖工作区现有未提交改动。
- 修改前先 `git status` / `git diff`，修改后只提交本次目标文件。

---

## 9. 变更记录

| 日期 | 变更 |
|---|---|
| 2026-11-24 | 创建待办文档；记录静态走查结论、P0-P2 任务与验证矩阵 |
| 2026-11-25 | 同步生成链分支进展：T1 已完成核心，T10 部分完成，其余 T2–T9 待做 |
| 2026-11-25 | 标签改名：`agentEngaged` -> `generationMode=agentDependent`；`skillRequired` -> `genSkill` |
