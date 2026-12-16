// 会话目标条行为壳：状态文案来自 Hub.goalPhaseText，目标动作在 basic 层触发。

import QtQuick
import ULinHub 1.0
import "../../skin/chat" as Skin

Item {
    id: root

    readonly property var goal: Hub.goal || ({})
    readonly property bool hasGoal: goal.id !== undefined && goal.phase !== "complete"
    implicitHeight: view.implicitHeight

    Skin.GoalDock {
        id: view
        anchors.fill: parent
        goal: root.goal
        hasGoal: root.hasGoal
        phaseText: Hub.goalPhaseText
        onToggleRequested: Hub.actOnGoal(root.goal.phase === "active" ? "pause" : "resume")
        onClearRequested: Hub.actOnGoal("clear")
        onEditSubmitted: (text) => Hub.actOnGoal("edit", text)
    }
}
