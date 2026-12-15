// 模型 / 思考档位 chip + 弹层（按原版 ui/ModelSelector.cpp + chat.qss 复刻，整块比正文弱一档）：
// chip 24px 高、透明底；悬停 chipHoverBg、按下 activeBg；文字 = 模型名 + 档位名 + ▾/▴。
// 提供方多于一个时插分组标签；档位用兜底时插一行 model_think_generic_note 说明。

import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Effects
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

    // 弹层内文字的列线：MenuRow 左内边距是 8，分组标签与区块标题也按 8 缩进
    // （相对 Popup 内容区，绝对位置再叠加 Popup padding 6）。
    readonly property int textInset: 8

    signal selectModelRequested(string provider, string model)
    signal selectLevelRequested(string levelId)

    visible: Hub.hasModels && !Hub.settings.ulincoreMode
    width: visible ? Math.min(parent.width, chipRow.implicitWidth + 2 * Theme.spacing.labelGap) : 0   // 宽 = 内容宽 + 左右各 labelGap(8)
    height: Theme.size.selectorChipHeight

    Rectangle {
        id: chip
        anchors.fill: parent
        radius: Theme.radius.chip

        // 展开时 chip 自身也铺 8% 淡灰底（与 MenuRow 选中底同档）：弹层从它身上"长"出来，两者要有呼应。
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
                text: Hub.currentModelName.length > 0
                    ? Hub.currentModelName
                    : qsTrId("model_none_published")

                // 展开时文字加深到 textPrimary：淡灰底上保持 textSecondary 会和未展开时没区别，加深而不上色。
                color: menu.visible ? Theme.color.textPrimary : Theme.color.textSecondary
                font.family: Theme.font.uiFamily
                font.pixelSize: Theme.font.caption
                font.weight: Theme.font.weightMedium
            }

            Text {
                id: levelLabel
                anchors.verticalCenter: parent.verticalCenter
                visible: Hub.currentLevelName.length > 0
                text: Hub.currentLevelName
                color: Theme.color.textTertiary
                font.family: Theme.font.uiFamily
                font.pixelSize: Theme.font.caption
            }

            // ▾ / ▴ 用字体符号时宽高、粗细、基线随字体变，两态高度也不对等；改成等边三角（Canvas），
            // 展开时整体旋转 180°，两态严格镜像。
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

        // 仅保留近层阴影，与 ULin Core 选择器一致。
        background: Item {
            Rectangle {
                id: menuFace
                anchors.fill: parent
                radius: 12                   // kMenuRadius
                color: Theme.color.menuBg
                border.width: 1
                border.color: Theme.color.menuBorder
                visible: false
            }

            MultiEffect {   // 近层：小模糊、小偏移，压住边缘
                anchors.fill: menuFace
                source: menuFace
                shadowEnabled: true
                shadowColor: Theme.color.shadowFloat
                shadowBlur: Math.min(1.0, Theme.shadow.floatBlur / 64)   // 归一化到 0..1（64px 为满值）
                shadowVerticalOffset: 2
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
                    text: qsTrId("model_label")
                    color: Theme.color.textTertiary
                    font.family: Theme.font.uiFamily
                    font.pixelSize: Theme.font.small
                    font.weight: Theme.font.weightMedium
                    leftPadding: root.textInset
                    topPadding: 1
                    bottomPadding: 3
                }

                Text {
                    visible: Hub.modelGroups.length === 0
                    text: qsTrId("model_none_published")
                    color: Theme.color.textTertiary
                    font.family: Theme.font.uiFamily
                    font.pixelSize: Theme.font.caption
                }

                Repeater {
                    model: Hub.modelGroups

                    delegate: Column {
                        id: groupHost

                        required property var modelData
                        required property int index

                        width: menuColumn.width
                        spacing: 2

                        Text {   // 分组标签：仅多于一个提供方时插（原版 groups.size()>1）
                            width: parent.width
                            visible: Hub.modelGroups.length > 1
                            text: groupHost.modelData.name
                            color: Theme.color.textTertiary
                            font.family: Theme.font.uiFamily
                            font.pixelSize: Theme.font.small
                            font.weight: Theme.font.weightBold
                            font.letterSpacing: 0.15      // 全大写英文靠字距看起来才"是一组"，而不是一个词
                            leftPadding: root.textInset

                            // 组间留白：不留会让组标题紧贴上一组末行（被读成副标题）或上方区块标题。
                            topPadding: groupHost.index === 0 ? 4 : 8
                            bottomPadding: 0
                            elide: Text.ElideRight
                        }

                        Repeater {
                            model: groupHost.modelData.models

                            delegate: MenuRow {
                                compact: true
                                required property var modelData
                                width: groupHost.width
                                title: modelData.name
                                subtitle: modelData.description
                                checked: modelData.selected
                                onChosen: {
                                    menu.close()
                                    root.selectModelRequested(groupHost.modelData.id, modelData.id)
                                }
                            }
                        }
                    }
                }

                Item {   // 模型区 / 档位区之间的分隔线：两类选项性质不同，只靠字号区分不够
                    width: menuColumn.width
                    height: 9

                    Rectangle {
                        x: root.textInset
                        y: 4
                        width: parent.width - 2 * root.textInset
                        height: 1
                        color: Theme.color.menuBorder
                    }
                }

                Text {
                    text: qsTrId("model_think_depth")
                    color: Theme.color.textTertiary
                    font.family: Theme.font.uiFamily
                    font.pixelSize: Theme.font.small
                    font.weight: Theme.font.weightMedium
                    leftPadding: root.textInset
                    bottomPadding: 3
                }

                Text {   // 档位来自客户端兜底时先说明一句（原版 modelSelectorOptionHint）
                    width: parent.width
                    visible: Hub.useGenericLevels
                    text: qsTrId("model_think_generic_note")
                    wrapMode: Text.WordWrap
                    color: Theme.color.textTertiary
                    font.family: Theme.font.uiFamily
                    font.pixelSize: Theme.font.caption
                    leftPadding: root.textInset
                }

                Repeater {
                    model: Hub.reasoningLevels

                    delegate: MenuRow {
                        compact: true
                        required property var modelData
                        width: menuColumn.width
                        title: modelData.name
                        muted: true
                        checked: modelData.selected
                        onChosen: {
                            menu.close()
                            root.selectLevelRequested(modelData.id)
                        }
                    }
                }
            }
        }
    }
}
