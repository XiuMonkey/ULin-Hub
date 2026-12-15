import QtQuick
import ULinHub 1.0

Item {
    id: root
    default property alias content: holder.data
    property bool rightSide: false

    // 仅向窗口上下缘淡出。两栏内侧保留清晰的色块边缘，不叠描边或横向渐变。
    Rectangle {
        anchors.fill: parent
        anchors.leftMargin: root.rightSide ? 0 : 1 - Theme.spacing.windowMargin
        anchors.rightMargin: root.rightSide ? 1 - Theme.spacing.windowMargin : 0
        anchors.topMargin: -Theme.spacing.contentSideInset
        anchors.bottomMargin: 1 - Theme.spacing.contentSideInset
        gradient: Gradient {
            GradientStop { position: 0; color: Theme.color.windowBg }
            GradientStop { position: 0.17; color: Theme.color.sessionBarBg }
            GradientStop { position: 0.83; color: Theme.color.sessionBarBg }
            GradientStop { position: 1; color: Theme.color.windowBg }
        }
    }
    Item { id: holder; anchors.fill: parent }
}
