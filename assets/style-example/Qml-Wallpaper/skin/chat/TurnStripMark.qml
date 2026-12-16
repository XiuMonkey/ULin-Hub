import QtQuick
import ULinHub 1.0

Item {
    id: root
    property bool current: false
    property bool hovered: false

    Rectangle {
        anchors.centerIn: parent
        width: tick.width + 3
        height: tick.height + 3
        radius: 3
        color: Theme.color.windowBg
        opacity: root.current || root.hovered ? 0.92 : 0.58
    }
    Rectangle {
        id: tick
        anchors.centerIn: parent
        width: root.hovered ? 17 : root.current ? 14 : 10
        height: root.current ? 3 : 2
        radius: 2
        color: root.current || root.hovered ? Theme.color.textPrimary : Theme.color.textSecondary
        opacity: root.hovered ? 1 : root.current ? 0.93 : 0.44
        Behavior on width { NumberAnimation { duration: 120; easing.type: Easing.OutCubic } }
        Behavior on opacity { NumberAnimation { duration: 100 } }
    }
}
