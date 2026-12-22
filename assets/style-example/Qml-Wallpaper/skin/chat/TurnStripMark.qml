import QtQuick
import ULinHub 1.0

Item {
    id: root
    property bool current: false
    property bool hovered: false

    Rectangle {
        anchors.centerIn: parent
        width: tick.width + 3
        height: tick.height + 2.4
        radius: 3
        color: Theme.color.windowBg
        opacity: root.current || root.hovered ? 0.92 : 0.58
    }
    Rectangle {
        id: tick
        anchors.centerIn: parent
        width: root.current ? 18 : root.hovered ? 17 : 10
        height: root.current ? 2.4 : 1.6
        radius: 2
        color: root.current || root.hovered ? Theme.color.textPrimary : Theme.color.textSecondary
        opacity: root.hovered ? 1 : root.current ? 0.93 : 0.44
        Behavior on width { NumberAnimation { duration: 120; easing.type: Easing.OutCubic } }
        Behavior on opacity { NumberAnimation { duration: 100 } }
    }
}
