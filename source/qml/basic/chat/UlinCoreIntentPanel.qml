// ULinCore 版 Agent 过滤器：Intent 管理器。
// 壳仍由 Shell.qml 的 PageOverlay 提供；这里只画内容，外观语言沿 ToolsFilterPanel。
import QtQuick
import QtQuick.Controls.Basic
import ULinHub 1.0
import "../../widgets"
import "../../skin/settings"

Item {
    id: root

    readonly property var intents: Hub.intentCatalog
    readonly property bool busy: Hub.intentCatalogBusy
    readonly property int visibleCount: {
        var n = 0
        for (var i = 0; i < root.intents.length; ++i) {
            if (!root.intents[i].hidden)
                n++
        }
        return n
    }

    signal closeRequested()

    anchors.fill: parent
    focus: true
    implicitWidth: 560
    implicitHeight: 620

    // PageOverlay 在展开/收回时会绑定这个属性，面板内动画据此暂停。
    property bool overlayAnimating: false

    Keys.onEscapePressed: root.closeRequested()

    Item {
        anchors.fill: parent

        // 页头：标题 + 刷新 + 关闭
        Item {
            id: header
            anchors.left: parent.left
            anchors.right: parent.right
            anchors.top: parent.top
            anchors.margins: Theme.spacing.cardPadding
            height: 28

            Text {
                anchors.left: parent.left
                anchors.verticalCenter: parent.verticalCenter
                text: qsTrId("intent_manager")
                color: Theme.color.textPrimary
                font.family: Theme.font.uiFamily
                font.pixelSize: Theme.font.title
                font.weight: Theme.font.weightMedium
            }

            Row {
                anchors.right: parent.right
                anchors.verticalCenter: parent.verticalCenter
                spacing: Theme.spacing.buttonGap

                ActionButton {
                    width: 72
                    height: 26
                    text: qsTrId("common_refresh")
                    enabled: !root.busy
                    onClicked: Hub.refreshIntentCatalog()
                }

                IconButton {
                    boxSize: 26
                    glyph: "✕"
                    tooltip: qsTrId("common_close")
                    onClicked: root.closeRequested()
                }
            }
        }

        Text {
            id: hint
            anchors.left: parent.left
            anchors.right: parent.right
            anchors.top: header.bottom
            anchors.leftMargin: Theme.spacing.cardPadding
            anchors.rightMargin: Theme.spacing.cardPadding
            anchors.topMargin: Theme.spacing.labelGap
            text: qsTrId("intent_visibility_hint")
            color: Theme.color.textSecondary
            font.family: Theme.font.uiFamily
            font.pixelSize: Theme.font.caption
            wrapMode: Text.WordWrap
        }

        ListView {
            id: list
            anchors.left: parent.left
            anchors.right: parent.right
            anchors.top: hint.bottom
            anchors.bottom: footer.top
            anchors.margins: Theme.spacing.cardPadding
            anchors.topMargin: Theme.spacing.sectionGap
            clip: true
            model: root.intents
            ScrollBar.vertical: AppScrollBar { }
            boundsBehavior: Flickable.StopAtBounds

            delegate: Item {
                id: row
                required property var modelData
                required property int index

                width: list.width
                height: 62

                Rectangle {
                    anchors.fill: parent
                    radius: Theme.radius.small
                    color: rowMouse.containsMouse ? Theme.color.hoverBg : "transparent"
                }

                Column {
                    anchors.left: parent.left
                    anchors.right: toggle.left
                    anchors.leftMargin: 10
                    anchors.rightMargin: 10
                    anchors.verticalCenter: parent.verticalCenter
                    spacing: 2

                    Row {
                        spacing: 8
                        Text {
                            text: row.modelData.name
                            color: row.modelData.hidden ? Theme.color.textTertiary : Theme.color.textPrimary
                            font.family: Theme.font.uiFamily
                            font.pixelSize: Theme.font.body
                            font.weight: Theme.font.weightMedium
                            elide: Text.ElideRight
                            width: Math.min(implicitWidth, 280)
                        }
                        Rectangle {
                            anchors.verticalCenter: parent.verticalCenter
                            width: kindLabel.implicitWidth + 10
                            height: 18
                            radius: 5
                            color: Theme.color.panelBg
                            border.width: 1
                            border.color: Theme.color.border
                            Text {
                                id: kindLabel
                                anchors.centerIn: parent
                                text: row.modelData.kind || "prompt"
                                color: Theme.color.textCaption
                                font.family: Theme.font.uiFamily
                                font.pixelSize: Theme.font.small
                            }
                        }
                    }

                    Text {
                        width: parent.width
                        text: row.modelData.description
                        color: Theme.color.textTertiary
                        font.family: Theme.font.uiFamily
                        font.pixelSize: Theme.font.caption
                        elide: Text.ElideRight
                    }

                    Text {
                        width: parent.width
                        visible: row.modelData.executor && row.modelData.executor.length > 0
                        text: row.modelData.executor
                        color: Theme.color.textCaption
                        font.family: Theme.font.uiFamily
                        font.pixelSize: Theme.font.small
                        elide: Text.ElideRight
                    }
                }

                UlinCoreCheckBox {
                    id: toggle
                    anchors.right: parent.right
                    anchors.rightMargin: 10
                    anchors.verticalCenter: parent.verticalCenter
                    enabled: !root.busy
                    text: ""

                    // 只响应真实点击：程序化回填 checked 也会触发 toggled，
                    // 用 toggled 会把界面刷新变成互相触发的写回循环。
                    checked: !row.modelData.hidden
                    onClicked: Hub.setIntentVisible(row.modelData.name, row.modelData.hidden)
                }

            }

            Text {
                anchors.centerIn: parent
                visible: list.count === 0 && !root.busy
                text: qsTrId("intent_empty")
                color: Theme.color.textTertiary
                font.family: Theme.font.uiFamily
                font.pixelSize: Theme.font.body
            }
        }

        Item {
            id: footer
            anchors.left: parent.left
            anchors.right: parent.right
            anchors.bottom: parent.bottom
            anchors.margins: Theme.spacing.cardPadding
            height: 22

            Text {
                anchors.left: parent.left
                anchors.verticalCenter: parent.verticalCenter
                text: qsTrId("intent_visible_fmt").arg(root.visibleCount).arg(root.intents.length)
                color: Theme.color.textTertiary
                font.family: Theme.font.uiFamily
                font.pixelSize: Theme.font.caption
            }
        }
    }

    Connections {
        target: Hub
        function onCurrentSessionChanged() {
            if (root.visible)
                Hub.refreshIntentCatalog()
        }
    }
}