// Fluent · 通用卡片
// 属性契约与内置 widgets/Card.qml 一致（default content / radius / color / borderColor /
// bordered / padding / shadowEnabled / shadowBlur / shadowDy / shadowColor）。
// 造型：Win11 卡片 = 1px 细描边 + 半透明面，**不加渐变、不加重阴影**（tonal elevation）。
// 阴影：与内置同步为共享九宫格 —— 采样一张 qrc 阴影图，不再给每张卡建 MultiEffect 离屏纹理；
//       形状由图片 border(48) 决定，浓淡由 shadowColor.a（theme-*.json 的 shadow）控制，
//       shadowBlur/shadowDy 仅为属性契约保留，新方案下不再参与绘制。
//       2026-12：本包的 shadow* 令牌已全部 alpha=0，阴影默认不出现；属性保留以兼容调用方。
import QtQuick
import ULinHub 1.0

Item {
    id: root

    default property alias content: contentHolder.data

    property real radius: Theme.radius.card
    property color color: Theme.color.cardBg
    property color borderColor: Theme.color.border
    property bool bordered: true
    property real padding: Theme.spacing.cardPadding

    property bool shadowEnabled: false
    property real shadowBlur: Theme.shadow.cardBlur
    property real shadowDy: Theme.shadow.cardDy
    property color shadowColor: Theme.color.shadow

    Rectangle {
        id: surface
        anchors.fill: parent
        radius: root.radius
        color: root.color
        border.width: root.bordered ? 1 : 0
        border.color: root.borderColor
    }

    // 共享九宫格阴影：与内置 widgets/Card、skin/chat/AgentBubble 同一张图。
    // 主题 shadow alpha=0 时整层透明，无需另设开关。
    BorderImage {
        id: shadow
        z: -1
        x: surface.x - 48
        y: surface.y - 48
        width: surface.width + 96
        height: surface.height + 96
        source: "qrc:/ULinHub/images/shadow-card.png"
        border { left: 48; right: 48; top: 48; bottom: 48 }
        horizontalTileMode: BorderImage.Stretch
        verticalTileMode: BorderImage.Stretch
        opacity: root.shadowColor.a
        smooth: true
        visible: root.shadowEnabled && root.shadowColor.a > 0
    }

    Item {
        id: contentHolder
        anchors.fill: parent
        anchors.margins: root.padding
    }
}
