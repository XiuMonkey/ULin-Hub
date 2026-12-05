import QtQuick
import ULinHub 1.0

// 顶栏第二行：工作区 · 模型 · 档位。
// 普通标题和 PeerTabs 标题共用同一份实现，避免两套布局漂移。
Row {
    id: root

    spacing: 4
    height: Theme.size.statsLineHeight

    Text {
        id: statusDot

        text: "●"
        color: Hub.streaming ? Theme.color.accent : Theme.color.textTertiary
        font.pixelSize: 7
    }

    Text {
        id: metaText

        // Row 的宽度由调用方给定；给 Text 一个明确宽度，长标题才能正确 elide。
        width: Math.max(0, root.width - x)
        text: {
            const parts = []
            if (Hub.currentWorkspaceTitle.length > 0)
                parts.push(Hub.currentWorkspaceTitle)
            if (Hub.currentModelName.length > 0)
                parts.push(Hub.currentModelName)
            if (Hub.currentLevelName.length > 0)
                parts.push(Hub.currentLevelName)
            return parts.join(" · ")
        }
        color: Theme.color.textTertiary
        font.family: Theme.font.uiFamily
        font.pixelSize: Theme.font.small
        elide: Text.ElideRight
    }
}
