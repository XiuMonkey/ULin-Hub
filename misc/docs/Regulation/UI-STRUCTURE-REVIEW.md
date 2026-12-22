# UI 代码结构规范审查与整改方案

| 项 | 值 |
|---|---|
| 审查日期 | 2026-12-15 |
| 审查范围 | `source/qml/**` 全部 95 个 QML 文件（24952 行）、`source/include/shared/qmlbridge/`、`source/src/shared/qmlbridge/`，抽查 `source/src/shared/common/**` 与 `assets/style-example/**` |
| 审查依据 | 用户口述 UI 分层规则（2026-12-15）；`misc/docs/Regulation/CODE-REGULATION.md`（R-1 / R-2 / R-3）；`misc/docs/Archive/QML-BRIDGE-AUDIT.zh-CN.md` |
| 审查结论 | **通过**（2026-12-16 复审；按本方案完成 P0/P1 整改） |
| 审批结果 | **批准按本方案分批整改**；模型设置页双份结构保留；风格包 `basic/` 覆盖件列观察项、暂不处理 |

---

## 0. 审批意见（用户 2026-12-15 裁定）

| 编号 | 事项 | 裁定 | 对整改的约束 |
|---|---|---|---|
| A-1 | `basic/settings/dsh/ModelListPage.qml` 与 `basic/settings/ulincore/ModelsPage.qml` 结构基本一致 | **允许**，不要求合并页面 | 两份页面保留；但页面内的展示/写回/校验逻辑**分别**下沉到 DSH 侧与 ULinCore 侧 C++，不得把一方的数据层塞进另一方的桥 |
| A-2 | 风格包存在 `assets/style-example/Mist/basic/**`、`Graphite/basic/shell/Shell.qml` 等 `basic/` 覆盖件 | **目前合法，仅不建议**，暂不处理 | 列为观察项 O-1，不列入本次整改与复审阻断项；不改风格包资产 |
| A-3 | 其余 UI 分层与 QML 越权问题 | **同意审查结论**，按本方案整改 | 按第 3 节清单与第 5 节批次执行，每批完成后可独立复审 |

---

## 1. 分层口径

| 层 | 职责 | 允许内容 | 禁止内容 |
|---|---|---|---|
| `source/qml/basic/**` | UI 基础：页面、壳层装配、行为壳、只能写在 QML 侧的 UI 逻辑 | 布局、动画、焦点、滚动贴底、拖拽几何、Canvas 绘制、`QuickTextDocument` 挂接、局部展开/选中状态 | 业务规则、数据适配、协议/文本解析、展示文案拼装 |
| `source/qml/skin/**` | 可开放为风格包的纯视觉层 | 接收属性、按 token 绘制、发交互信号 | 直连 `Hub` 执行业务动作、业务数据处理、可被风格包覆盖导致丢失的行为逻辑 |
| `source/qml/widgets/**` | 通用控件 | 通用交互与外观，属性/信号进出 | 依赖具体业务单例（如 `Hub.settings.*`） |
| `source/src/shared/qmlbridge/**` | C++/QML 桥 | 属性/信号转发、类型适配、模型代理、命令入口 | RPC、持久化、领域状态机、协议解析、业务规则（应放 `common/**`） |

---

## 2. 审批结果总览

| 类别 | 数量 | 处置 |
|---|---|---|
| P0 直接违规（业务逻辑/解析/适配写在 QML，或 skin/widgets 越界） | 6 组 | 必须整改 |
| P1 逻辑位置不当、分层错位、桥职责越权 | 10 组 | 必须整改 |
| 观察项（暂不整改） | 1 组 | 记录在案 |
| 合规项（可留在 QML） | 见 §3.4 | 保持，不纳入整改 |

---

## 3. 整改清单

### 3.1 P0（必须整改）

| 编号 | 位置 | 问题 | 处理方案 | 目标侧 |
|---|---|---|---|---|
| P0-1 | `basic/settings/ulincore/UlinCoreModelAdapter.qml` 全文；`basic/settings/dsh/ModelListPage.qml` 与 `basic/settings/ulincore/ModelsPage.qml` 的函数区 | 整个数据适配层与表单业务写在 QML：providers/models 摊平映射（适配器 L20-69）、`submitModelForm/saveApiKey/discover/createCustomProvider`（L82-115）、空壳 `supportsThinkingLevels/routeHint`（L118-119）与中文字面量；两页各自在 QML 拼 `statusText/credentialText/reasoningText/configSourceText/writebackText` 并做只读判定 | 按第 4 节专项方案执行：页面保留两份基本一致的结构；DSH 逻辑落 `SettingsController` + `SettingsBridge`，ULinCore 逻辑落 ULinCore 自己的设置/桥；删除 `UlinCoreModelAdapter.qml` 及 qrc 条目 | DSH 侧 + ULinCore 侧 |
| P0-2 | `skin/chat/AgentBubble.qml`（L79-160、L255-370） | `skin`（可被风格包整件覆盖）承载 blocks 分组、复制文本拼装、用量格式化、段落摘要、工具参数摘要、展开态字典维护 | 消息预处理、展示文案、格式化、复制文本全部下沉到 `MessageListModel`/`ChatController`，以 role 或模型方法提供；`skin` 只绑定与绘制 | 消息模型（common） |
| P0-3 | `skin/chat/UserBubble.qml`（L20-110） | `skin` 用正则解析消息载荷：引用、浏览器上下文、附件，硬编码 `引用文本` / `[浏览器上下文]` / `附件：` 标记 | 解析移入 C++ 消息模型（生成/读取同一份载荷格式），输出 `displayText/quotes/files/browsers` role；标记常量与拆分逻辑集中在 C++ | 消息模型（common） |
| P0-4 | `skin/chat/InteractionPanel.qml`（L19-41）、`skin/chat/TodoDock.qml`（L22-38）、`skin/chat/GoalDock.qml`（L16-40） | `skin` 直连 `Hub` 做选中判断、提交应答、状态计数与进度文案、目标编辑动作 | 行为壳迁 `basic`，数据/计数/文案由 `ChatController`/桥提供（todo 计数与进度文案、goal phase 文案、选项选中态）；`skin` 仅保留无 `Hub` 依赖的展示件，经属性/信号交互 | basic + common/bridge |
| P0-5 | `skin/session/SessionFooter.qml`（L31-120）、`skin/session/SessionOverflowMenu.qml`（L51-80） | `skin` 计算扩展入口溢出（遍历 children、统计官方入口、切分 inline/overflow、抽取扩展元数据），并递归查找扩展 `clicked/trigger/invoke`。`Mist` 包已复制同一份函数，证明逻辑放 `skin` 不可持续 | 溢出计算与扩展条目元数据解析移入 C++（扩展注册/桥提供 `inlineCount`、溢出条目列表与可调用入口）；`basic` 只做布局与信号转发；`skin` 只负责菜单/按钮外观 | common/bridge + basic |
| P0-6 | `basic/panel/terminal/TerminalView.qml:204-230`；`TerminalPanel.qml:27-28`、`TerminalView.qml:47-48` | 键盘编码写在 QML（modifier 位转换、ASCII 判定、`sendQtKey`/`typeText` 分支），与文件头“键盘编码都在 C++”矛盾；ANSI 16 色表在 QML 两份重复 | 新增模型侧键盘入口（如 `TerminalVtModel::handleKey(key, text, modifiers)`），整段 `handleKey` 逻辑下沉；ANSI 默认表与宿主色表统一由 `TerminalVtModel`/`TerminalBridge`（或 `ThemeBridge`）提供，QML 不再保留色表数组 | common/terminal + qmlbridge |

### 3.2 P1（必须整改）

| 编号 | 位置 | 问题 | 处理方案 | 目标侧 | 批次 |
|---|---|---|---|---|---|
| P1-1 | `basic/panel/filebrowser/TextPreviewPane.qml:38-180` | 扩展名→高亮语言映射、`makeChunk` 行拆分/双宽列数计算/高亮 HTML 拼装、分页块窗口补载数据都在 QML | 语言映射归 `CodeHighlighter`；分块与列宽、高亮结果由 `FileBrowserService`/`FileBrowserBridge` 按页提供（块模型或缓存）；QML 只保留滚动窗口与回补 `contentY` | common/files + qmlbridge | 3 |
| P1-2 | `basic/panel/browser/WebBrowserPanel.qml:38-139,497-515` | `askAgent` 内嵌页面提取脚本（含 `cssPath`/截断）；`syncChrome` 解析 `chrome=0`、URL 持久化、缩放夹取在 QML；右键菜单中文硬编码 | 页面提取脚本移入 C++ 资源/桥方法；`appView` 判定、URL 持久化、缩放范围归桥；菜单 `label` 全部 `qsTrId`，新增 key 同步双语 `.ts` | common/bridge | 4 |
| P1-3 | `basic/session/SessionBar.qml:82-110` | `workspaceColorFor` 哈希色相、`relativeTimeText` 时间格式化、动作分派与 `"已切换到 " + name` 拼接在 QML | 时间文案与工作区识别色由 `SessionListModel`/`SessionService` 输出 role；切换结果提示由 C++ 发 `qtTrId` 文案，QML 只显示 | common/session + bridge | 4 |
| P1-4 | `basic/plugins/PluginMarketPage.qml:19-45` | `taskActionLabel/taskStateLabel/taskElapsed` 与中文状态文案、耗时计算在 QML | `PluginMarketModel` 直接提供 `actionLabel`/`stateLabel`/`elapsedText` role（耗时格式化用 `qtTrId`），QML 删除三个函数与相关 Timer 计算 | common/agent/dsh/pluginmarket | 4 |
| P1-5 | `basic/topbar/TopBar.qml:97-140` | `subagentModeLabel/jobStatusLabel` 枚举转文案、`subagentRows` 合并页签行在 QML | `ChatController`/桥输出合并后的页签行与已翻译状态文案 role，QML 只绑定 | common/session + bridge | 4 |
| P1-6 | `widgets/PageOverlay.qml:103` | 通用控件直接读 `Hub.settings.switchingBackend`，与宿主单例耦合 | 改为控件属性（如 `instantClose`/`closeInstant`），由 `Shell`/调用方绑定后传入；`PageOverlay` 不出现任何 `Hub.*` | widgets + basic | 4 |
| P1-7 | `skin/settings/UlinCoreComboBox.qml`、`UlinCoreField.qml`、`UlinCoreCheckBox.qml` | 通用表单控件放在 `skin/settings/` | 迁入 `widgets/` 并更新 import、`qml.qrc`、`vcxproj` 对应清单（如引用）；`FieldBox.qml` 可留 `skin/settings/` | widgets | 4 |
| P1-8 | `basic/settings/SettingsPage.qml:97-105`、`basic/account/AccountPage.qml:16-23`、`basic/settings/AppearancePage.qml:90-99`、`basic/chat/UlinCoreIntentPanel.qml:14`、`basic/chat/UlinCoreModelChip.qml:19-23`、`basic/chat/Composer.qml:2026-2056`、`basic/panel/filebrowser/FileBrowserPanel.qml:18-19` | 硬编码中文导航项/网页标题/字面量；语言索引扫描、可见数统计、modelRefreshToken 手动 revision 兜底、命令菜单补全判断；字体族写死 | 文案全部 `qsTrId`/`qtTrId`；语言索引、可见数、页签模型由桥属性提供；`UlinCoreModelChip` 修复 C++ 属性通知链（notify 覆盖到模型/提供商变化）后删除 `modelRefreshToken`；命令菜单候选匹配/补全状态可归 `CommandBridge`；字体族走 `Theme.font` 或主题 token | 各归属模块 | 4 |
| P1-9 | `source/src/shared/qmlbridge/QmlBridge.cpp`（L101-109、L278-300、L517-600、schedule/skills 编排段） | 桥内存在领域状态机与业务解析：后端切换超时/状态机、权限预设解析与 `/permission` 拼接、计划任务/技能目录编排、中文 `QStringLiteral` 提示 | 下沉到 `common/**` 对应服务/控制器；`QmlBridge` 只保留转发与纯 UI 状态；C++ 文案改 `qtTrId` | common | 5 |
| P1-10 | `assets/style-example/Mist/skin/session/SessionFooter.qml` 等风格包内复制逻辑 | 因 P0-5 逻辑在 `skin`，风格包被迫复制相同函数 | 随 P0-5 一起消除：宿主 `skin` 只留视觉后，风格包覆盖件无需再承载溢出计算；清理风格包内复制逻辑（仅限本次改动涉及的文件，见 O-1 边界：不改其目录结构，只删除被下沉的重复行为逻辑） | skin + 风格包 | 2 |

### 3.3 观察项（暂不整改）

| 编号 | 事项 | 结论 |
|---|---|---|
| O-1 | 风格包存在 `assets/style-example/Mist/basic/**`、`Graphite/basic/shell/Shell.qml` 等 `basic/` 覆盖件（共 11 个 QML） | 用户裁定：**目前合法，仅不建议**。本次不动这些资产，不列入整改与复审阻断项。后续版本建议把风格包覆盖范围收敛到 `skin/` 与 `widgets/`；需要开放为风格包的件，从 `basic/` 迁至 `skin/` |

### 3.4 合规项（保持现状，不纳入整改）

- QML-only 交互/渲染逻辑：`Shell.qml`、`basic/panel/PanelBar*.qml`、`DetachedBlockWindow.qml` 的拖拽与脱离窗口几何；`MessageListView.qml`、`TraceView.qml` 的贴底、滚轮、锚点补偿；`Composer.qml` 截图选区覆盖层与焦点/按键路由；`ImagePreviewPane.qml` 缩放平移；`MarkdownBody.qml` 的 `QuickTextDocument` 挂接与装饰刷新；`CodeBlock/CrawlMark/Collapsible` 的 Canvas 绘制与动画。
- `widgets/` 通用控件（除 P1-6 的 `PageOverlay`、P1-7 的迁移外）保持现状。
- 已位于 `common/` 的 `MarkdownSegmenter`、`ToolsFilter`、`TerminalVt`、`SessionListModel`、`PluginMarketController` 等为后续下沉的目标落点。

---

## 4. 模型设置页专项方案（P0-1）

### 4.1 边界

1. `basic/settings/dsh/ModelListPage.qml` 与 `basic/settings/ulincore/ModelsPage.qml` **两份页面保留**，允许结构、模板、委托基本一致；不合并为同一文件，不共用 QML 组件内嵌逻辑。
2. DSH 页面只读 `Hub.settings.*`（`SettingsBridge`）；ULinCore 页面只读 `Hub.settings.ulincoreBridge`（或新增 `Hub.settings.ulincoreModels`，仍挂 DSH 之外的自有桥）。
3. 两边**分别实现**自己的 C++ 数据与文案组装；不得把 ULinCore 数据塞进 `SettingsController`，也不得让 `SettingsBridge` 调 ULinCore 数据源。可共享的只有无状态翻译格式化辅助（如需抽到 `common/settings/`）。
4. 删除 `basic/settings/ulincore/UlinCoreModelAdapter.qml`，同时移除 `source/qml/qml.qrc` 中的条目；`ModelsPage.qml` 改绑桥对象。

### 4.2 桥暴露契约（两侧同名，页面只绑定）

| 类别 | 名称 | DSH 侧来源 | ULinCore 侧来源 |
|---|---|---|---|
| 属性 | `busy` / `writable` / `status` / `notice` / `formFeedback` | `SettingsController` 现有字段 | ULinCore 设置状态机新增对应字段并 notify |
| 属性 | `providers` / `models` / `failures` / `groupCount` / `candidates` | `SettingsController::rebuildProviders()` 已产出基础行 | ULinCore 适配层从 `UlinCoreSettings` 生成同构行 |
| 属性 | `statusText` | C++ 合成：目录侧（`busy/writable/models/groupCount/failures/status`）+ 运行时就绪态（由 `QmlBridge` 同步 `ClientRuntime::serverState` 传入）；文案 `qtTrId` | C++ 合成：ULinCore 无服务端就绪态，按同一规则以 `running` 组装；文案 `qtTrId` |
| 行字段 | provider 行：`keyReadonly`、`credentialText` | `rebuildProviders()` 计算并写入行 | ULinCore 适配计算并写入行 |
| 行字段 | model 行：`providerKeyReadonly`、`providerCredentialText`、`reasoningText`、`configSourceText`、`writebackText` | `rebuildProviders()` 写入 modelRows | ULinCore 适配写入 modelRows |
| 行字段 | provider 行其余字段（`label/displayName/settingsNs/declared/...`）与 model 行基础字段 | 保持现有 row schema | 按 DSH 同构 schema 输出（含 `reasoningDisabled`、`levels`、`settingsNs`、`settingsWritable` 等） |
| 命令 | `submitModelForm(provider, id, name, contextWindow, maxTokens, efforts, apiKey)` | `SettingsController::submitModelForm` 现有实现，保留 `maxTokens` | ULinCore 侧同签名，但 `maxTokens` 为可选软上限：留空/0 表示不限制（不发送 `max_tokens`）；先可选保存 key，温度默认 0.2，写回后反馈文案 `qtTrId` |
| 命令 | `saveApiKey(provider, apiKey)` / `discover(provider, apiKey)` / `createCustomProvider(...)` / `removeModel(provider, id)` | `SettingsController` 现有实现 | ULinCore 侧实现：`updateProvider`、`fetchModels`、`addProvider + addModel`、`removeModel`，文案/反馈 `qtTrId` |
| 命令/查询 | `routeHint(provider)` / `supportsThinkingLevels(provider)` | `SettingsController` 现有实现 | ULinCore 侧返回各自结果（`supportsThinkingLevels` 当前恒 false；`routeHint` 返回翻译串 `model_route_hint_ulincore`） |

### 4.3 QML 页面保留与删除

| 保留（纯 UI 状态/绑定） | 删除（逻辑/文案拼装） |
|---|---|
| `expandedKeys`、`isExpanded`、`toggleRow`、`keyOf`（展开态属于 QML-only UI 状态） | `statusText()`、`credentialText(row)`、`reasoningText(row)`、`configSourceText(row)`、`writebackText(row)` |
| `formOpen`、`candidatesVisible`、`providerOptions`、`currentProvider`、`isCustomProvider`（表单开合与下拉选择态） | `providerRowFor()`、`keyReadonly()`、`credentialReadonly()`（改读行字段/桥属性） |
| 视觉排版、Flickable 滚动定位、右键菜单弹层 | `UlinCoreModelAdapter.qml` 整个文件及其所有 `function` |

R-1 同步项：两页内硬编码的 `"自定义…"`、`"保存提供商"` 等中文改为 `qsTrId`；C++ 新文案用 `qtTrId`；新增 key 同时写入 `ulinhub_en.ts` 与 `ulinhub_zh_CN.ts`，并按仓库流程重新生成 `.qm`（否则界面会显示 key 本身）。

### 4.4 验收（P0-1）

- 两个页面内不再出现 `statusText/credentialText/reasoningText/configSourceText/writebackText/keyReadonly/credentialReadonly/providerRowFor` 等函数；无中文 UI 字面量；`UlinCoreModelAdapter.qml` 已删除且 qrc 无残留。
- DSH 与 ULinCore 两侧各自可独立完成：新增模型（带/不带 key；最大输出可选，留空不限制）、保存 key、获取候选模型、自定义提供商、删除模型、只读/失败状态文案显示；只读状态下表单禁用。
- `qmllint` 无新增错误；Debug 全量构建 EXIT=0；切换语言后两侧文案正确、无裸 key。

---

## 5. 分批执行计划

| 批次 | 范围 | 主要产出 | 退出条件 |
|---|---|---|---|
| 1 | P0-1 + `UlinCoreModelAdapter` | DSH `SettingsController/SettingsBridge` 行字段与 `statusText`；ULinCore 同构适配与命令；两页改绑；删除适配器；`UlinCoreModelChip` 通知链修复 | §4.4 验收通过；`qmllint`/Debug 构建通过 |
| 2 | P0-2 ~ P0-5 | 消息模型预处理 role；skin 消息件去逻辑；交互件/任务/目标迁 basic；会话栏溢出逻辑进 C++；风格包内重复逻辑清理 | skin 目录无 `Hub.*` 业务动作与解析函数；两档构建通过 |
| 3 | P0-6、P1-1 | 终端键盘编码与色表统一；文本预览语言映射与分块下沉 | 终端输入/显示回归；文件预览分页回归 |
| 4 | P1-2 ~ P1-8 | 浏览器、会话栏、插件市场、顶栏、widgets、skin/settings 控件及零散文案整改 | 所有新增/迁移文件无中文字面量；`widgets/` 不依赖 `Hub` |
| 5 | P1-9 + 复审 | `QmlBridge` 领域逻辑下沉 `common`；全量复审 | 复审清单全部通过，结论更新为“通过” |

执行约定：

- 每批改动后运行 `qmllint`（改动文件）、Debug 构建（EXIT=0），涉及 `.ts` 的同步重建 `.qm` 并抽测切语言。
- 涉及 `.vcxproj` / `.filters` 的新增文件按 `misc/tools/vcxproj-sync.py` 规则同步；`qml.qrc` 增删文件同批提交。
- 不修改 `assets/style-example/**` 目录结构（O-1），仅处理 P0-5 落地后风格包内被下沉的重复行为逻辑。

---

## 6. 复审清单

- [x] 三个分层规则：QML 无业务/解析/适配逻辑（除合规项列出的 QML-only UI 逻辑）；`skin` 无 `Hub` 直接动作、无业务计算；`widgets` 不依赖宿主单例。
- [x] `basic/settings/dsh/ModelListPage.qml` 与 `basic/settings/ulincore/ModelsPage.qml` 保留双份，逻辑分别在 DSH 侧与 ULinCore 侧 C++；`UlinCoreModelAdapter.qml` 已删除。
- [x] 全部新增/迁移文案走 `qsTrId` / `qtTrId`，两个 `.ts` 同步，`.qm` 已更新。
- [x] `qmlbridge` 只做桥接，新增逻辑已落到 `common/**` 对应模块。
- [x] `qmllint` 无新增错误，Debug 构建 EXIT=0；代码层复审通过（交互式 GUI 回归待人工确认）。
- [x] O-1 保持现状，未纳入本次改动。

复审备注（2026-12-16）：`skin` 保留的 `Hub.*` 仅为 `MarkdownBody` 的文档挂接/装饰刷新与 `CodeBlock` 高亮展示（§3.4 合规项），业务动作已改为信号交由 `basic` 处理；`widgets` 已无 `Hub.*`。批次 5 将后端切换状态机、权限预设、计划任务与技能目录分别下沉到 `common/settings/MasterBackendSwitcher`、`common/agent/dsh/SessionPermissions`、`common/agent/dsh/ScheduleController`、`common/agent/dsh/SkillCatalog`。
