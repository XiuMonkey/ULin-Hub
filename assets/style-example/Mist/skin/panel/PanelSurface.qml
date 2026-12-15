import QtQuick
import ULinHub 1.0

// 停靠时只弯向阅读区。拿起后背景收回窗口内，整栏和单个页签共用四角轮廓。
Item {
    id: root
    property bool shadow: false
    property bool floating: false

    Rectangle {
        id: face
        anchors.fill: parent
        anchors.rightMargin: root.floating ? 0 : 1 - Theme.spacing.windowMargin
        anchors.topMargin: root.floating ? 0 : -6
        anchors.bottomMargin: anchors.topMargin
        readonly property real curve: root.floating ? 18 : 24
        topLeftRadius: curve
        bottomLeftRadius: curve
        topRightRadius: root.floating ? curve : 0
        bottomRightRadius: topRightRadius
        antialiasing: true
        border.width: root.floating ? 1 : 0
        border.color: Theme.color.inputBorder

        // 两端保留一点底色，转角在浅色和深色下都能看清。
        readonly property color edge: root.floating ? Theme.color.panelBg
            : Qt.tint(Theme.color.windowBg, Qt.alpha(Theme.color.sessionBarBg, 0.72))
        gradient: Gradient {
            GradientStop { position: 0; color: face.edge }
            GradientStop { position: 0.17; color: Theme.color.sessionBarBg }
            GradientStop { position: 0.83; color: Theme.color.sessionBarBg }
            GradientStop { position: 1; color: face.edge }
        }
    }
}
