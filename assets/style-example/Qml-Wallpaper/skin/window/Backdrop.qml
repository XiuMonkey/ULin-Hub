import QtQuick
import ULinHub 1.0

Item {
    id: root

    readonly property bool edgeToEdge: WindowBridge.maximized || WindowBridge.fullScreen
    readonly property real cornerRadius: edgeToEdge ? 0 : Theme.radius.window

    // Main.qml 负责整窗圆角裁剪。壁纸只需限制等比填充时溢出的部分。
    Image {
        anchors.fill: parent
        source: Style.url("wallpaper.png")
        fillMode: Image.PreserveAspectCrop
        clip: true
        asynchronous: true
        opacity: Theme.isDark ? 0.58 : 0.82
    }

    Rectangle {
        anchors.fill: parent
        radius: root.cornerRadius
        color: "transparent"
        border.width: root.edgeToEdge ? 0 : 1
        border.color: Theme.color.windowBorder
    }
}
