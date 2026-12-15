// Composer 的 ULin Core 模型 chip：显示当前 provider/model，点开选模型。
// 和右侧 ModelSelectorChip 同一套 chip / 弹层视觉（24px、透明底、悬停 chipHoverBg）。
import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Effects
import QtQml
import ULinHub 1.0
import "../../widgets"
import "../../skin/chat"

Item {
    id: root
    // 与输入框上缘对齐，随多行输入、工具和附件一起移动。
    property Item popupAnchor: null
    readonly property real availableHeight: Window.window
        ? Math.max(96, Window.window.height - (popupAnchor ? popupAnchor.height : height)
            - Theme.size.titleBarHeight - 2 * Theme.spacing.contentSideInset - 44)
        : 400

    readonly property var cfg: Hub.settings.ulincoreBridge
    readonly property int textInset: 8

    // 设置页写入 API Key 后，模型列表可能从“无可用模型”变成“有模型”。
    // providers 的 changed 通知之外再加一个本地 revision，强制 Repeater 重建；
    // 否则部分会话里的 chip 要等切会话才刷新。
    property int modelRefreshToken: 0
    Connections {
        target: root.cfg
        function onChanged() { root.modelRefreshToken++ }
    }

    visible: Hub.settings.ulincoreMode
    width: visible ? Math.min(parent.width, chipRow.implicitWidth + 2 * Theme.spacing.labelGap) : 0
    height: Theme.size.selectorChipHeight

    Rectangle {
        id: chip
        anchors.fill: parent
        radius: Theme.radius.chip
        color: chipMouse.pressed
            ? Theme.color.activeBg
            : (menu.visible
               ? Qt.rgba(Theme.color.textPrimary.r, Theme.color.textPrimary.g,
                         Theme.color.textPrimary.b, 0.08)
               : (chipMouse.containsMouse ? Theme.color.chipHoverBg : "transparent"))

        Row {
            id: chipRow
            anchors.verticalCenter: parent.verticalCenter
            anchors.left: parent.left
            anchors.leftMargin: Theme.spacing.labelGap
            spacing: 4

            Text {
                id: modelLabel
                width: Math.min(implicitWidth, Math.max(36, root.parent.width
                    - 2 * Theme.spacing.labelGap - chevron.width - 2 * chipRow.spacing
                    - (levelLabel.visible ? levelLabel.implicitWidth : 0)))
                elide: Text.ElideRight
                anchors.verticalCenter: parent.verticalCenter
                text: root.cfg.selectedModel.length > 0 ? root.cfg.selectedModel : "选择模型"
                color: menu.visible ? Theme.color.textPrimary : Theme.color.textSecondary
                font.family: Theme.font.uiFamily
                font.pixelSize: Theme.font.caption
                font.weight: Theme.font.weightMedium
            }

            Text {
                anchors.verticalCenter: parent.verticalCenter
                id: levelLabel
                visible: !root.cfg.selectedProviderHasKey
                text: qsTrId("model_key_missing")
                color: Theme.color.accent
                font.family: Theme.font.uiFamily
                font.pixelSize: Theme.font.caption
            }

            Canvas {
                id: chevron
                width: 9
                height: 6
                anchors.verticalCenter: parent.verticalCenter
                rotation: menu.visible ? 180 : 0

                Behavior on rotation {
                    NumberAnimation { duration: Theme.motion.fast; easing.type: Easing.OutCubic }
                }

                property color ink: menu.visible ? Theme.color.textPrimary : Theme.color.textCaption
                onInkChanged: requestPaint()

                onPaint: {
                    const ctx = getContext("2d")
                    ctx.reset()
                    ctx.clearRect(0, 0, width, height)
                    ctx.fillStyle = ink
                    ctx.beginPath()
                    ctx.moveTo(0.5, 0.8)
                    ctx.lineTo(width - 0.5, 0.8)
                    ctx.lineTo(width / 2, height - 0.4)
                    ctx.closePath()
                    ctx.fill()
                }
            }
        }

        MouseArea {
            id: chipMouse
            anchors.fill: parent
            hoverEnabled: true
            cursorShape: Qt.PointingHandCursor
            onClicked: menu.visible ? menu.close() : menu.open()
        }
    }

    Popup {
        id: menu
        objectName: "mistModelMenu"
        parent: root.popupAnchor || root
        margins: 8
        x: root.popupAnchor ? Math.max(0, Math.min(root.parent.x, root.popupAnchor.width - width)) : 0
        y: -height - 8
        width: Math.min(288, root.popupAnchor ? root.popupAnchor.width : 288)
        padding: 6
        modal: false
        focus: false
        closePolicy: Popup.CloseOnEscape | Popup.CloseOnPressOutside

        // 单层轻阴影 + 1px 描边；模型弹层比通用菜单再轻一档。
        background: Item {
            Rectangle {
                id: menuFace
                anchors.fill: parent
                radius: 12
                color: Theme.color.menuBg
                border.width: 1
                border.color: Theme.color.menuBorder
                visible: false
            }

            MultiEffect {
                anchors.fill: menuFace
                source: menuFace
                shadowEnabled: true
                shadowColor: Theme.color.shadowFloat
                shadowBlur: Math.min(1.0, Theme.shadow.floatBlur / 96)
                shadowVerticalOffset: 1
                shadowHorizontalOffset: 0
                autoPaddingEnabled: true
            }

        }

        contentItem: Flickable {
            id: menuScroll
            implicitHeight: Math.min(contentHeight, 400, root.availableHeight)
            contentHeight: menuColumn.implicitHeight
            clip: true
            boundsBehavior: Flickable.StopAtBounds
            ScrollBar.vertical: AppScrollBar { }

            Column {
                id: menuColumn
                width: menuScroll.width
                spacing: 2

                Text {
                    text: qsTrId("model_ulincore")
                    color: Theme.color.textSecondary
                    font.family: Theme.font.uiFamily
                    font.pixelSize: Theme.font.small
                    font.weight: Theme.font.weightMedium
                    leftPadding: root.textInset
                    topPadding: 1
                    bottomPadding: 3
                }

                Text {
                    width: parent.width
                    visible: !root.cfg.selectedProviderHasKey
                    text: qsTrId("model_key_missing_echo")
                    wrapMode: Text.WordWrap
                    color: Theme.color.accent
                    font.family: Theme.font.uiFamily
                    font.pixelSize: Theme.font.caption
                    leftPadding: root.textInset
                    rightPadding: root.textInset
                    bottomPadding: 3
                }

                Repeater {
                    model: {
                        root.modelRefreshToken
                        return root.cfg.providers
                    }

                    delegate: Column {
                        id: providerGroup
                        required property var modelData
                        required property int index

                        width: menuColumn.width
                        spacing: 2

                        Text {
                            width: parent.width
                            visible: root.cfg.providers.length > 1
                            text: providerGroup.modelData.name
                            color: Theme.color.textTertiary
                            font.family: Theme.font.uiFamily
                            font.pixelSize: Theme.font.small
                            font.weight: Theme.font.weightBold
                            font.letterSpacing: 0.15
                            leftPadding: root.textInset
                            topPadding: providerGroup.index === 0 ? 4 : 8
                            elide: Text.ElideRight
                        }

                        Repeater {
                            model: providerGroup.modelData.models

                            delegate: MenuRow {
                                required property var modelData
                                width: providerGroup.width
                                title: modelData.name
                                subtitle: providerGroup.modelData.name
                                compact: true
                                checked: root.cfg.selectedProvider === providerGroup.modelData.id
                                    && root.cfg.selectedModel === modelData.id
                                onChosen: {
                                    menu.close()
                                    root.cfg.selectModel(providerGroup.modelData.id, modelData.id)
                                }
                            }
                        }
                    }
                }

                Text {
                    width: parent.width
                    visible: root.cfg.providers.length === 0
                    text: qsTrId("model_no_provider")
                    wrapMode: Text.WordWrap
                    color: Theme.color.textTertiary
                    font.family: Theme.font.uiFamily
                    font.pixelSize: Theme.font.caption
                    leftPadding: root.textInset
                    rightPadding: root.textInset
                }
            }
        }
    }
}
