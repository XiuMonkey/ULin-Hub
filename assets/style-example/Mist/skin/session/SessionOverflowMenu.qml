// 会话栏"更多"溢出菜单（会话栏底排 ⋯ 的落点）：危险动作与低频动作不再常驻首屏。
// 三项：新建工作区（Hub.createWorkspace()）、已归档会话（弹出归档列表）、
// 清空会话（danger；不直连 Hub，发 clearSessionsRequested() 走连接表，扩展可接管）。

import QtQuick
import QtQuick.Controls.Basic
import ULinHub 1.0
import "../../widgets"

Popup {
    id: root

    width: Math.min(216, parent ? parent.width - 18 : 216)
    readonly property int rowHeight: 32
    readonly property int textInset: 34
    padding: 5
    closePolicy: Popup.CloseOnEscape | Popup.CloseOnPressOutside

    // 由 SessionFooter 传入：被挤出首屏的扩展入口。每项形如
    // { item, iconSource, label, description }，点击时调用原入口的 clicked 信号。
    property var extensionEntries: []

    signal clearSessionsRequested()
    signal newWorkspaceRequested()
    signal archivedSessionsRequested()

    enter: Transition {
        NumberAnimation { property: "opacity"; from: 0; to: 1; duration: Theme.motion.fast }
    }
    exit: Transition {
        NumberAnimation { property: "opacity"; from: 1; to: 0; duration: Theme.motion.fast }
    }

    function activate(kind) {   // kind 只有 workspace / archived / clear；separator 项 enabled=false，点不到
        if (kind === "workspace")
            root.newWorkspaceRequested()
        else if (kind === "archived")
            root.archivedSessionsRequested()
        else if (kind === "clear")
            root.clearSessionsRequested()
        else
            return
        root.close()
    }

    background: Rectangle {
        radius: Theme.radius.menu
        color: Theme.color.menuBg
        border.width: 1
        border.color: Theme.color.menuBorder
    }

    function invokeExtensionItem(item, depth) {
        if (!item || depth > 4)
            return false
        if (typeof item.clicked === "function") {
            item.clicked()
            return true
        }
        if (typeof item.trigger === "function") {
            item.trigger()
            return true
        }
        if (typeof item.invoke === "function") {
            item.invoke()
            return true
        }
        var kids = item.children
        for (var i = 0; kids && i < kids.length; ++i) {
            if (invokeExtensionItem(kids[i], depth + 1))
                return true
        }
        return false
    }

    function invokeExtension(entry) {
        if (!entry)
            return
        invokeExtensionItem(entry.item, 0)
        root.close()
    }

    // 在小窗口或扩展很多时限制高度，避免顶部入口移出可视范围。
    contentItem: Flickable {
        implicitHeight: Math.min(menuColumn.implicitHeight, Math.max(120, (root.parent ? root.parent.height : 480) - 76))
        contentHeight: menuColumn.implicitHeight
        boundsBehavior: Flickable.StopAtBounds
        clip: true
        ScrollBar.vertical: AppScrollBar {}
        Column {
            id: menuColumn
            width: root.availableWidth
            spacing: 0

            // 扩展溢出入口：说明改为悬停提示；点击复用原入口的 clicked 信号。
            Repeater {
                model: root.extensionEntries
                delegate: Item {
                    id: extItem

                    required property var modelData
                    readonly property bool hasDescription: modelData.description !== undefined
                        && String(modelData.description).length > 0

                    width: menuColumn.width
                    height: root.rowHeight

                    Rectangle {
                        anchors.fill: parent
                        radius: Theme.radius.small
                        color: extMouse.containsMouse ? Theme.color.hoverBg : "transparent"
                    }

                    IconButton {
                        width: 24
                        height: 24
                        anchors.left: parent.left
                        anchors.leftMargin: 5
                        anchors.verticalCenter: parent.verticalCenter
                        boxSize: 24
                        iconSize: 15
                        iconSource: modelData.iconSource && modelData.iconSource.length > 0
                            ? modelData.iconSource
                            : "qrc:/ULinHub/icons/ui/extensions.svg"
                        iconColor: Theme.color.textTertiary
                        hoverBackground: "transparent"
                        pressedBackground: "transparent"
                    }

                    Text {
                        id: extTitle
                        anchors.left: parent.left
                        anchors.leftMargin: root.textInset
                        anchors.right: parent.right
                        anchors.rightMargin: 10
                        anchors.verticalCenter: parent.verticalCenter
                        text: modelData.label || qsTrId("sessionBar_extension_entry")
                        textFormat: Text.PlainText
                        color: Theme.color.textPrimary
                        font.family: Theme.font.uiFamily
                        font.pixelSize: Theme.font.body
                        elide: Text.ElideRight
                    }

                    ToolTip.delay: 550
                    ToolTip.visible: root.opened && extMouse.containsMouse
                        && (extItem.hasDescription || extTitle.truncated)
                    ToolTip.text: (extTitle.truncated ? extTitle.text + (extItem.hasDescription ? "\n" : "") : "")
                        + (extItem.hasDescription ? String(modelData.description) : "")

                    MouseArea {
                        id: extMouse
                        anchors.fill: parent
                        hoverEnabled: true
                        cursorShape: Qt.PointingHandCursor
                        onClicked: root.invokeExtension(extItem.modelData)
                    }
                }
            }

            Rectangle {   // 扩展入口与低频动作之间
                visible: root.extensionEntries.length > 0
                height: 9
                width: parent.width
                color: "transparent"
                Rectangle {
                    anchors.verticalCenter: parent.verticalCenter
                    anchors.left: parent.left
                    anchors.right: parent.right
                    anchors.leftMargin: 8
                    anchors.rightMargin: 8
                    height: 1
                    color: Theme.color.border
                }
            }

            Repeater {
                model: [
                    { kind: "workspace", label: qsTrId("sessionBar_new_workspace"), danger: false, enabled: true },
                    { kind: "archived", label: qsTrId("sessionBar_archived"), danger: false, enabled: true },
                    { kind: "separator", label: "", danger: false, enabled: false },
                    { kind: "clear", label: qsTrId("sessionBar_clear_sessions"), danger: true, enabled: true }
                ]

                delegate: Item {
                    id: menuItem

                    required property var modelData
                    readonly property bool isSeparator: modelData.kind === "separator"

                    width: menuColumn.width
                    height: menuItem.isSeparator ? 9 : root.rowHeight

                    Rectangle {
                        anchors.fill: parent
                        visible: !menuItem.isSeparator
                        radius: Theme.radius.small
                        color: (mouse.containsMouse && menuItem.modelData.enabled)
                            ? (menuItem.modelData.danger ? Theme.color.dangerBg : Theme.color.hoverBg)
                            : "transparent"
                    }

                    Rectangle {   // 危险项与普通项之间的分隔线
                        anchors.verticalCenter: parent.verticalCenter
                        anchors.left: parent.left
                        anchors.right: parent.right
                        anchors.leftMargin: 8
                        anchors.rightMargin: 8
                        height: 1
                        visible: menuItem.isSeparator
                        color: Theme.color.border
                    }

                    Item {
                        visible: !menuItem.isSeparator
                        anchors.left: parent.left
                        anchors.leftMargin: 5
                        anchors.verticalCenter: parent.verticalCenter
                        width: 24
                        height: 24

                        LineIcon {
                            anchors.centerIn: parent
                            visible: menuItem.modelData.kind !== "archived"
                            size: 15
                            name: menuItem.modelData.danger ? "trash" : "plus"
                            color: menuItem.modelData.danger ? Theme.color.dangerText : Theme.color.textTertiary
                        }
                        // 与其余线性图标对齐的归档盒。
                        Rectangle {
                            anchors.centerIn: parent
                            anchors.verticalCenterOffset: 1
                            visible: menuItem.modelData.kind === "archived"
                            width: 11
                            height: 9
                            radius: 1.5
                            color: "transparent"
                            border.color: Theme.color.textTertiary
                            Rectangle {
                                anchors.horizontalCenter: parent.horizontalCenter
                                y: -2
                                width: 13
                                height: 4
                                radius: 1
                                color: mouse.containsMouse ? Theme.color.hoverBg : Theme.color.menuBg
                                border.color: Theme.color.textTertiary
                            }
                            Rectangle {
                                anchors.horizontalCenter: parent.horizontalCenter
                                y: 4
                                width: 4
                                height: 1
                                color: Theme.color.textTertiary
                            }
                        }
                    }

                    Text {
                        anchors.left: parent.left
                        anchors.leftMargin: root.textInset
                        anchors.right: parent.right
                        anchors.rightMargin: 10
                        anchors.verticalCenter: parent.verticalCenter
                        visible: !menuItem.isSeparator
                        text: menuItem.modelData.label
                        color: menuItem.modelData.danger
                            ? (Theme.color.dangerText || Theme.color.danger)
                            : (menuItem.modelData.enabled ? Theme.color.textPrimary : Theme.color.textCaption)
                        font.family: Theme.font.uiFamily
                        font.pixelSize: Theme.font.body
                        elide: Text.ElideRight
                    }

                    MouseArea {
                        id: mouse
                        anchors.fill: parent
                        hoverEnabled: true
                        enabled: menuItem.modelData.enabled === true
                        cursorShape: enabled ? Qt.PointingHandCursor : Qt.ArrowCursor
                        onClicked: root.activate(menuItem.modelData.kind)
                    }
                }
            }
        }
    }
}
