// Agent 消息气泡：整条消息套圆角气泡，内部按官方的三层折叠铺开。
// 层级（官方原版）：
//   「已完成」            ← 整轮行：本轮除最终输出外的一切都收在里面
//     「已完成分析」      ← 过程组：连续的 thinking/toolCall/toolResult（思考与工具同组）
//     「中间输出文字」    ← 非最终 reply：也在完成行里，隔开前后两个过程组
//     「执行了命令」      ← 只含工具、没有思考的组
//   「最终输出」          ← 最后一段 reply，始终可见
// 所以：reply 段是过程组的分界；最后一段 reply 是唯一留在完成行外面的正文。

import QtQuick
import QtQuick.Controls.Basic
import ULinHub 1.0
import "../../widgets"
import "Markdown"

Item {
    id: root

    property var segments: []
    property var blocks: []
    // 仅最终 reply 的流式尾文本；thinking/tool 不走这里。
    property string replyTail: ""

    // 流式结尾的 Markdown part 切分；有它时代码块也按 part 实时渲染。
    property var replyTailParts: []
    property bool streaming: false
    // 只在“研究”阶段（最后一块是 thinking/tool 组成的过程块）显示爬行提示；
    // 一旦开始输出正文（最后一块是 reply），提示直接收起，不做动画。
    readonly property bool showStreamingHint: {
        if (!root.streaming)
            return false
        var bs = root.blocks
        return bs.length > 0 && bs[bs.length - 1].kind === "process"
    }
    property var deliverables: []
    property string copyText: ""
    property string replyCopyText: ""
    property bool hasCopyText: false
    property string usageSummaryText: ""
    property bool hasUsage: false
    property var usageRows: []

    // 整轮耗时（turn 结束后由 C++ 写入 model 的 durationText）；空串时操作条只显示复制/用量。
    property string durationText: ""

    // 流式期间的实时耗时（来自 Hub.turnElapsedText），仅当前最后一条流式消息显示。
    property string liveElapsedText: ""
    readonly property int actionBarHeight: 26

    readonly property bool actionsVisible: !root.streaming
        && (root.hasCopyText || root.hasUsage || root.durationText.length > 0)

    signal quoteRequested(string text)
    signal linkOpenRequested(string url)
    signal deliverableOpenRequested(string path)

    function copyAll() {
        if (root.copyText.length === 0)
            return
        clipboardHelper.text = root.copyText
        clipboardHelper.selectAll()
        clipboardHelper.copy()
        clipboardHelper.deselect()
    }

    // 底部按钮只复制正文（reply 段），不把思考/工具过程带出去。
    function copyReplyOnly() {
        if (root.replyCopyText.length === 0)
            return
        clipboardHelper.text = root.replyCopyText
        clipboardHelper.selectAll()
        clipboardHelper.copy()
        clipboardHelper.deselect()
    }

    // 右键菜单「复制」：把拖选中的文字写进剪贴板（与 Ctrl+C 同一份内容）。
    // 选区在右键按下 / 弹窗抢焦点后可能被清掉，所以 press 阶段先抓成字符串；
    // 一条消息拆成多个 TextEdit（prose / 代码块 / 过程段），这里取第一个有选区的，
    // 原生拖选不能跨控件的代价照旧接受。
    property string capturedSelection: ""

    // 选区仲裁由 MessageListView 注入：同一时刻只允许一个 TextEdit 持有选区。
    property var selectionHub: null
    function syncSelection(item) {
        if (selectionHub && item && item.selectionStart !== item.selectionEnd)
            selectionHub.claimSelection(item)
    }

    function findSelectedText(item) {
        if (!item)
            return ""
        if (item.selectedText !== undefined && item.selectedText.length > 0)
            return item.selectedText
        var kids = item.children || []
        for (var i = 0; i < kids.length; ++i) {
            var t = root.findSelectedText(kids[i])
            if (t.length > 0)
                return t
        }
        // Flickable 等容器把子项挂在 contentItem 上，不在 children 里
        var ci = item.contentItem
        if (ci && ci !== item) {
            var ciKids = ci.children || []
            for (var j = 0; j < ciKids.length; ++j) {
                var t2 = root.findSelectedText(ciKids[j])
                if (t2.length > 0)
                    return t2
            }
        }
        return ""
    }

    function copySelection() {
        if (root.capturedSelection.length === 0)
            return
        selectionHelper.text = root.capturedSelection
        selectionHelper.selectAll()
        selectionHelper.copy()
        selectionHelper.deselect()
    }

    // 宽度正被外层动画驱动时按停阴影，避免源面尺寸变化反复重做离屏纹理；
    // 宿主没有该属性（独立使用或旧风格包）时视为 false。
    property bool widthAnimating: false   // 兼容宿主注入；九宫格阴影不再因宽度动画隐藏

    implicitHeight: bubble.implicitHeight
        + (root.actionsVisible ? root.actionBarHeight : 0)
        + (root.showStreamingHint ? 29 : 0)

    // 展开态必须外提：Repeater 在 segments 变化时会重建全部 delegate，存在 Collapsible 内部会被
    // 下一个流式 chunk 冲掉。Collapsible 走受控模式；成员 key 用 `type:toolName:index`，
    // 过程组 key 用 **blocks 下标**：流式只在尾部追加块，已有块下标稳定；若用 segment.start，
    // 前面插入/合并段时 start 变化，展开态会被重置回圆点。
    property var expandedKeys: ({})

    // 展开/收起前通知列表：先锚定当前视口，避免列表的贴底逻辑把刚展开的内容滚走。
    signal layoutToggled()

    function segmentKey(segment, index) {
        return (segment.type || "") + ":" + (segment.toolName || "") + ":" + index
    }

    function isSegmentExpanded(segment, index) {
        return root.expandedKeys[root.segmentKey(segment, index)] === true
    }

    function setSegmentExpanded(segment, index) {
        root.toggleKey(root.segmentKey(segment, index))
    }

    function isGroupExpanded(groupIndex) {
        return root.expandedKeys["groupIndex:" + groupIndex] === true
    }

    function toggleGroup(groupIndex) {
        root.toggleKey("groupIndex:" + groupIndex)
    }

    function toggleKey(key) {
        root.layoutToggled()
        var next = {}
        for (var k in root.expandedKeys)
            next[k] = root.expandedKeys[k]
        if (next[key] === true)
            delete next[key]
        else
            next[key] = true
        root.expandedKeys = next
    }

    function expandKey(key) {
        if (root.expandedKeys[key] === true)
            return
        var next = {}
        for (var k in root.expandedKeys)
            next[k] = root.expandedKeys[k]
        next[key] = true
        root.expandedKeys = next
    }

    readonly property bool hasProcessBlocks: {
        var bs = root.blocks
        for (var i = 0; i < bs.length; ++i) {
            if (bs[i].kind === "process")
                return true
        }
        return false
    }

    // 整轮行：C++ 侧暂无 turn 时长，只显示“已完成”；流式期间不出现。
    readonly property bool turnExpanded: root.expandedKeys["turn"] === true
    readonly property bool turnRowVisible: root.hasProcessBlocks && !root.streaming

    // 本轮结束时展开整轮行，避免过程内容在流式结束后突然消失；历史消息不触发此回调。
    onStreamingChanged: {
        if (!root.streaming && root.hasProcessBlocks)
            root.expandKey("turn")
    }

    // 共享九宫格阴影：只采样一张 160×160 的阴影图，不再给每个气泡建 MultiEffect 离屏纹理。
    // 图中心透明、四角 48px；BorderImage 只拉伸中间透明区，圆角和模糊边缘保持原样。
    // 宽度动画期间整层关掉，避免拉伸中的阴影贴图闪烁。
    BorderImage {
        id: bubbleShadow
        x: bubble.x - 48
        y: bubble.y - 48
        width: bubble.width + 96
        height: bubble.implicitHeight + 96
        source: "qrc:/ULinHub/images/shadow-card.png"
        border { left: 48; right: 48; top: 48; bottom: 48 }
        horizontalTileMode: BorderImage.Stretch
        verticalTileMode: BorderImage.Stretch
        opacity: Theme.color.shadowSubtle.a * 0.9
        smooth: true
    }

    Rectangle {
        id: bubble
        anchors.left: parent.left
        width: Math.min(Math.round(root.width * 0.82), 748)   // Web 聊天正文列默认 748px，窗口再宽也不拉满
        implicitHeight: inner.implicitHeight + 2 * Theme.spacing.buttonPadY
        radius: Theme.radius.card
        color: Theme.color.agentBubbleBg || Theme.color.panelBg

        Column {
            id: inner
            anchors.left: parent.left
            anchors.right: parent.right
            anchors.top: parent.top
            anchors.leftMargin: Theme.spacing.cardPadding
            anchors.rightMargin: Theme.spacing.cardPadding
            anchors.topMargin: Theme.spacing.buttonPadY
            spacing: Theme.spacing.labelGap

            // ---- 整轮行（官方 turn 行）：只管过程组的显隐，正文始终可见 ----
            Collapsible {
                objectName: "turnRow"
                width: parent.width
                visible: root.turnRowVisible
                controlled: true
                expanded: root.turnExpanded
                onToggled: root.toggleKey("turn")
                chevronTrailing: true          // 官方：文字在前、箭头紧跟文字右侧，且没有 leading 图标
                title: qsTrId("chat_turn_done")
                summary: ""
            }

            // ⚠️ model 必须是数字：数组每次变化都会让 Repeater 重建全部 delegate，流式时会持续闪烁；
            // 数字不变则不重建，内容变化交给 delegate 内的绑定刷新。
            Repeater {
                model: root.blocks.length
                delegate: Column {
                    id: block
                    required property int index
                    readonly property var blockData: root.blocks[index]

                    width: inner.width
                    spacing: Theme.spacing.labelGap

                    // 中间输出（非最终 reply）收进「已完成」：只有最后一段输出常显，
                    // 其余跟随整轮行展开/折叠；过程组有自己的显隐绑定，不受这里影响。
                    // 流式期间必须让中间 reply 也可见：后一步 thinking/tool 到来会把前一段
                    // reply 从 final 变成非 final，如果这里仍只认 final，刚输出的正文会瞬间消失。
                    visible: blockData.kind !== "reply" || blockData.final
                        || root.streaming || root.turnExpanded

                    // 过程组：一组连续的思考/工具，收起只剩一行“图标 + 动作短语”。
                    Collapsible {
                        id: group
                        objectName: "processGroup" + block.blockData.start
                        width: parent.width

                        // 流式期间过程组始终可见，不受整轮行控制。
                        visible: block.blockData.kind === "process" && (root.turnExpanded || root.streaming)

                        readonly property bool isTail: root.streaming
                            && (block.blockData.start + block.blockData.count) === root.segments.length
                        readonly property string activity: block.blockData.activity || "think"
                        controlled: true
                        expanded: root.isGroupExpanded(block.index)
                        onToggled: root.toggleGroup(block.index)

                        iconKind: activity === "tool" ? "tool" : "think"
                        title: isTail   // 进行中与结束后的标题分属两套文案
                            ? (activity === "tool"
                                ? qsTrId("chat_process_tools_running")
                                : qsTrId("chat_process_think_running"))
                            : (activity === "tool"
                                ? qsTrId("chat_process_tools_done")
                                : qsTrId("chat_process_think_done"))
                        summary: ""          // 分组行没有摘要
                        running: isTail

                        // 过程组只做排版；内滚下沉到成员正文，否则后面的成员行会被卷进滚动区。
                        maxBodyHeight: 0

                        Column {
                            width: parent.width
                            spacing: Theme.spacing.buttonGap

                            Repeater {
                                model: block.blockData.count   // 数字模型，流式续写时不重建 delegate

                                delegate: Collapsible {
                                    id: member
                                    objectName: "segmentCard" + member.abs
                                    width: parent.width
                                    required property int index
                                    readonly property int abs: block.blockData.start + member.index
                                    readonly property var seg: root.segments[member.abs]
                                    readonly property bool isThinking: seg.type === "thinking"
                                    readonly property bool isTail: root.streaming   // 只有流式尾巴算进行中
                                        && abs === root.segments.length - 1
                                    controlled: true   // 展开态由 root.expandedKeys 控制
                                    expanded: root.isSegmentExpanded(seg, abs)
                                    onToggled: root.setSegmentExpanded(seg, abs)

                                    iconKind: isThinking ? "think" : "tool"
                                    running: isTail

                                    // 标题与折叠摘要由 MessageListModel 预先算好，skin 只绑定。
                                    title: member.seg ? member.seg.title : ""
                                    summary: member.seg ? member.seg.summary : ""
                                    keepSummaryWhenExpanded: !isThinking   // 工具行展开后仍保留摘要
                                    maxBodyHeight: isThinking ? 400 : 260   // 限高落在成员正文，过程组不限高

                                    // 折叠时不塞正文：TextEdit 即使不可见，宽度变化仍会重排 MarkdownText。
                                    TextEdit {
                                        id: memberText
                                        objectName: "bubbleText"
                                        width: parent.width
                                        height: Math.ceil(contentHeight)

                                        // TextEdit 不自动裁切：流式追加时 contentHeight 可能晚一帧，
                                        // 不裁会把命令正文画到下一段"思考"/工具行上。
                                        clip: true
                                        text: member.expanded
                                            ? (member.seg ? member.seg.text : "")
                                            : ""
                                        textFormat: TextEdit.MarkdownText
                                        wrapMode: TextEdit.Wrap
                                        readOnly: true
                                        selectByMouse: true
                                        persistentSelection: true
                                        activeFocusOnPress: true
                                        onSelectionStartChanged: if (selectionStart !== selectionEnd) root.syncSelection(memberText)
                                        onSelectionEndChanged: if (selectionStart !== selectionEnd) root.syncSelection(memberText)
                                        color: Theme.color.textSecondary
                                        selectionColor: Theme.color.selectionBg
                                        selectedTextColor: Theme.color.textPrimary
                                        font.family: member.isThinking ? "Microsoft YaHei UI" : "Consolas"
                                        font.pixelSize: Theme.font.caption
                                    }
                                }
                            }
                        }
                    }

                    // 正文段：正文 / 代码块按出现顺序；用数字模型避免每个 chunk 重建。
                    readonly property bool replyTailActive: !!blockData.final
                        && root.replyTail.length > 0
                    readonly property var replyParts: (blockData.kind === "reply")
                        ? (replyTailActive
                            ? root.replyTailParts
                            : ((root.segments[blockData.start] || {}).parts || []))
                        : []

                    Repeater {
                        model: block.replyParts.length
                        delegate: Item {
                            id: part
                            required property int index
                            readonly property var partData: block.replyParts[index]
                            width: block.width
                            implicitHeight: (partData.kind === "code")
                                ? codeUnit.implicitHeight
                                : proseText.implicitHeight

                            // 正文交给 MarkdownBody 做块级排版；整段 TextEdit 无法正确呈现表格、列表等结构。
                            MarkdownBody {
                                id: proseText
                                selectionHub: root.selectionHub
                                visible: part.partData.kind !== "code"
                                width: parent.width
                                text: visible ? part.partData.text : ""
                                onOpenLinkRequested: (url) => root.linkOpenRequested(url)
                            }

                            CodeBlock {
                                id: codeUnit
                                selectionHub: root.selectionHub
                                visible: part.partData.kind === "code"
                                anchors.left: parent.left
                                anchors.right: parent.right
                                language: visible ? part.partData.language : ""
                                code: visible ? part.partData.text : ""
                                html: visible ? part.partData.html : ""
                            }
                        }
                    }
                    // 最终 reply 的流式尾：只更新这一块，稳定 segments/Repeater 不重建。
                    MarkdownBody {
                        // 有 part 切分时正文/代码块都走上面的 Repeater；这里只做旧路径兜底。
                        visible: block.replyTailActive && block.replyParts.length === 0
                        width: block.width
                        text: block.replyTailActive ? root.replyTail : ""
                        onOpenLinkRequested: (url) => root.linkOpenRequested(url)
                        selectionHub: root.selectionHub
                    }
                }
            }

            DeliverablesView {
                width: inner.width
        items: root.deliverables
        onOpenRequested: (path) => root.deliverableOpenRequested(path)

                // 产物只在整轮输出结束后出现：present 是在回合中间调用的，事件会先到；
                // 流式期间先压住，避免卡片抢在正文/流式尾巴前面。
                visible: !root.streaming && root.deliverables.length > 0
            }
        }
    }

    // 气泡下方的轻量操作条：复制正文 / 本轮用量。背景保持透明，只在悬停时出现淡底。
    Item {
        id: actionBar
        visible: root.actionsVisible
        anchors.top: bubble.bottom
        anchors.left: bubble.left
        anchors.leftMargin: Theme.spacing.cardPadding
        width: Math.max(0, bubble.width - 2 * Theme.spacing.cardPadding)
        height: root.actionBarHeight

        Row {
            anchors.verticalCenter: parent.verticalCenter
            spacing: 4

            Item {
                id: copyAction
                visible: root.hasCopyText
                width: 24
                height: 24

                Rectangle {
                    anchors.fill: parent
                    radius: 5
                    color: actionCopyMouse.containsMouse ? Theme.color.hoverBg : "transparent"
                }

                LineIcon {
                    anchors.centerIn: parent
                    name: "copy"
                    size: 14
                    color: Theme.color.textTertiary
                }

                MouseArea {
                    id: actionCopyMouse
                    anchors.fill: parent
                    hoverEnabled: true
                    cursorShape: Qt.PointingHandCursor
                    onClicked: root.copyReplyOnly()
                }

                ToolTip.visible: actionCopyMouse.containsMouse
                ToolTip.text: qsTrId("chat_copy_reply")
            }

            Item {
                id: usageAction
                visible: root.hasUsage
                width: usageRow.implicitWidth + 12
                height: 24

                Rectangle {
                    anchors.fill: parent
                    radius: 5
                    color: usageMouse.containsMouse ? Theme.color.hoverBg : "transparent"
                }

                Row {
                    id: usageRow
                    anchors.centerIn: parent
                    spacing: 4

                    LineIcon {
                        anchors.verticalCenter: parent.verticalCenter
                        name: "usage"
                        size: 14
                        color: Theme.color.textTertiary
                    }

                    Text {
                        anchors.verticalCenter: parent.verticalCenter
                        text: root.usageSummaryText
                        color: Theme.color.textTertiary
                        font.family: Theme.font.uiFamily
                        font.pixelSize: Theme.font.small
                    }
                }

                MouseArea {
                    id: usageMouse
                    anchors.fill: parent
                    hoverEnabled: true
                    cursorShape: Qt.PointingHandCursor
                    onClicked: usagePopup.open()
                }
            }

            // 输出用时放在两个操作按钮之后；流式期间不显示（由气泡下方实时计时接管）。
            Text {
                anchors.verticalCenter: parent.verticalCenter
                visible: root.durationText.length > 0
                text: qsTrId("trace_summary_time") + " " + root.durationText
                color: Theme.color.textTertiary
                font.family: Theme.font.uiFamily
                font.pixelSize: Theme.font.small
            }
        }
    }

    Popup {
        id: usagePopup
        parent: root
        width: 208
        padding: 10
        modal: false
        focus: true
        closePolicy: Popup.CloseOnEscape | Popup.CloseOnPressOutside
        x: Math.max(8, Math.min(root.width - width - 8, actionBar.x + usageAction.x))
        y: Math.max(8, actionBar.y - height - 6)

        background: Rectangle {
            radius: 8
            color: Theme.color.menuBg
            border.width: 1
            border.color: Theme.color.menuBorder
        }

        contentItem: Column {
            width: usagePopup.width - 20
            spacing: 5

            Text {
                text: qsTrId("chat_turn_usage")
                color: Theme.color.textPrimary
                font.family: Theme.font.uiFamily
                font.pixelSize: Theme.font.caption
                font.weight: Theme.font.weightMedium
                bottomPadding: 2
            }

            Repeater {
                model: root.usageRows

                delegate: Item {
                    required property var modelData
                    width: parent.width
                    height: 18

                    Text {
                        anchors.left: parent.left
                        anchors.verticalCenter: parent.verticalCenter
                        text: modelData.label
                        color: Theme.color.textTertiary
                        font.family: Theme.font.uiFamily
                        font.pixelSize: Theme.font.small
                    }

                    Text {
                        anchors.right: parent.right
                        anchors.verticalCenter: parent.verticalCenter
                        text: modelData.valueText
                        color: Theme.color.textSecondary
                        font.family: Theme.font.monoFamily || Theme.font.uiFamily
                        font.pixelSize: Theme.font.small
                    }
                }
            }
        }
    }

    // 流式提示：气泡下方一条极淡的分隔线 + 爬行标记 + 文案；
    // 只在最后一条 agent 消息的 streaming 期间显示，结束后高度收起。
    Rectangle {
        id: streamDivider
        visible: root.showStreamingHint
        anchors.top: bubble.bottom
        anchors.left: bubble.left
        width: bubble.width
        height: 1
        color: Theme.color.border
        opacity: 0.7
    }

    Item {
        id: streamingHint
        visible: root.showStreamingHint
        anchors.top: streamDivider.bottom
        anchors.left: bubble.left
        anchors.leftMargin: Theme.spacing.cardPadding
        width: Math.max(0, bubble.width - 2 * Theme.spacing.cardPadding)
        height: 24

        Row {
            anchors.verticalCenter: parent.verticalCenter
            spacing: 6

            CrawlMark {
                width: 20
                height: 16
                running: streamingHint.visible
            }

            Text {
                id: streamingText
                text: qsTrId("chat_streaming_hint")
                color: Theme.color.textPrimary
                font.family: Theme.font.uiFamily
                font.pixelSize: Theme.font.caption
            }

            // 小动画后面的实时计时；C++ 每秒刷新一次，空串时自然隐藏。
            Text {
                visible: root.liveElapsedText.length > 0
                text: "· " + root.liveElapsedText
                color: Theme.color.textTertiary
                font.family: Theme.font.uiFamily
                font.pixelSize: Theme.font.small
                anchors.verticalCenter: parent.verticalCenter
            }
        }

        SequentialAnimation {
            running: streamingHint.visible
            loops: Animation.Infinite
            NumberAnimation {
                target: streamingText
                property: "opacity"
                from: 0.45
                to: 0.9
                duration: 900
                easing.type: Easing.InOutSine
            }
            NumberAnimation {
                target: streamingText
                property: "opacity"
                from: 0.9
                to: 0.45
                duration: 900
                easing.type: Easing.InOutSine
            }
        }
    }

    // QML 没有独立 Clipboard 类型，借只读 TextEdit 复制全文。
    // text 只在 copyAll() 时写入，保持为空避免流式期间绑定重建全文。
    TextEdit {
        id: clipboardHelper
        visible: false
        readOnly: true
        textFormat: TextEdit.PlainText
        width: 1
        height: 1
    }

    // 复制选区用：TextEdit.copy() 只认自己的选区，借一个无绑定的隐藏 TextEdit 写字符串。
    TextEdit {
        id: selectionHelper
        visible: false
        readOnly: true
        textFormat: TextEdit.PlainText
        width: 1
        height: 1
    }

    Popup {
        id: copyMenu
        parent: root
        width: 156
        padding: 6
        modal: false
        focus: true
        closePolicy: Popup.CloseOnEscape | Popup.CloseOnPressOutside

        background: Rectangle {
            radius: 8
            color: Theme.color.menuBg
            border.width: 1
            border.color: Theme.color.menuBorder
        }

        contentItem: Column {
            width: copyMenu.width - 12
            spacing: 2

            Rectangle {
                width: parent.width
                height: 30
                radius: 5
                visible: root.capturedSelection.length > 0
                color: selCopyMouse.containsMouse ? Theme.color.hoverBg : "transparent"

                Text {
                    anchors.left: parent.left
                    anchors.leftMargin: 7
                    anchors.verticalCenter: parent.verticalCenter
                    text: qsTrId("common_copy")
                    color: Theme.color.textSecondary
                    font.family: Theme.font.uiFamily
                    font.pixelSize: Theme.font.caption
                }

                MouseArea {
                    id: selCopyMouse
                    anchors.fill: parent
                    hoverEnabled: true
                    cursorShape: Qt.PointingHandCursor
                    onClicked: {
                        root.copySelection()
                        copyMenu.close()
                    }
                }
            }

            Rectangle {
                width: parent.width
                height: 30
                radius: 5
                visible: root.capturedSelection.length > 0
                color: quoteMouse.containsMouse ? Theme.color.hoverBg : "transparent"

                Text {
                    anchors.left: parent.left
                    anchors.leftMargin: 7
                    anchors.verticalCenter: parent.verticalCenter
                    text: qsTrId("composer_quote_text")
                    color: Theme.color.textSecondary
                    font.family: Theme.font.uiFamily
                    font.pixelSize: Theme.font.caption
                }

                MouseArea {
                    id: quoteMouse
                    anchors.fill: parent
                    hoverEnabled: true
                    cursorShape: Qt.PointingHandCursor
                    onClicked: {
                        root.quoteRequested(root.capturedSelection)
                        copyMenu.close()
                    }
                }
            }

            Rectangle {
                width: parent.width
                height: 30
                radius: 5
                color: copyMouse.containsMouse ? Theme.color.hoverBg : "transparent"

                Text {
                    anchors.left: parent.left
                    anchors.leftMargin: 7
                    anchors.verticalCenter: parent.verticalCenter
                    text: qsTrId("context_copy_all")
                    color: Theme.color.textSecondary
                    font.family: Theme.font.uiFamily
                    font.pixelSize: Theme.font.caption
                }

                MouseArea {
                    id: copyMouse
                    anchors.fill: parent
                    hoverEnabled: true
                    cursorShape: Qt.PointingHandCursor
                    onClicked: {
                        root.copyAll()
                        copyMenu.close()
                    }
                }
            }
        }
    }

    TapHandler {
        acceptedButtons: Qt.RightButton
        // 右键按下时选区还在，先抓一份；Popup 打开会抢焦点，之后不再依赖原选区。
        onPressedChanged: {
            if (pressed)
                root.capturedSelection = root.findSelectedText(root)
        }
        onTapped: (eventPoint) => {
            var p = eventPoint.position
            if (root.capturedSelection.length === 0)
                root.capturedSelection = root.findSelectedText(root)
            copyMenu.x = Math.max(8, Math.min(root.width - copyMenu.width - 8, p.x))
            copyMenu.y = Math.max(8, Math.min(root.height - copyMenu.height - 8, p.y))
            copyMenu.open()
        }
    }
}
