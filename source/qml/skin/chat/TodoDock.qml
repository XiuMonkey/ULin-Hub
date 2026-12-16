// 会话任务清单视觉件：DSH Web 输入框上方的 TodoPanel 同款卡片。
// 收起时只显示「任务 + 进度」；展开后逐条显示状态：完成、进行中（转圈）、待处理。
// 数据与进度文案由 basic/chat/TodoDock.qml 传入，不在本地自己维护任务状态。

import QtQuick
import ULinHub 1.0
import "../../widgets"

Item {
    id: root

    property var items: []
    property string progressText: ""

    property bool expanded: false

    implicitHeight: card.height


    Rectangle {
        id: card
        width: root.width
        height: contentColumn.height + 12
        radius: Theme.radius.card
        color: Theme.color.composerBg || Theme.color.panelBg
        border.width: 0.5
        border.color: Theme.color.inputBorder

        Column {
            id: contentColumn
            x: 12
            y: 6
            width: Math.max(0, card.width - 17)
            spacing: root.expanded ? 8 : 0

            Item {
                id: header
                width: contentColumn.width
                height: 24

                LineIcon {
                    id: leadIcon
                    anchors.left: parent.left
                    anchors.verticalCenter: parent.verticalCenter
                    name: "checklist"
                    size: 14
                    color: Theme.color.textTertiary
                }

                Text {
                    id: title
                    anchors.left: leadIcon.right
                    anchors.leftMargin: 8
                    anchors.verticalCenter: parent.verticalCenter
                    text: qsTrId("chat_todos_title")
                    color: Theme.color.textPrimary
                    font.family: Theme.font.uiFamily
                    font.pixelSize: Theme.font.caption
                    font.weight: Theme.font.weightMedium
                }

                Text {
                    id: progress
                    anchors.left: title.right
                    anchors.leftMargin: 8
                    anchors.right: chevron.left
                    anchors.rightMargin: 8
                    anchors.verticalCenter: parent.verticalCenter
                    text: root.progressText
                    color: Theme.color.textTertiary
                    font.family: Theme.font.uiFamily
                    font.pixelSize: Theme.font.caption
                    elide: Text.ElideRight
                }

                LineIcon {
                    id: chevron
                    anchors.right: parent.right
                    anchors.verticalCenter: parent.verticalCenter
                    name: root.expanded ? "chevron-down" : "chevron-right"
                    size: 12
                    color: Theme.color.textTertiary
                }

                MouseArea {
                    anchors.fill: parent
                    cursorShape: Qt.PointingHandCursor
                    onClicked: root.expanded = !root.expanded
                }
            }

            Column {
                id: listColumn
                width: contentColumn.width
                visible: root.expanded
                spacing: 8

                Repeater {
                    model: root.items

                    delegate: Item {
                        required property var modelData
                        width: listColumn.width
                        height: 20

                        BusySpinner {
                            anchors.left: parent.left
                            anchors.verticalCenter: parent.verticalCenter
                            width: 14
                            height: 14
                            lineWidth: 2
                            visible: modelData.status === "in_progress"
                            running: visible
                        }

                        Text {
                            id: completedGlyph
                            anchors.left: parent.left
                            anchors.verticalCenter: parent.verticalCenter
                            width: 16
                            horizontalAlignment: Text.AlignHCenter
                            visible: modelData.status === "completed"
                            text: "✓"
                            color: Theme.color.accent
                            font.pixelSize: 12
                        }

                        Text {
                            id: pendingGlyph
                            anchors.left: parent.left
                            anchors.verticalCenter: parent.verticalCenter
                            width: 16
                            horizontalAlignment: Text.AlignHCenter
                            visible: modelData.status !== "completed" && modelData.status !== "in_progress"
                            text: "○"
                            color: Theme.color.textCaption
                            font.pixelSize: 12
                        }

                        Text {
                            anchors.left: parent.left
                            anchors.leftMargin: 26
                            anchors.right: parent.right
                            anchors.verticalCenter: parent.verticalCenter
                            text: modelData.content || ""
                            color: Theme.color.textSecondary
                            font.family: Theme.font.uiFamily
                            font.pixelSize: Theme.font.caption
                            elide: Text.ElideRight
                        }
                    }
                }
            }
        }
    }
}
