import QtQuick
import ULinHub 1.0

Item {
    id: root
    property bool current: false
    property bool hovered: false

    Rectangle {
        anchors.centerIn: parent
        width: root.current ? 18 : root.hovered ? 17 : 9
        height: root.current ? 3.2 : 2.4
        radius: 2
        color: root.current || root.hovered ? Theme.color.accent : Theme.color.textSecondary
        opacity: root.hovered ? 1 : root.current ? 0.93 : 0.32
        Behavior on width { NumberAnimation { duration: 120; easing.type: Easing.OutCubic } }
        Behavior on opacity { NumberAnimation { duration: 100 } }
    }
}
