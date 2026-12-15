// Mist · 当前行只用底色，悬停显示时间和菜单。
import QtQuick
import ULinHub 1.0
import "../../widgets"

Item {
    id: root

    property string title: ""
    property bool running: false
    property bool selected: false
    property string timeText: ""   // 预格式化的相对时间，可能为空（空 = 不渲染也不占位）

    signal selectRequested()
    signal deleteRequested()
    signal menuRequested()

    implicitHeight: 34

    // 指针移进 ⋯ 子按钮时 rowMouse 会丢 hover；聚合子按钮 hovered，避免时间/⋯ 在指针悬停时淡出。
    readonly property bool hovered: rowMouse.containsMouse || moreButton.hovered
    readonly property bool showMeta: hovered || selected

    QtObject {
        id: metaFade
        property real value: root.showMeta ? 1 : 0
        Behavior on value {
            NumberAnimation { duration: 160; easing.type: Easing.OutCubic }
        }
    }

    // 底板：悬停 hoverBg、选中 activeBg（设计稿 .session-row:hover / .active）。
    // 底色恒定、只淡入透明度（曲线复用上面 metaFade）：从 "transparent" 做 ColorAnimation 会
    // 插值经过偏黑值，深色主题下看起来"先忽然变深再变浅"，opacity 淡入没有这个问题。
    Rectangle {
        anchors.fill: parent
        radius: 7
        color: root.selected ? Theme.color.activeBg : Theme.color.hoverBg
        opacity: metaFade.value
    }

    MouseArea {   // 整行点击：左键选中，右键归档会话（M3b 原路径）
        id: rowMouse
        anchors.fill: parent
        hoverEnabled: true
        acceptedButtons: Qt.LeftButton | Qt.RightButton
        cursorShape: Qt.PointingHandCursor
        onClicked: (mouse) => {
            if (mouse.button === Qt.RightButton)
                root.deleteRequested()
            else
                root.selectRequested()
        }
    }

    // 运行中：6px accent 圆点 + 16% 光晕，2s 呼吸（设计稿 @keyframes pulse）。
    // 不运行时 visible=false —— 宽度仍是 6px，起“隐形占位”作用，标题起点不变。
    Item {
        id: runningDot
        anchors.left: parent.left
        anchors.leftMargin: 22      // 设计稿 .session-row { padding: 0 8px }
        anchors.verticalCenter: parent.verticalCenter
        width: 6
        height: 6
        visible: root.running

        Rectangle {   // 光晕：accent 16%（设计稿 box-shadow 0 0 0 3px color-mix(...16%...)）
            anchors.centerIn: parent
            width: 12
            height: 12
            radius: 6
            color: Qt.rgba(Theme.color.accent.r, Theme.color.accent.g, Theme.color.accent.b, 0.16)
        }

        Rectangle {
            id: dot
            anchors.fill: parent
            radius: 3
            color: Theme.color.accent

            SequentialAnimation on opacity {
                running: root.running
                loops: Animation.Infinite
                NumberAnimation { from: 1.0; to: 0.45; duration: 1000; easing.type: Easing.InOutSine }
                NumberAnimation { from: 0.45; to: 1.0; duration: 1000; easing.type: Easing.InOutSine }
            }
        }
    }

    Text {   // 标题：常态 secondary，悬停/选中提亮 primary；选中再加 500（设计稿 .session-row.active）
        id: titleText
        anchors.left: runningDot.right
        anchors.leftMargin: 7
        anchors.right: !root.hovered ? parent.right : (root.timeText.length > 0 ? timeText.left : moreButton.left)
        anchors.rightMargin: 7
        anchors.verticalCenter: parent.verticalCenter
        text: root.title
        color: root.showMeta ? Theme.color.textPrimary : Theme.color.textSecondary
        font.family: Theme.font.uiFamily
        font.pixelSize: 13   // 设计稿 12.5px；QML font.pixelSize 只有整数，取 13（Theme.font.body 同值）
        font.weight: root.selected ? Theme.font.weightMedium : Font.Normal
        elide: Text.ElideRight
    }

    Text {   // 相对时间：10px caption，只动 opacity；空串时 visible=false 且不占位
        id: timeText
        anchors.right: moreButton.left
        anchors.rightMargin: 7
        anchors.verticalCenter: parent.verticalCenter
        visible: root.timeText.length > 0
        text: root.timeText
        color: Theme.color.textCaption
        font.family: Theme.font.uiFamily
        font.pixelSize: 10
        opacity: root.hovered ? 1 : 0
    }

    IconButton {   // 尾部「更多」：18px 热区、13px 图标，悬停显示；点击只发 menuRequested
        id: moreButton
        anchors.right: parent.right
        anchors.rightMargin: 8
        anchors.verticalCenter: parent.verticalCenter
        boxSize: 18
        iconSize: 13
        iconSource: "qrc:/ULinHub/icons/ui/more-horizontal.svg"
        iconColor: moreButton.hovered ? Theme.color.textPrimary : Theme.color.textCaption
        opacity: root.hovered ? 1 : 0
        onClicked: root.menuRequested()
    }
}
