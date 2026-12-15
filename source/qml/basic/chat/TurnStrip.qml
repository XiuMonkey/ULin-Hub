import QtQuick
import ULinHub 1.0

Item {
    id: root
    property var messageList: null
    readonly property var turns: Hub.messages ? Hub.messages.turnMarkers : []
    readonly property int step: 20
    property int chosenTurn: -1
    visible: turns.length > 1 && !!messageList && messageList.visible

    function choose(index) {
        if (!messageList || !turns[index])
            return
        messageList.jumpToTurn(turns[index].row)
        // 短会话或最后几轮可能无法滚到顶端，仍要标出刚刚点击的轮次。
        chosenTurn = index
    }
    Connections {
        target: root.messageList
        function onContentYChanged() { root.chosenTurn = -1 }
    }

    // 贴底时指向最新一轮。阅读历史时以视口顶部的消息为准，跨过行间留白。
    readonly property int activeTurn: {
        const view = messageList
        if (!view || !view.count || !turns.length)
            return -1
        if (chosenTurn >= 0)
            return chosenTurn
        if (view.followBottom)
            return turns.length - 1
        const x = view.width / 2
        const y = view.contentY + view.topMargin + 2
        let row = view.indexAt(x, y)
        if (row < 0)
            row = view.indexAt(x, y + view.spacing + 1)
        let lo = 0, hi = turns.length
        while (lo < hi) {
            const mid = (lo + hi) >> 1
            if (turns[mid].row <= row)
                lo = mid + 1
            else
                hi = mid
        }
        return Math.max(0, lo - 1)
    }

    function revealCurrent() {
        if (visible && activeTurn >= 0 && marks.count > activeTurn)
            marks.positionViewAtIndex(activeTurn, ListView.Contain)
    }
    onActiveTurnChanged: Qt.callLater(revealCurrent)
    onVisibleChanged: Qt.callLater(revealCurrent)
    onTurnsChanged: {
        chosenTurn = -1
        Qt.callLater(revealCurrent)
    }

    ListView {
        id: marks
        anchors.centerIn: parent
        width: parent.width
        height: Math.min(count * root.step, Math.max(0, parent.height - 32))
        onHeightChanged: Qt.callLater(root.revealCurrent)
        clip: true
        boundsBehavior: Flickable.StopAtBounds
        model: root.turns
        currentIndex: -1
        delegate: Item {
            id: markRow
            required property var modelData
            required property int index
            width: marks.width
            height: root.step
            Accessible.role: Accessible.Button
            Accessible.name: modelData.preview
            Accessible.onPressAction: root.choose(index)

            Loader {
                anchors.fill: parent
                source: Style.url("skin/chat/TurnStripMark.qml")
                onLoaded: {
                    item.current = Qt.binding(function () { return markRow.index === root.activeTurn })
                    item.hovered = Qt.binding(function () { return markRow.index === root.hoverIndex })
                }
            }

            MouseArea {
                anchors.fill: parent
                cursorShape: Qt.PointingHandCursor
                onClicked: root.choose(markRow.index)
            }
        }
        HoverHandler { id: pointer }
    }

    // 只创建一个预览。滚动时隐藏，沿条带移动时直接切换内容。
    readonly property int hoverIndex: visible && pointer.hovered && !marks.moving
        ? Math.floor((pointer.point.position.y + marks.contentY - marks.originY) / step) : -1
    readonly property var hoveredTurn: turns[hoverIndex] || null
    property bool previewOpen: false
    onHoveredTurnChanged: {
        if (!hoveredTurn)
            previewOpen = false
    }
    Timer {
        interval: 140
        running: !!root.hoveredTurn && !root.previewOpen
        onTriggered: root.previewOpen = true
    }
    Loader {
        active: root.previewOpen && !!root.hoveredTurn
        x: root.width + 10
        y: Math.round(Math.max(4, Math.min(root.height - height - 4,
            marks.y + (root.hoverIndex + 0.5) * root.step - (marks.contentY - marks.originY) - height / 2)))
        source: Style.url("skin/chat/TurnStripPreview.qml")
        onLoaded: {
            item.previewText = Qt.binding(function () { return root.hoveredTurn?.preview || "" })
            item.hovered = true
            if (item.replyText !== undefined)
                item.replyText = Qt.binding(function () {
                    return root.hoveredTurn ? Hub.messages.turnReplyPreview(root.hoveredTurn.row) : ""
                })
            if (item.positionText !== undefined)
                item.positionText = Qt.binding(function () { return (root.hoverIndex + 1) + " / " + root.turns.length })
        }
    }
}
