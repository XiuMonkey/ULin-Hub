import QtQuick
import ULinHub 1.0

Item {
    id: root
    property bool shadow: false

    // Shell 已为顶栏左右留白。只把底板延伸到会话列两侧，控件仍按客户端布局。
    Rectangle {
        anchors.fill: parent
        anchors.leftMargin: -Theme.spacing.columnClearance
        anchors.rightMargin: -Theme.spacing.columnClearance
        anchors.bottomMargin: -Theme.shadow.topBarGap
        topLeftRadius: Theme.radius.panel
        topRightRadius: Theme.radius.panel
        color: Theme.color.topBarBg
    }
}
