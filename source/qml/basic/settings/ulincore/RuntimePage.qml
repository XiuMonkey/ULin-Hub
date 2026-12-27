// ULin Core · 高级：运行参数与 Schema 直觉设置。
import QtQuick
import QtQuick.Controls.Basic
import QtQml
import ULinHub 1.0
import "../../../widgets"

Item {
    id: page

    readonly property var cfg: Hub.settings.ulincoreBridge   // 自研内核配置桥：字段读写与保存/恢复操作都走它

    Flickable {
        id: scroll
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.top: parent.top
        anchors.bottom: footer.top
        clip: true

        // 给右侧滚动条留出沟槽，避免输入框右边框被压在滚动条下面。
        contentWidth: width - 12
        contentHeight: form.height + 12

        ScrollBar.vertical: AppScrollBar {}

        Column {
            id: form
            width: parent.width
            spacing: 10

            Text {
                width: parent.width
                text: qsTrId("ulincore_runtime_hint")
                wrapMode: Text.WordWrap
                color: Theme.color.textSecondary
                font.family: Theme.font.uiFamily
                font.pixelSize: Theme.font.caption
            }

            Text {
                text: qsTrId("ulincore_system_prompt")
                color: Theme.color.textSecondary
                font.family: Theme.font.uiFamily
                font.pixelSize: Theme.font.caption
            }

            Rectangle {
                width: parent.width
                height: 76
                radius: Theme.radius.control
                color: Theme.color.panelBg
                border.width: 1
                border.color: promptArea.activeFocus ? Theme.color.textSecondary : Theme.color.inputBorder

                TextArea {
                    id: promptArea
                    anchors.fill: parent
                    anchors.margins: 8
                    padding: 0
                    background: null
                    wrapMode: TextArea.Wrap
                    selectByMouse: true
                    color: Theme.color.textPrimary
                    selectionColor: Theme.color.selectionBg
                    font.family: Theme.font.uiFamily
                    font.pixelSize: Theme.font.body

                    // 只在自己有焦点时回写：否则 Binding 回填与用户输入会互相覆盖
                    onTextChanged: if (activeFocus) page.cfg.systemPrompt = text
                }

                // 单向回填：配置变化时覆盖控件文本；用户编辑只经上面的 onTextChanged 写回
                Binding {
                    target: promptArea
                    property: "text"
                    value: page.cfg.systemPrompt
                }
            }

            UlinCoreField {
                label: qsTrId("ulincore_workdir")
                value: page.cfg.workspaceRoot
                placeholder: "launch-root"
                onEdited: (text) => page.cfg.workspaceRoot = text
            }

            // 三个数字参数不铺满整行：固定为较短的输入框，视觉上更像一组参数。
            Row {
                width: parent.width
                spacing: 14

                UlinCoreField {
                    width: Math.min(190, (parent.width - 28) / 3)
                    label: qsTrId("ulincore_tool_threads")
                    value: String(page.cfg.toolThreads)
                    placeholder: "4"
                    onEdited: (text) => {
                        const value = parseInt(text)
                        if (!Number.isNaN(value))
                            page.cfg.toolThreads = value
                    }
                }

                UlinCoreField {
                    width: Math.min(190, (parent.width - 28) / 3)
                    label: qsTrId("ulincore_max_steps")
                    value: page.cfg.maxSteps > 0 ? String(page.cfg.maxSteps) : ""
                    placeholder: "∞"
                    onEdited: (text) => {
                        const value = parseInt(text)
                        page.cfg.maxSteps = Number.isNaN(value) || value < 0 ? 0 : value
                    }
                }

                UlinCoreField {
                    width: Math.min(190, (parent.width - 28) / 3)
                    label: qsTrId("ulincore_max_tool_failures")
                    value: page.cfg.maxToolFailures > 0 ? String(page.cfg.maxToolFailures) : ""
                    placeholder: "∞"
                    onEdited: (text) => {
                        const value = parseInt(text)
                        page.cfg.maxToolFailures = Number.isNaN(value) || value < 0 ? 0 : value
                    }
                }
            }

            UlinCoreCheckBox {
                id: allowWritesBox
                text: qsTrId("ulincore_allow_write")
                onToggled: page.cfg.allowWrites = checked

                Binding {
                    target: allowWritesBox
                    property: "checked"
                    value: page.cfg.allowWrites
                }
            }

            Rectangle {
                width: parent.width
                height: 1
                color: Theme.color.border
            }

            Text {
                text: qsTrId("ulincore_schema_intuition_title")
                color: Theme.color.textPrimary
                font.family: Theme.font.uiFamily
                font.pixelSize: Theme.font.body
            }

            Column {
                width: parent.width
                spacing: 4

                Row {
                    width: parent.width
                    spacing: 8

                    Text {
                        text: qsTrId("ulincore_familiarity_strength")
                        color: Theme.color.textSecondary
                        font.family: Theme.font.uiFamily
                        font.pixelSize: Theme.font.caption
                    }

                    Text {
                        text: Number(page.cfg.familiarityStrength).toFixed(2)
                        color: Theme.color.textPrimary
                        font.family: Theme.font.uiFamily
                        font.pixelSize: Theme.font.caption
                    }
                }

                Slider {
                    id: familiaritySlider
                    width: parent.width
                    from: 0
                    to: 1
                    stepSize: 0.01
                    snapMode: Slider.SnapAlways
                    onMoved: page.cfg.familiarityStrength = value

                    Binding {
                        target: familiaritySlider
                        property: "value"
                        value: page.cfg.familiarityStrength
                    }
                }

                Text {
                    width: parent.width
                    text: qsTrId("ulincore_familiarity_strength_hint")
                    wrapMode: Text.WordWrap
                    color: Theme.color.textSecondary
                    font.family: Theme.font.uiFamily
                    font.pixelSize: Theme.font.caption
                }
            }

            UlinCoreCheckBox {
                id: reorderIntentsBox
                text: qsTrId("ulincore_intent_reordering")
                onToggled: page.cfg.intentReordering = checked

                Binding {
                    target: reorderIntentsBox
                    property: "checked"
                    value: page.cfg.intentReordering
                }
            }
        }
    }

    // 操作栏固定在底部：内容再长，保存/恢复默认也不会被滚动出去。
    Item {
        id: footer
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.bottom: parent.bottom
        height: 40

        Rectangle {
            anchors.top: parent.top
            anchors.left: parent.left
            anchors.right: parent.right
            height: 1
            color: Theme.color.border
        }

        Row {
            id: footerButtons
            anchors.left: parent.left
            anchors.verticalCenter: parent.verticalCenter
            spacing: 8

            IconButton {
                label: qsTrId("common_save")
                onClicked: page.cfg.save()
            }

            IconButton {
                label: qsTrId("ulincore_restore")
                onClicked: page.cfg.resetToDefaults()
            }
        }

        Text {
            anchors.left: footerButtons.right
            anchors.right: parent.right
            anchors.leftMargin: 12
            anchors.verticalCenter: parent.verticalCenter
            text: page.cfg.status
            elide: Text.ElideRight
            color: Theme.color.textSecondary
            font.family: Theme.font.uiFamily
            font.pixelSize: Theme.font.caption
        }
    }
}
