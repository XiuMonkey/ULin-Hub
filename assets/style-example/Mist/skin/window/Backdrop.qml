// Mist 明确接管背景，切换壁纸包后也保持纯色阅读区。
import QtQuick
import ULinHub 1.0

Item {
    id: root

    readonly property bool edgeToEdge: WindowBridge.maximized || WindowBridge.fullScreen   // 直接读单例，与其它组件一致；宿主不传任何契约属性进来
    readonly property real cornerRadius: edgeToEdge ? 0 : Theme.radius.window

    Rectangle {
        anchors.fill: parent
        radius: root.cornerRadius
        color: "transparent"
        border.width: root.edgeToEdge ? 0 : 1
        border.color: Theme.color.windowBorder
    }
}
