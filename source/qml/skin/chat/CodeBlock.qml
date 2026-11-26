// 代码块单元：按 DSH 官方 md code-block 规格复刻（dsh-client-ui-primitives/lib/markdown/CodeBlock.module.css）：
// 整块 = 圆角容器（--dsw-radius-lg 16），底色 markdown-code-block（light #F9FAFB / dark #1B1B1C），**没有描边**。
// 顶部 banner：padding 9px 14px、11px/18px 等宽字语言标签 + 右侧复制键（banner 底色只差一档，几乎看不见）。
// 正文 padding 16px、字号 --dsw-font-markdown-code-block = 11px/19px 等宽。
// 与官方唯一的刻意差异：官方 pre-wrap 折行，这里**不换行 + 横向滚动**。
// ⚠️ 横向滚动条不能用 Flickable 的附加属性（ScrollBar.horizontal）—— 它是覆盖层，会压住代码；
// 布局：[ 代码区（Flickable，高度=内容高，封顶 420） ] / [ 6px 间隙 ] / [ 滚动条一行（仅超宽时出现） ]。

import QtQuick
import QtQuick.Controls.Basic
import ULinHub 1.0
import "../../widgets"

Item {
    id: root

    // 选区仲裁由 MessageListView 注入：同一时刻只允许一个 TextEdit 持有选区。
    property var selectionHub: null

    property string language: ""
    property string code: ""
    property string html: ""

    // 模型里存的 html 是消息装载时按当时主题烘好的（MarkdownSegmenter 一次性切分），
    // 切主题后 text 不会因为 html 变化而重算。这里按当前主题现取高亮 HTML；
    // Theme.isDark 是显式依赖，切主题时会重新求值；CodeHighlighter 内部按亮暗缓存。
    readonly property string themedHtml: {
        var dark = Theme.isDark
        if (root.code.length === 0)
            return root.html
        var generated = Hub.highlightCode(root.language, root.code)
        return generated.length > 0 ? generated
            : (root.html.length > 0 ? root.html : root.code)
    }

    readonly property bool overflowX: scroller.contentWidth > scroller.width + 1   // 代码内容是否比可视宽度宽（决定要不要那一行滚动条）
    readonly property bool overflowY: scroller.contentHeight > scroller.height + 1  // 代码内容是否比可视高度高（垂直滚动条）

    // 官方圆角 16（--dsw-radius-lg）。取 pill（16）而不是 control（12）：control 这一档
    // 现在是官方 md(12) 给按钮/输入框用的，代码块在官方是**大一档**的 lg。
    readonly property int blockRadius: Theme.radius.pill
    readonly property int bannerHeight: 34
    readonly property int bodyPadding: 16

    readonly property color blockBg: Theme.color.codeBlockBg || Theme.color.inputBg   // 新 token 带兜底：老风格包里没有这两个键时退回近义的既有 token，不至于整块渲染失败
    readonly property color bannerBg: Theme.color.codeBlockBannerBg || Theme.color.panelBg

    implicitHeight: frame.implicitHeight

    Rectangle {
        id: frame
        anchors.left: parent.left
        anchors.right: parent.right
        implicitHeight: banner.height + contentBody.implicitHeight
        radius: root.blockRadius
        color: root.blockBg
        clip: true

        Rectangle {
            id: banner
            anchors.left: parent.left
            anchors.right: parent.right
            anchors.top: parent.top
            height: root.bannerHeight
            radius: root.blockRadius
            color: root.bannerBg

            Text {
                anchors.left: parent.left
                anchors.leftMargin: 14
                anchors.verticalCenter: parent.verticalCenter
                text: root.language.length > 0 ? root.language : "text"
                color: Theme.color.textPrimary
                font.family: Theme.font.monoFamily
                font.pixelSize: Theme.font.small      // 11px（官方 banner 11/18）
            }

            IconButton {
                id: copyButton
                anchors.right: parent.right
                anchors.rightMargin: 8
                anchors.verticalCenter: parent.verticalCenter
                boxSize: 22
                glyphSize: Theme.font.caption
                glyph: "⧉"
                tooltip: qsTrId("common_copy")
                onClicked: {
                    codeView.selectAll()
                    codeView.copy()
                    codeView.deselect()
                }
            }

            Rectangle {   // banner 下沿的细分隔线（官方 banner 与块体只差一档底色，靠这条线收口）
                anchors.left: parent.left
                anchors.right: parent.right
                anchors.bottom: parent.bottom
                height: 1
                color: Theme.color.border
            }
        }

        Column {
            id: contentBody
            anchors.left: parent.left
            anchors.right: parent.right
            anchors.top: banner.bottom
            anchors.leftMargin: root.bodyPadding
            anchors.rightMargin: root.bodyPadding
            anchors.topMargin: Theme.spacing.labelGap
            spacing: 6   // 文字与滚动条之间的呼吸间隙

            Row {
                id: codeRow
                width: parent.width
                height: scroller.height
                spacing: 6

                Flickable {
                    id: scroller
                    width: codeRow.width - vbar.width - codeRow.spacing
                    height: Math.min(codeView.contentHeight, 420)   // 代码区高度 = 内容高，封顶 420
                    contentWidth: Math.max(width, codeView.implicitWidth)
                    contentHeight: codeView.height
                    flickableDirection: Flickable.HorizontalAndVerticalFlick
                    boundsBehavior: Flickable.StopAtBounds
                    clip: true

                    TextEdit {
                        id: codeView
                        width: Math.max(scroller.width, implicitWidth)
                        height: Math.max(scroller.height, contentHeight)
                        text: root.themedHtml
                        textFormat: TextEdit.RichText
                        readOnly: true
                        selectByMouse: true
                        wrapMode: TextEdit.NoWrap
                        onSelectionStartChanged: if (selectionStart !== selectionEnd && root.selectionHub) root.selectionHub.claimSelection(codeView)
                        onSelectionEndChanged: if (selectionStart !== selectionEnd && root.selectionHub) root.selectionHub.claimSelection(codeView)
                        color: Theme.color.textPrimary
                        selectionColor: Theme.color.selectionBg
                        selectedTextColor: Theme.color.textPrimary
                        font.family: Theme.font.monoFamily
                        font.pixelSize: Theme.font.small      // 11px（官方 --dsw-font-markdown-code-block）
                    }

                    // 代码块内部可滚时，滚轮由代码块独占；到顶/到底也只消费事件，
                    // 不再把滚轮漏给外层消息列表（否则会“滚一下跳两处”）。
                    WheelHandler {
                        acceptedDevices: PointerDevice.Mouse | PointerDevice.TouchPad
                        enabled: root.overflowY || root.overflowX
                        onWheel: function(event) {
                            if (root.overflowY) {
                                const dy = event.pixelDelta.y !== 0
                                    ? event.pixelDelta.y
                                    : (event.angleDelta.y / 120) * 60
                                const maxY = Math.max(0, scroller.contentHeight - scroller.height)
                                scroller.contentY = Math.max(0, Math.min(maxY, scroller.contentY - dy))
                            } else if (root.overflowX) {
                                const dx = event.pixelDelta.x !== 0
                                    ? event.pixelDelta.x
                                    : (event.angleDelta.x / 120) * 60
                                const maxX = Math.max(0, scroller.contentWidth - scroller.width)
                                scroller.contentX = Math.max(0, Math.min(maxX, scroller.contentX - dx))
                            }
                            event.accepted = true
                        }
                    }
                }

                AppScrollBar {
                    id: vbar
                    orientation: Qt.Vertical
                    width: Math.max(Theme.size.scrollbarThickness || 0, 10)
                    height: scroller.height
                    visible: root.overflowY
                    policy: root.overflowY ? ScrollBar.AsNeeded : ScrollBar.AlwaysOff
                    size: scroller.visibleArea.heightRatio
                    position: scroller.visibleArea.yPosition

                    onPositionChanged: {
                        const maxY = Math.max(0, scroller.contentHeight - scroller.height)
                        if (maxY <= 0)
                            return
                        scroller.contentY = Math.max(0, Math.min(maxY, vbar.position * scroller.contentHeight))
                    }
                }
            }

            AppScrollBar {   // 滚动条自己占一行（不是附加覆盖层）——文字下方，绝不可能压住文字
                id: hbar
                orientation: Qt.Horizontal
                width: scroller.width
                height: Theme.size.scrollbarThickness
                visible: root.overflowX
                policy: root.overflowX ? ScrollBar.AsNeeded : ScrollBar.AlwaysOff
                size: scroller.visibleArea.widthRatio
                position: scroller.visibleArea.xPosition

                // 拖动滚动条 -> 移动代码；代码被别的方式滚动时用下面的 Binding 回写位置。
                // ⚠️ ScrollBar.position 的范围是 0..1-size（不是 0..1），不能乘
                // (contentWidth - width)，否则到最右端只滚到 (1-size) 的位置，松手后
                // 下面那条 Binding 又把 position 拉回去 —— 看起来就是滚动条回弹。
                // position 与 visibleArea.xPosition 同域，乘 contentWidth 才是正确映射。
                onPositionChanged: {
                    const maxX = Math.max(0, scroller.contentWidth - scroller.width)
                    if (maxX <= 0)
                        return
                    scroller.contentX = Math.max(0, Math.min(maxX, hbar.position * scroller.contentWidth))
                }
            }

            Binding {   // 代码区自己滚动（滚轮/拖动）时把位置同步回滚动条；拖动期间不回写，避免打架
                target: hbar
                property: "position"
                value: scroller.visibleArea.xPosition
                when: !hbar.pressed
                restoreMode: Binding.RestoreBindingOrValue
            }

            Binding {   // 同上，垂直滚动条回写
                target: vbar
                property: "position"
                value: scroller.visibleArea.yPosition
                when: !vbar.pressed
                restoreMode: Binding.RestoreBindingOrValue
            }

            Item { width: 1; height: Theme.spacing.labelGap }   // 底部留白（官方 pre 的 padding 16px 的下半截；上面由 topMargin 给了一部分）
        }
    }
}
