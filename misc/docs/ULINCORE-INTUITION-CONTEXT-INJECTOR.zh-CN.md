# 直觉系统 · 内部上下文注入器（2026-12-26）

这是直觉系统的第一个基础组件；它只负责把内部内容放到模型已有的上下文快照里，
不生成候选意图、不改变工具集合、不直接履行 Intent。

## 代码位置

- 头文件：[ContextInjector.h](../../source/include/shared/common/agent/ulincore/intuition/ContextInjector.h)
- 实现：[ContextInjector.cpp](../../source/src/shared/common/agent/ulincore/intuition/ContextInjector.cpp)
- 接入：[Kernel.h](../../source/include/shared/common/agent/ulincore/core/Kernel.h) 提供
  `kernel.contextInjector()`；[TurnFulfiller.cpp](../../source/src/shared/common/agent/ulincore/intent/runner/TurnFulfiller.cpp)
  在组装下一份模型上下文时调用 `apply(session()->messages())`。

## 能力与语义

`UlinCore::Intuition::UlinCoreContextInjector` 保存若干待生效的模型可见 Message：

- `injectBeforeNextModelOutput(message, source)`：在下一轮模型输出前插入；第一次
  `apply()` 时固定在当时上下文末尾。之后才追加的消息排在它之后，不会使注入项漂移。
- `injectAfterCurrentOutput(message, source)`：挂在当前 assistant 输出之后。如果它带有
  tool call，注入项会自动排在该输出连续的 `IntentResponse` 后面，不拆开
  assistant/tool 配对，下轮模型看到的是工具结果之后的内部提示。
- `injectAfterContextMessage(index, message, source)`：显式插在现有会话消息
  `index` 之后，供需要别的锚点的直觉组件使用。
- `remove(id)` / `clear()`：调用方可撤销提示；注入项不会自动过期。

注入是**模型上下文覆盖层**：`apply()` 返回新列表，不改 `UlinCoreSession` 的消息、
不触发 `messageAppended`/UI 显示、不写入会话快照。`Message.role` 和内容由调用方决定；
建议直觉候选提示用 `Message` 的 System 角色并注明这是推测，不携带工具调用或授权。

每个注入项保存 `source` 供后续审计使用。返回的 id 为 0 表示未插入（例如当前没有
assistant 输出、显式历史下标越界）。

会话被 `clear()` 或 `restore()` 替换时，`Session::historyRevision()` 递增，覆盖层会
自动丢弃旧锚点，避免把旧提示错误插到新会话。

## 范围

当前只接入主对话/生成的模型请求组装点（`TurnFulfiller::startStep`）。Filler、
RawGen/Authoring 的专用请求不携带完整会话历史，它们自己的上下文不经过这个覆盖层；
将来若直觉也要影响这些请求，应在各自组装处显式调用同一注入器，而不是在
`PromptBuilder` 里暗加全局文本。

## 验证

新增 `TestIntuition`（7 个用例）覆盖：

- before-next 注入首次固定在尾部，不随后续消息漂移，可 remove；
- after-current 自动越过 tool responses；最终回答后的注入在下一个用户消息之前；
- 显式锚点、`clear()`、越界/无当前输出拒绝、`Session::clear()` 自动失效；
- 真实 `UlinCoreKernel` 模型请求中包含注入 System 消息，而 session 本身仍只有用户消息。

全量测试 **28/28** 通过。
