// 通用卡片：圆角面 + 半像素描边 + 可选阴影（MultiEffect 一次 GPU 绘制）。
// 阴影由 MultiEffect 的 autoPadding 自身撑开，调用方不需要预留留白。

import QtQuick
import ULinHub 1.0

Item {
    id: root

    default property alias content: contentHolder.data   // 内容默认填进 padding 之内

    property real radius: Theme.radius.card
    property color color: Theme.color.cardBg
    property color borderColor: Theme.color.border
    property bool bordered: true
    property real padding: Theme.spacing.cardPadding

    property bool shadowEnabled: false   // 是否画阴影；下面三项是像素规格（Theme.shadow.*）
    property real shadowBlur: Theme.shadow.cardBlur
    property real shadowDy: Theme.shadow.cardDy
    property color shadowColor: Theme.color.shadow

    Rectangle {   // 卡片本体：阴影改由共享九宫格绘制，本体始终可见
        id: surface
        anchors.fill: parent
        radius: root.radius
        color: root.color

        // 浮起面的边不是 border 而是半像素环（官方 --dsw-elevation-stroke: 0 0 0 .5px），
        // 这里同厚：0.5 逻辑px（DPR 2 时正好一个物理像素）。
        border.width: root.bordered ? 0.5 : 0
        border.color: root.borderColor
    }

    // 共享九宫格阴影：与 AgentBubble 同一张图，避免每个 Card 各自建 MultiEffect 离屏纹理。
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
