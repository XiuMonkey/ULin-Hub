import QtQuick
import QtQuick.Effects
import ULinHub 1.0

// Rectangle.clip 只能按矩形裁剪。单独裁切已加载的内容，标题、拖动热区和启动器不进离屏纹理。
Loader {
    id: view
    layer.enabled: visible && status === Loader.Ready && width > 0 && height > 0
    layer.effect: MultiEffect {
        maskEnabled: true
        maskSource: cornerMask
    }

    // 目录树等视图本身透明，在同一裁切区域内铺底，避免视图切换时出现方角。
    Rectangle {
        anchors.fill: parent
        z: -1
        color: Theme.color.panelBg
        visible: view.status === Loader.Ready
    }

    Rectangle {
        id: cornerMask
        parent: view.parent
        width: view.width
        height: view.height
        color: "white"
        radius: Theme.radius.card
        antialiasing: true
        visible: false
        layer.enabled: view.layer.enabled
    }
}
