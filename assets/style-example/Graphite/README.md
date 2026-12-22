# Graphite · 石墨

适用于 ULin Hub 桌面版，界面契约版本 3。将 Graphite 文件夹放入客户端的 `extensions/style-pack-manager/packs/`，在风格包管理器选择「Graphite · 石墨」并应用。可以随时切回内置界面。

## 1.0.3 轮次导航

石墨短刻度放在会话卡片左侧内沿。两轮起显示，垂直居中。悬停预览问答，点击跳转。导航逻辑由客户端的 `basic/chat/TurnStrip.qml` 提供。

## 设计与范围

会话栏和面板栏保持独立。顶栏底板向两侧延伸到会话列边缘，与下方消息和输入区域组成一张连续的大卡片。灰白黑配色区分层级，保留警告色与代码语法高亮。助手气泡背景透明，共用的轻阴影也设为透明，输入框用描边表示焦点。

卡片外观由 `skin/shell/TopBarSurface.qml`、`skin/shell/ConversationSurface.qml`、两个调色板与 `metrics.json` 实现。菜单、模型选择、页签、面板调宽与脱离均沿用客户端。

从 1.0.2 起，包内的 `basic/shell/Shell.qml` 将输入框与正文限制在同一条居中列，最大宽度为 760 个逻辑像素。窄窗口沿用客户端的可用宽度，滚动条仍贴在会话卡片右侧。升级时请对照宿主的 `Shell.qml`，保留 `composerLoader.width` 和 `messageLoader` 中的 `contentInset` 两处调整，并检查顶栏留白。

顶栏副标题和输入框下方共用 `statsLineHeight`，保持客户端默认值，避免把标题挤向上沿。三栏间距 `panelGap` 也会影响输入框各行的间距。单行编辑区最小高度为 24 像素，多行输入沿用客户端的自动增高和滚动逻辑。

`previews/` 来自 Qt 离线渲染，使用示例会话、文件和简化的正文排版。
