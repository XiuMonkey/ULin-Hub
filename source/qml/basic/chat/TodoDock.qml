// 会话任务清单行为壳：计数与进度文案来自 Hub.todoSummary，视觉由 skin/chat/TodoDock.qml 负责。

import QtQuick
import ULinHub 1.0
import "../../skin/chat" as Skin

Item {
    id: root

    readonly property var summary: Hub.todoSummary || ({})
    implicitHeight: view.implicitHeight

    Skin.TodoDock {
        id: view
        anchors.fill: parent
        items: Hub.todos || []
        progressText: root.summary.progressText || ""
    }
}
