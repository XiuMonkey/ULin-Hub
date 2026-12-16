import QtQuick
import ULinHub 1.0

Item {
    id: root
    property bool current: false
    property bool hovered: false

    Rectangle {
        anchors.centerIn: parent
        width: root.hovered ? 14 : root.current ? 11 : 7
        height: root.current ? 3 : 2
        radius: 2
        color: root.current || root.hovered ? Theme.color.textSecondary : Theme.color.textSecondary
        opacity: root.hovered ? 1 : root.current ? 0.93 : 0.26
        Behavior on width { NumberAnimation { duration: 120; easing.type: Easing.OutCubic } }
        Behavior on opacity { NumberAnimation { duration: 100 } }
    }
}
