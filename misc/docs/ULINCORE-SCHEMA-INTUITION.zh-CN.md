# 直觉系统 · Schema 直觉（2026-12-26）

Schema 直觉是直觉系统的第二个组件，负责**给 Intent 打直觉标记**，而不是修改 Intent
或直接把策略写进协议编码器。实际 Schema 的投影仍由协议层完成。

## 两部分数据，按 intent 名关联

1. **Intent 定义**：仍在 `intents.json` / `UlinCoreIntentStore`，不含任何 Schema
   直觉字段。
2. **Schema 直觉标记**：在 `intuition/SchemaIntuition.{h,cpp}`，内存类型为
   `SchemaIntuitionMark`，按 intent 名存放在 `SchemaIntuitionMarks = QHash<QString,
   SchemaIntuitionMark>`。持久化到独立文件，默认路径由 MasterAgent 设为
   `dataDir/schema-intuition.json`（与 `intents.json` 并列但互不写入）。

当前每个标记：

| 字段 | 含义 |
|---|---|
| `expose` | 是否作为工具暴露给模型；协议编码时 false 的整个工具不发给模型 |
| `fullMetadata` | 生成期自动注入的 `__ulincore_meta` 用完整版还是简版 |
| `metadataReference` | 简版指向本次请求里最近的完整工具（wire name） |

标记文件格式（版本 1）：

```json
{
  "version": 1,
  "marks": {
    "read_file": {"expose": true, "fullMetadata": true},
    "list_dir": {"expose": true, "fullMetadata": false, "metadataReference": "read_file"}
  }
}
```

加载规则：文件不存在视为空标记；字段类型非法/版本未知则加载失败并清空内存标记。
保存使用 `QSaveFile` 原子写。SchemaIntuition 的 `refresh()` 按当前工具清单重新计算
标记并在变化时保存；`remove` 不在此模块，当前规则不做长期隐藏，`expose` 字段为后续
按历史学习暴露规则留位。

## 当前唯一规则：交错详略

`UlinCoreSchemaIntuition::refresh(tools, config)` 接收本次按 intent 定义生成的候选
工具数组（tools 还是由 Kernel 从 Intent 定义派生）：

1. 给每个有名字的候选工具建立标记，默认 `expose=true, fullMetadata=true`；
2. 只对**会自动注入公共元数据**的工具（协议 `acceptsGeneratedMetadata(tool)`）
   按出现顺序交替标记：默认第 1、3、5… 个完整，其余简版；`startWithFull=false`
   时反过来；只有一个适用工具时保持完整；
3. 每个简版标记的 `metadataReference` 指向最近的完整工具的 wire name；前后等距优先
   前一份；
4. 已有专用 `__ulincore_meta` 的工具不参与交替，保持完整，不成为参照目标；
5. 标记变化时写回 `schema-intuition.json`；没有文件路径时只保存在内存。

展示规则（L0 全量 / L1 交错）来自 `SchemaIntuitionConfig`，放在
`Kernel::Options::schemaIntuition`，默认 L1、从完整开始。`SimplifiedSchemaShape`
仍保留用于历史退化边界实验（skeleton / keys / reference / omit），生产默认是
skeleton（仅去说明，保留完整字段骨架）。

## 协议如何同时参考两份数据

- `TurnFulfiller::startStep` 先通过 `executableIntentSchemas()` 从 Intent 定义生成
  候选工具数组 `tools`；随后调用 `schemaIntuition().refresh(tools, options.schemaIntuition)`，
  把 `schemaIntuition().marks()` 复制到 `ModelRequest::schemaIntuition`。
  `ModelRequest::tools` 与 `ModelRequest::schemaIntuition` 是两份独立数据，只通过
  intent 名（function name）关联。
- `OpenAiModel::buildChatRequestBody` 调
  `Protocol::encodeToolSchemas(request.tools, request.fullToolMetadata,
  request.schemaIntuition, request.simplifiedSchemaShape)`。
- `encodeToolSchemas`：
  - 先查该 intent 的标记，`expose=false` 则跳过该工具；
  - 无标记（如某些系统入口）沿用旧行为：暴露且完整；
  - 生成期（`fullMetadata=true`）且标记 `fullMetadata=false` 时，按标记的
    `metadataReference` 生成 简版 `__ulincore_meta`；`OmitMetadata` 实验时连
    `__ulincore_meta` 都不注入，仅保留 `stepId`；
  - Chat/Filler 的 `fullMetadata=false` 路径仍使用既有 Chat 简化元数据，不套用
    生成期 L1 的详略，只应用 `expose`；
  - 业务参数、专用 Schema、stepId、越权/执行校验都不由此直觉层修改。
- `FillRunner` 的独立只读调查请求也带上当前标记表，使 `expose=false` 能同样过滤
  其工具；它的 `fullToolMetadata=false`，因此不套用生成期详略。

原来 `model/protocol/SchemaDisplay.{h,cpp}` 的交替规划已删除，避免两套规则并存。

## 验证

- `TestSchemaIntuition`：独立标记文件生成与重新加载、按名关联、`expose=false` 的
  协议过滤、真实 Kernel 请求保存标记文件且 Intent 定义不含直觉字段。
- `TestSchemaDisplay`：更新为用 `SchemaIntuition` 生成标记，协议编码验证 L0/L1、
  wire name 参照、专用 Schema 不参与、业务参数不变、简版三档形状、Chat 不套用生成期
  详略；仍然全过。
- 全量测试 **29/29** 通过（2026-12-26）。
