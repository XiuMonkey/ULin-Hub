// 设置 · Agent预设（按原版 Settings.cpp 的 agentPanel 复刻）：
// 标签 settings_default_agent_preset + 预设按钮（显示当前默认名）+ 下拉列表 + 说明 settings_agent_preset_hint。

import QtQuick
import QtQuick.Controls.Basic
import ULinHub 1.0
import "../../../widgets"

Item {
    id: page

    property bool popupOpen: false
    property bool masterPopupOpen: false
    property bool assistantPopupOpen: false

    // 辅助内核（Assistant Core）：可以放 0 个、1 个或多个已注册内核。
    // 目前只做 UI 入口 —— 元素是 { id, name }，不落盘、不参与会话调度，功能后续接入。
    property var assistantCores: []

    function hasAssistantCore(id) {
        for (var i = 0; i < assistantCores.length; ++i) {
            if (assistantCores[i].id === id)
                return true
        }
        return false
    }

    function addAssistantCore(backend) {
        if (!backend || !backend.id || hasAssistantCore(backend.id))
            return
        var next = assistantCores.slice()
        next.push({ id: backend.id, name: backend.name })
        assistantCores = next
    }

    function removeAssistantCore(id) {
        var next = []
        for (var i = 0; i < assistantCores.length; ++i) {
            if (assistantCores[i].id !== id)
                next.push(assistantCores[i])
        }
        assistantCores = next
    }

    // 已注册、但还没放进容器的内核：下拉只列这些，同一个内核不重复添加。
    readonly property var availableAssistantCores: {
        var out = []
        var backends = Hub.settings.masterBackends || []
        for (var i = 0; i < backends.length; ++i) {
            var row = backends[i]
            if (!hasAssistantCore(row.id))
                out.push(row)
        }
        return out
    }

    // 内容比卡片高时（这一页本来就高），弹层展开要把「触发器 + 列表」整块滚进视口；
    // 否则点开的下拉被视口下沿裁掉，看着像点了没反应。
    // 展开那一瞬 contentHeight 还没长起来，直接算会把上界读成 0，所以先记下宿主，
    // 等 Flickable 的 contentHeight 变完再滚（下面 onContentHeightChanged）。
    property var pendingReveal: null

    function revealHost(host) {
        if (!host)
            return
        var bottom = host.y + host.implicitHeight
        var maxY = Math.max(0, scroll.contentHeight - scroll.height)
        if (bottom > scroll.contentY + scroll.height)
            scroll.contentY = Math.min(maxY, bottom - scroll.height)
        else if (host.y < scroll.contentY)
            scroll.contentY = Math.max(0, host.y)
    }

    function requestReveal(host) {
        // 标记留到弹层收起：列表是逐个 delegate 量高的，contentHeight 会分几步长，
        // 中间任何一次高度变化都要再对齐一次，否则最后几行会被视口下沿切掉。
        pendingReveal = host
        Qt.callLater(function () {
            if (page.pendingReveal === host)
                page.revealHost(host)
        })
    }

    onMasterPopupOpenChanged: {
        if (masterPopupOpen)
            page.requestReveal(masterHost)
        else if (pendingReveal === masterHost)
            pendingReveal = null
    }

    onAssistantPopupOpenChanged: {
        if (assistantPopupOpen)
            page.requestReveal(assistantHost)
        else if (pendingReveal === assistantHost)
            pendingReveal = null
    }

    onPopupOpenChanged: {
        if (popupOpen)
            page.requestReveal(presetHost)
        else if (pendingReveal === presetHost)
            pendingReveal = null
    }

    Flickable {
        id: scroll
        anchors.fill: parent
        clip: true   // 内容比卡片高时必须裁在视口里，否则会画到卡片外面去

        // 给右侧滚动条留出沟槽，避免控件右边框被压在滚动条下面（同「运行时」页）。
        contentWidth: width - 12
        contentHeight: form.height + 12

        onContentHeightChanged: {
            if (page.pendingReveal)
                page.revealHost(page.pendingReveal)
        }

        ScrollBar.vertical: AppScrollBar {}

        Column {
            id: form
            width: parent.width
            spacing: 6

            // 页面标题：四页统一到 14 + 半粗，让"设置 / 各页标题 / 字段标签 / 说明"成为四级。
            Text {
                text: qsTrId("settings_agent_preset_tab")
                color: Theme.color.textPrimary
                font.family: Theme.font.uiFamily
                font.pixelSize: Theme.font.title
                font.weight: Theme.font.weightBold
                bottomPadding: 2
            }

            // Master 段：按钮显示当前主内核，下拉列表切换。
            Text {
                text: "Master"
                color: Theme.color.textSecondary
                font.family: Theme.font.uiFamily
                font.pixelSize: Theme.font.caption
            }

            Text {
                text: qsTrId("preset_primary")
                color: Theme.color.textSecondary
                font.family: Theme.font.uiFamily
                font.pixelSize: Theme.font.caption
            }

            Item {
                id: masterHost
                width: Math.max(280, parent.width)
                implicitHeight: page.masterPopupOpen ? 34 + masterPopup.implicitHeight + 4 : 34
                z: 150

                Rectangle {
                    id: masterButton
                    width: parent.width
                    height: 34
                    radius: Theme.radius.control
                    color: masterMouse.containsMouse ? Theme.color.hoverBg : Theme.color.pageBg || Theme.color.panelBg
                    border.width: 1
                    border.color: Theme.color.inputBorder

                    Text {
                        anchors.left: parent.left
                        anchors.right: masterArrow.left
                        anchors.leftMargin: Theme.spacing.fieldPadX
                        anchors.verticalCenter: parent.verticalCenter
                        text: Hub.settings.masterBackendName
                        elide: Text.ElideRight
                        color: Theme.color.textPrimary
                        font.family: Theme.font.uiFamily
                        font.pixelSize: Theme.font.body
                    }

                    Text {
                        id: masterArrow
                        anchors.right: parent.right
                        anchors.rightMargin: Theme.spacing.fieldPadX
                        anchors.verticalCenter: parent.verticalCenter
                        text: "▾"
                        color: Theme.color.textCaption
                        font.pixelSize: Theme.font.caption
                    }

                    MouseArea {
                        id: masterMouse
                        anchors.fill: parent
                        hoverEnabled: true
                        cursorShape: Qt.PointingHandCursor
                        onClicked: page.masterPopupOpen = !page.masterPopupOpen
                    }
                }

                Rectangle {
                    id: masterPopup
                    anchors.left: parent.left
                    anchors.right: parent.right
                    anchors.top: masterButton.bottom
                    anchors.topMargin: 4
                    visible: page.masterPopupOpen
                    implicitHeight: Math.min(220, masterList.implicitHeight + 12)
                    radius: Theme.radius.control
                    color: Theme.color.menuBg
                    border.width: 1
                    border.color: Theme.color.menuBorder
                    clip: true
                    z: 160

                    ListView {
                        id: masterList
                        anchors.fill: parent
                        anchors.margins: 6
                        model: Hub.settings.masterBackends
                        implicitHeight: contentHeight
                        spacing: 0
                        clip: true

                        delegate: Rectangle {
                            required property var modelData
                            width: masterList.width
                            height: 38
                            radius: Theme.radius.small
                            color: masterItemMouse.containsMouse ? Theme.color.activeBg : "transparent"

                            Text {
                                anchors.left: parent.left
                                anchors.right: parent.right
                                anchors.leftMargin: Theme.spacing.labelGap
                                anchors.verticalCenter: parent.verticalCenter
                                text: modelData.name
                                elide: Text.ElideRight
                                color: Theme.color.textPrimary
                                font.family: Theme.font.uiFamily
                                font.pixelSize: Theme.font.body
                            }

                            MouseArea {
                                id: masterItemMouse
                                anchors.fill: parent
                                hoverEnabled: true
                                cursorShape: Qt.PointingHandCursor
                                onClicked: {
                                    page.masterPopupOpen = false
                                    Hub.beginMasterSwitch(modelData.id)
                                }
                            }
                        }
                    }
                }
            }

            Text {
                width: parent.width
                text: qsTrId("preset_primary_hint")
                wrapMode: Text.WordWrap
                color: Theme.color.textSecondary
                font.family: Theme.font.uiFamily
                font.pixelSize: Theme.font.caption
            }

            // Assistant 段：辅助内核容器。段标题/标签/按钮与上面 Master 段同档，
            // 容器是一块带描边的面板，里面按 Flow 排 chip，空容器给一行占位。
            Text {
                text: "Assistant"
                color: Theme.color.textSecondary
                font.family: Theme.font.uiFamily
                font.pixelSize: Theme.font.caption
            }

            Text {
                text: qsTrId("preset_aux")
                color: Theme.color.textSecondary
                font.family: Theme.font.uiFamily
                font.pixelSize: Theme.font.caption
            }

            // 与上面 34px 的下拉按钮同高起步：空容器也不至于塌成一条窄缝。
            Rectangle {
                id: assistantFrame
                width: Math.max(280, parent.width)
                height: Math.max(34, assistantContent.implicitHeight + 2 * Theme.spacing.labelGap)
                radius: Theme.radius.control
                color: Theme.color.panelBg
                border.width: 1
                border.color: Theme.color.inputBorder

                Column {
                    id: assistantContent
                    anchors.left: parent.left
                    anchors.right: parent.right
                    anchors.verticalCenter: parent.verticalCenter
                    anchors.leftMargin: Theme.spacing.labelGap
                    anchors.rightMargin: Theme.spacing.labelGap
                    spacing: 6

                    // Column 按位置器规则跳过 visible=false 的子项：两种状态互斥，不需要再手动把高度归零。
                    // （给 Text 绑 height: implicitHeight 会触发 QQuickText 的 height 绑定环。）
                    Text {
                        width: parent.width
                        visible: page.assistantCores.length === 0
                        text: qsTrId("preset_aux_empty")
                        color: Theme.color.textTertiary
                        font.family: Theme.font.uiFamily
                        font.pixelSize: Theme.font.caption
                    }

                    Flow {
                        width: parent.width
                        spacing: 6
                        visible: page.assistantCores.length > 0

                        // chip = 小胶囊：名字 + 右侧「×」移除，颜色全部取 token。
                        Repeater {
                            model: page.assistantCores

                            delegate: Rectangle {
                                required property var modelData
                                width: chipRow.implicitWidth + 18
                                height: 24
                                radius: height / 2
                                color: Theme.color.tagBg

                                Row {
                                    id: chipRow
                                    anchors.centerIn: parent
                                    spacing: 6

                                    Text {
                                        anchors.verticalCenter: parent.verticalCenter
                                        text: modelData.name
                                        color: Theme.color.textPrimary
                                        font.family: Theme.font.uiFamily
                                        font.pixelSize: Theme.font.caption
                                    }

                                    Item {
                                        width: 14
                                        height: 14
                                        anchors.verticalCenter: parent.verticalCenter

                                        Text {
                                            anchors.centerIn: parent
                                            text: "×"
                                            color: chipRemoveMouse.containsMouse
                                                ? Theme.color.textPrimary : Theme.color.textCaption
                                            font.pixelSize: Theme.font.caption
                                        }

                                        MouseArea {
                                            id: chipRemoveMouse
                                            anchors.fill: parent
                                            hoverEnabled: true
                                            cursorShape: Qt.PointingHandCursor
                                            onClicked: page.removeAssistantCore(modelData.id)
                                        }
                                    }
                                }
                            }
                        }
                    }
                }
            }

            // 添加入口：与 Master 下拉同款 34px 触发器 + 同款弹层，只是列表内容换成"还没加进来的内核"。
            Item {
                id: assistantHost
                width: Math.max(280, parent.width)
                implicitHeight: page.assistantPopupOpen ? 34 + assistantPopup.implicitHeight + 4 : 34
                z: 140

                Rectangle {
                    id: assistantAddButton
                    width: parent.width
                    height: 34
                    radius: Theme.radius.control
                    color: assistantAddMouse.containsMouse ? Theme.color.hoverBg : Theme.color.panelBg
                    border.width: 1
                    border.color: Theme.color.inputBorder

                    // 全部加完时按钮自己说清楚，不要只留一颗灰按钮让人猜。
                    Text {
                        anchors.left: parent.left
                        anchors.leftMargin: Theme.spacing.fieldPadX
                        anchors.verticalCenter: parent.verticalCenter
                        text: page.availableAssistantCores.length > 0
                            ? "+ 添加辅助内核" : "所有已注册内核都已添加"
                        color: page.availableAssistantCores.length > 0
                            ? Theme.color.textPrimary : Theme.color.textCaption
                        font.family: Theme.font.uiFamily
                        font.pixelSize: Theme.font.body
                    }

                    Text {
                        anchors.right: parent.right
                        anchors.rightMargin: Theme.spacing.fieldPadX
                        anchors.verticalCenter: parent.verticalCenter
                        text: "▾"
                        color: Theme.color.textCaption
                        font.pixelSize: Theme.font.caption
                    }

                    MouseArea {
                        id: assistantAddMouse
                        anchors.fill: parent
                        hoverEnabled: true
                        cursorShape: Qt.PointingHandCursor
                        enabled: page.availableAssistantCores.length > 0
                        onClicked: page.assistantPopupOpen = !page.assistantPopupOpen
                    }
                }

                // 空列表时也要有一块像样的面：底限 34，避免只剩一条 12px 的缝。
                Rectangle {
                    id: assistantPopup
                    anchors.left: parent.left
                    anchors.right: parent.right
                    anchors.top: assistantAddButton.bottom
                    anchors.topMargin: 4
                    visible: page.assistantPopupOpen
                    implicitHeight: Math.min(220, Math.max(34, assistantList.implicitHeight + 12))
                    radius: Theme.radius.control
                    color: Theme.color.menuBg
                    border.width: 1
                    border.color: Theme.color.menuBorder
                    clip: true
                    z: 150

                    Text {
                        anchors.centerIn: parent
                        visible: page.availableAssistantCores.length === 0
                        text: qsTrId("preset_no_available")
                        color: Theme.color.textCaption
                        font.family: Theme.font.uiFamily
                        font.pixelSize: Theme.font.caption
                    }

                    ListView {
                        id: assistantList
                        anchors.fill: parent
                        anchors.margins: 6
                        model: page.availableAssistantCores
                        implicitHeight: contentHeight
                        spacing: 0
                        clip: true

                        delegate: Rectangle {
                            required property var modelData
                            width: assistantList.width
                            height: 44
                            radius: Theme.radius.small
                            color: assistantItemMouse.containsMouse ? Theme.color.activeBg : "transparent"

                            Column {
                                anchors.left: parent.left
                                anchors.right: parent.right
                                anchors.leftMargin: Theme.spacing.labelGap
                                anchors.verticalCenter: parent.verticalCenter
                                spacing: 1

                                Text {
                                    width: parent.width
                                    text: modelData.name
                                    elide: Text.ElideRight
                                    color: Theme.color.textPrimary
                                    font.family: Theme.font.uiFamily
                                    font.pixelSize: Theme.font.body
                                }

                                Text {
                                    width: parent.width
                                    visible: text.length > 0
                                    text: modelData.description || ""
                                    elide: Text.ElideRight
                                    color: Theme.color.textTertiary
                                    font.family: Theme.font.uiFamily
                                    font.pixelSize: Theme.font.caption
                                }
                            }

                            MouseArea {
                                id: assistantItemMouse
                                anchors.fill: parent
                                hoverEnabled: true
                                cursorShape: Qt.PointingHandCursor
                                onClicked: {
                                    page.assistantPopupOpen = false
                                    page.addAssistantCore(modelData)
                                }
                            }
                        }
                    }
                }
            }

            Text {
                width: parent.width
                text: qsTrId("preset_aux_hint")
                wrapMode: Text.WordWrap
                color: Theme.color.textSecondary
                font.family: Theme.font.uiFamily
                font.pixelSize: Theme.font.caption
            }

            Text {
                text: qsTrId("settings_default_agent_preset")
                color: Theme.color.textSecondary
                font.family: Theme.font.uiFamily
                font.pixelSize: Theme.font.caption   // caption(12) + 次级色：标签比输入框内容低一级
            }

            Item {
                id: presetHost
                width: Math.max(280, parent.width)

                // 弹层完全落在父 Item 的几何范围内，避免“视觉上展开、命中测试只到 34px”，
                // 下面几项看着能点但鼠标事件进不来。
                implicitHeight: page.popupOpen ? 34 + popup.implicitHeight + 4 : 34
                z: 100

                Rectangle {
                    id: presetButton
                    width: parent.width
                    height: 34
                    radius: Theme.radius.control
                    color: presetMouse.containsMouse ? Theme.color.hoverBg : Theme.color.pageBg || Theme.color.panelBg

                    // 下拉触发按钮属于交互控件：描边走 inputBorder（官方 --dsw-alias-border-l2，10% 黑），
                    // 与语言下拉同档；卡片/面板那类被动面才用 4% 的 border。
                    border.width: 1
                    border.color: Theme.color.inputBorder

                    Text {
                        anchors.left: parent.left
                        anchors.right: arrow.left
                        anchors.leftMargin: Theme.spacing.fieldPadX
                        anchors.verticalCenter: parent.verticalCenter
                        text: Hub.settings.defaultPresetName.length > 0
                            ? Hub.settings.defaultPresetName
                            : qsTrId("common_loading")
                        elide: Text.ElideRight
                        color: Theme.color.textPrimary
                        font.family: Theme.font.uiFamily
                        font.pixelSize: Theme.font.body
                    }

                    Text {
                        id: arrow
                        anchors.right: parent.right
                        anchors.rightMargin: Theme.spacing.fieldPadX
                        anchors.verticalCenter: parent.verticalCenter
                        text: "▾"
                        color: Theme.color.textCaption
                        font.pixelSize: Theme.font.caption
                    }

                    MouseArea {
                        id: presetMouse
                        anchors.fill: parent
                        hoverEnabled: true
                        cursorShape: Qt.PointingHandCursor
                        onClicked: page.popupOpen = !page.popupOpen
                    }
                }

                Rectangle {   // 下拉列表（原版是 QFrame + QListWidget，作为弹窗子控件避免直角背景）
                    id: popup
                    anchors.left: parent.left
                    anchors.right: parent.right
                    anchors.top: presetButton.bottom
                    anchors.topMargin: 4
                    visible: page.popupOpen
                    implicitHeight: Math.min(320, list.implicitHeight + 12)
                    radius: Theme.radius.control
                    color: Theme.color.menuBg
                    border.width: 1
                    border.color: Theme.color.menuBorder
                    clip: true
                    z: 100

                    ListView {
                        id: list
                        anchors.fill: parent
                        anchors.margins: 6
                        model: Hub.settings.agentPresets
                        implicitHeight: contentHeight
                        spacing: 0
                        clip: true

                        delegate: Rectangle {
                            required property var modelData
                            width: list.width
                            height: 38
                            radius: Theme.radius.small
                            color: itemMouse.containsMouse ? Theme.color.activeBg : "transparent"

                            Text {
                                anchors.left: parent.left
                                anchors.right: parent.right
                                anchors.leftMargin: Theme.spacing.labelGap
                                anchors.verticalCenter: parent.verticalCenter
                                text: modelData.name
                                elide: Text.ElideRight
                                color: Theme.color.textPrimary
                                font.family: Theme.font.uiFamily
                                font.pixelSize: Theme.font.body
                            }

                            MouseArea {
                                id: itemMouse
                                anchors.fill: parent
                                hoverEnabled: true
                                cursorShape: Qt.PointingHandCursor
                                onClicked: {
                                    page.popupOpen = false
                                    Hub.settings.selectDefaultPreset(modelData.id)
                                }
                            }
                        }
                    }
                }
            }

            Text {
                width: parent.width
                text: qsTrId("settings_agent_preset_hint")
                wrapMode: Text.WordWrap
                color: Theme.color.textSecondary
                font.family: Theme.font.uiFamily
                font.pixelSize: Theme.font.caption
            }

            Text {
                width: parent.width
                visible: Hub.settings.presetFeedback.length > 0
                text: Hub.settings.presetFeedback
                wrapMode: Text.WordWrap
                color: Theme.color.textSecondary   // 反馈文案走中性灰：设置页不出蓝（与同页说明文字同档）
                font.family: Theme.font.uiFamily
                font.pixelSize: Theme.font.caption
            }
        }
    }
}
