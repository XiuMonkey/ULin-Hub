// 会话目标条视觉件：DSH Web 的 GoalBar 同款位置——输入框上方一条 36px 的紧凑条。
// 状态由 basic/chat/GoalDock.qml 传入；交互只发信号，不直接执行目标动作。

import QtQuick
import QtQuick.Controls.Basic
import ULinHub 1.0
import "../../widgets"

Item {
    id: root

    property var goal: ({})
    property bool hasGoal: false
    property string phaseText: ""

    property bool editing: false

    signal toggleRequested()
    signal clearRequested()
    signal editSubmitted(string text)

    implicitHeight: hasGoal ? bar.height : 0

    function beginEdit() {
        editField.text = root.goal.objective || ""
        root.editing = true
        editField.forceActiveFocus()
    }

    function commitEdit() {
        if (!root.editing)
            return
        root.editing = false
        root.editSubmitted(editField.text)
    }

    Rectangle {
        id: bar
        visible: root.hasGoal
        width: root.width
        height: 36
        radius: Theme.radius.card
        color: Theme.color.composerBg || Theme.color.panelBg
        border.width: 0.5
        border.color: Theme.color.inputBorder

        LineIcon {
            id: glyph
            anchors.left: parent.left
            anchors.leftMargin: 12
            anchors.verticalCenter: parent.verticalCenter
            name: "goal"
            size: 14
            color: Theme.color.textTertiary
        }

        Text {
            id: phase
            anchors.left: glyph.right
            anchors.leftMargin: 8
            anchors.verticalCenter: parent.verticalCenter
            text: root.phaseText
            color: Theme.color.textPrimary
            font.family: Theme.font.uiFamily
            font.pixelSize: Theme.font.caption
            font.weight: Theme.font.weightMedium
        }

        Text {
            id: objective
            visible: !root.editing
            anchors.left: phase.right
            anchors.leftMargin: 8
            anchors.right: rounds.left
            anchors.rightMargin: 8
            anchors.verticalCenter: parent.verticalCenter
            text: root.goal.objective || ""
            color: Theme.color.textSecondary
            font.family: Theme.font.uiFamily
            font.pixelSize: Theme.font.caption
            elide: Text.ElideRight
        }

        TextField {
            id: editField
            visible: root.editing
            anchors.left: phase.right
            anchors.leftMargin: 8
            anchors.right: actions.left
            anchors.rightMargin: 8
            anchors.verticalCenter: parent.verticalCenter
            height: 26
            selectByMouse: true
            placeholderText: qsTrId("chat_goal_edit_placeholder")
            color: Theme.color.textPrimary
            placeholderTextColor: Theme.color.textTertiary
            font.family: Theme.font.uiFamily
            font.pixelSize: Theme.font.caption
            background: Rectangle {
                radius: 6
                color: Theme.color.inputBg || "transparent"
                border.width: 1
                border.color: Theme.color.inputBorder
            }
            onAccepted: root.commitEdit()
            Keys.onEscapePressed: root.editing = false
        }

        Text {
            id: rounds
            visible: !root.editing
            anchors.right: actions.left
            anchors.rightMargin: 10
            anchors.verticalCenter: parent.verticalCenter
            text: qsTrId("chat_goal_rounds_fmt").arg(root.goal.roundsStarted || 0).arg(root.goal.maxGoalRounds || 0)
            color: Theme.color.textTertiary
            font.family: Theme.font.uiFamily
            font.pixelSize: Theme.font.small
        }

        Row {
            id: actions
            anchors.right: parent.right
            anchors.rightMargin: 5
            anchors.verticalCenter: parent.verticalCenter
            spacing: 1

            // active：暂停；paused/blocked：继续。两个状态共用一个位置。
            Item {
                width: 28
                height: 28
                visible: !root.editing && (root.goal.phase === "active" || root.goal.phase === "paused" || root.goal.phase === "blocked")

                Rectangle {
                    anchors.fill: parent
                    radius: 14
                    color: pauseMouse.containsMouse ? Theme.color.hoverBg : "transparent"
                }

                LineIcon {
                    anchors.centerIn: parent
                    name: root.goal.phase === "active" ? "pause" : "play"
                    size: 14
                    color: Theme.color.textTertiary
                }

                MouseArea {
                    id: pauseMouse
                    anchors.fill: parent
                    hoverEnabled: true
                    cursorShape: Qt.PointingHandCursor
                    onClicked: root.toggleRequested()
                }

                ToolTip.visible: pauseMouse.containsMouse
                ToolTip.delay: 300
                ToolTip.timeout: 2000
                ToolTip.text: root.goal.phase === "active" ? qsTrId("chat_goal_pause") : qsTrId("chat_goal_resume")
            }

            Item {
                width: 28
                height: 28
                visible: !root.editing

                Rectangle {
                    anchors.fill: parent
                    radius: 14
                    color: editMouse.containsMouse ? Theme.color.hoverBg : "transparent"
                }

                LineIcon {
                    anchors.centerIn: parent
                    name: "edit"
                    size: 14
                    color: Theme.color.textTertiary
                }

                MouseArea {
                    id: editMouse
                    anchors.fill: parent
                    hoverEnabled: true
                    cursorShape: Qt.PointingHandCursor
                    onClicked: root.beginEdit()
                }

                ToolTip.visible: editMouse.containsMouse
                ToolTip.delay: 300
                ToolTip.timeout: 2000
                ToolTip.text: qsTrId("chat_goal_edit")
            }

            Item {
                width: 28
                height: 28
                visible: !root.editing

                Rectangle {
                    anchors.fill: parent
                    radius: 14
                    color: clearMouse.containsMouse ? Theme.color.hoverBg : "transparent"
                }

                LineIcon {
                    anchors.centerIn: parent
                    name: "trash"
                    size: 14
                    color: Theme.color.textTertiary
                }

                MouseArea {
                    id: clearMouse
                    anchors.fill: parent
                    hoverEnabled: true
                    cursorShape: Qt.PointingHandCursor
                    onClicked: root.clearRequested()
                }

                ToolTip.visible: clearMouse.containsMouse
                ToolTip.delay: 300
                ToolTip.timeout: 2000
                ToolTip.text: qsTrId("chat_goal_clear")
            }

            Item {
                width: 28
                height: 28
                visible: root.editing

                Rectangle {
                    anchors.fill: parent
                    radius: 14
                    color: saveMouse.containsMouse ? Theme.color.hoverBg : "transparent"
                }

                Text {
                    anchors.centerIn: parent
                    text: "✓"
                    color: Theme.color.accent
                    font.pixelSize: 14
                }

                MouseArea {
                    id: saveMouse
                    anchors.fill: parent
                    hoverEnabled: true
                    cursorShape: Qt.PointingHandCursor
                    onClicked: root.commitEdit()
                }
            }

            Item {
                width: 28
                height: 28
                visible: root.editing

                Rectangle {
                    anchors.fill: parent
                    radius: 14
                    color: cancelMouse.containsMouse ? Theme.color.hoverBg : "transparent"
                }

                LineIcon {
                    anchors.centerIn: parent
                    name: "close"
                    size: 12
                    color: Theme.color.textTertiary
                }

                MouseArea {
                    id: cancelMouse
                    anchors.fill: parent
                    hoverEnabled: true
                    cursorShape: Qt.PointingHandCursor
                    onClicked: root.editing = false
                }
            }
        }

        ToolTip.visible: barHover.hovered && root.goal.phase === "blocked"
        ToolTip.text: root.goal.blockedReason || ""

        HoverHandler {
            id: barHover
        }
    }
}
