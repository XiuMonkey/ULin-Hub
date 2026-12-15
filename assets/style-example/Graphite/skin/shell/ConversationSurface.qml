import QtQuick
import ULinHub 1.0

Item {
    id: root
    default property alias content: holder.data

    property bool surfaceEnabled: true
    property color surfaceColor: Theme.color.contentBg
    property color surfaceBorder: Theme.color.border
    property real radius: Theme.radius.panel

    // 上沿与顶栏相接，分隔线不随消息滚动。
    Rectangle {
        anchors.fill: parent
        visible: root.surfaceEnabled
        bottomLeftRadius: root.radius
        bottomRightRadius: root.radius
        color: root.surfaceColor

        Rectangle {
            width: parent.width
            height: 1
            color: root.surfaceBorder
        }
    }

    Item { id: holder; anchors.fill: parent }
}
