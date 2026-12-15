// 霜玻 · 通用卡片
// 属性契约与内置 widgets/Card.qml 一致（default content / radius / color / borderColor /
// bordered / padding / shadowEnabled / shadowBlur / shadowDy / shadowColor）。
// 造型：大圆角玻璃面 —— 半透明底（色板里带 alpha）+ 冷白高光边 + 顶部一层自上而下的柔光。
// 阴影：与内置同步为共享九宫格 —— 采样一张 qrc 阴影图，不再给每张卡建 MultiEffect 离屏纹理；
//       形状由图片 border(48) 决定，浓淡由 shadowColor.a（theme-*.json 的 shadow）控制，
//       shadowBlur/shadowDy 仅为属性契约保留，新方案下不再参与绘制。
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

        // 玻璃的"上亮下暗"：一层同圆角的竖向渐变盖在面上
        Rectangle {
            anchors.fill: parent
            radius: parent.radius
            gradient: Gradient {
                GradientStop { position: 0.0; color: Qt.rgba(255, 255, 255, Theme.isDark ? 0.10 : 0.55) }
                GradientStop { position: 0.42; color: Qt.rgba(255, 255, 255, 0.0) }
                GradientStop { position: 1.0; color: Qt.rgba(0, 0, 0, Theme.isDark ? 0.12 : 0.02) }
            }
        }
    }

    // 共享九宫格阴影：与内置 widgets/Card、skin/chat/AgentBubble 同一张图。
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
        visible: root.shadowEnabled
    }

    Item {
        id: contentHolder
        anchors.fill: parent
        anchors.margins: root.padding
    }
}
