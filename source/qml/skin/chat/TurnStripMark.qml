import QtQuick
import ULinHub 1.0

Item {
    id: root
    property bool current: false
    property bool hovered: false

    Rectangle {
        anchors.centerIn: parent
        width: root.hovered ? 17 : root.current ? 14 : 10
        height: root.current ? 3 : 2
        radius: 1.5
        color: Theme.color.textPrimary
        opacity: root.hovered ? 0.9 : root.current ? 0.64 : 0.19
        Behavior on width { NumberAnimation { duration: 120; easing.type: Easing.OutCubic } }
        Behavior on opacity { NumberAnimation { duration: 100 } }
    }
}
