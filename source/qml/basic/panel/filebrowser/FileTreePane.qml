import QtQuick
import QtQuick.Controls.Basic
import ULinHub 1.0
import "../../../widgets"

// 文件浏览器 · 目录树：地址栏（↑ 上级 / 路径 / ↵ 跳转 / ⟳ 刷新）+ 当前目录一层列表 + 底部计数。
// 只列一层：目录点进去，文件交给 FileBrowser.openFile() 走它的预览分派（本件不认识任何预览方式）。
Item {
    id: pane

    // 字体族由面板壳传入：面板内所有视图同一套字，改一处即全体生效
    property string uiFont: ""
    property string monoFont: ""
    property int rowHeight: 28

    anchors.fill: parent
    anchors.margins: 8

    // 导航（含从文本/图片预览返回目录）改了当前目录时，地址栏跟着走
    Connections {
        target: FileBrowser
        function onCurrentPathChanged() {
            pathInput.text = FileBrowser.currentPath
        }
    }

    Rectangle {
        id: treeToolbar
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.top: parent.top
        height: 34
        radius: 5
        color: Theme.color.dockBg || Theme.color.panelBg
        border.width: 1
        border.color: Theme.color.border

        // 地址栏：↑ 上级 / 路径（点击转成输入框）/ ↵ 跳转 / ⟳ 刷新
        Row {
            anchors.fill: parent
            anchors.leftMargin: 6
            anchors.rightMargin: 6
            spacing: 2

            ActionButton {
                width: 26
                height: 26
                anchors.verticalCenter: parent.verticalCenter
                text: "↑"
                variant: "ghost"
                enabled: FileBrowser.currentPath !== FileBrowser.rootPath
                onClicked: FileBrowser.goUp()
            }
            Rectangle {
                width: Math.max(120, parent.width - 96)
                height: 26
                anchors.verticalCenter: parent.verticalCenter
                radius: 4
                color: Theme.color.inputBg
                border.width: 1
                border.color: pathInput.activeFocus ? Theme.color.accent : Theme.color.border

                clip: true

                // 非编辑态：单行省略，保证再长的路径也不会撑出地址栏。
                Text {
                    anchors.fill: parent
                    anchors.leftMargin: 7
                    anchors.rightMargin: 7
                    verticalAlignment: Text.AlignVCenter
                    visible: !pathInput.activeFocus
                    text: FileBrowser.currentPath
                    elide: Text.ElideMiddle
                    color: Theme.color.textSecondary
                    font.family: pane.monoFont
                    font.pixelSize: Theme.font.caption
                }

                MouseArea {
                    anchors.fill: parent
                    visible: !pathInput.activeFocus
                    cursorShape: Qt.IBeamCursor
                    onClicked: {
                        pathInput.forceActiveFocus()
                        pathInput.selectAll()
                    }
                }

                TextInput {
                    id: pathInput
                    anchors.fill: parent
                    anchors.leftMargin: 7
                    anchors.rightMargin: 7
                    verticalAlignment: TextInput.AlignVCenter
                    visible: activeFocus
                    clip: true
                    text: FileBrowser.currentPath
                    color: Theme.color.textPrimary
                    selectionColor: Theme.color.selectionBg
                    selectedTextColor: Theme.color.textPrimary
                    selectByMouse: true
                    font.family: pane.monoFont
                    font.pixelSize: Theme.font.caption
                    onActiveFocusChanged: {
                        if (activeFocus)
                            selectAll()
                        else
                            text = FileBrowser.currentPath
                    }
                    Keys.onReturnPressed: {
                        FileBrowser.navigate(text)
                        focus = false
                    }
                    Keys.onEscapePressed: {
                        text = FileBrowser.currentPath
                        focus = false
                    }
                }
            }
            ActionButton {
                width: 26
                height: 26
                anchors.verticalCenter: parent.verticalCenter
                text: "↵"
                variant: "ghost"
                onClicked: {
                    FileBrowser.navigate(pathInput.text)
                    pathInput.focus = false
                }
            }
            ActionButton {
                width: 26
                height: 26
                anchors.verticalCenter: parent.verticalCenter
                text: "⟳"
                variant: "ghost"
                onClicked: FileBrowser.refresh()
            }
        }
    }

    // 目录树：只列当前目录一层，目录点进、文件点开
    ListView {
        id: tree
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.top: treeToolbar.bottom
        anchors.bottom: treeStatus.top
        anchors.topMargin: 6
        clip: true
        model: FileBrowser.entries
        spacing: 1
        ScrollBar.vertical: AppScrollBar { }

        delegate: Rectangle {
            id: treeRow
            required property var modelData
            width: tree.width
            height: pane.rowHeight
            radius: 4
            color: treeRowMouse.containsMouse ? Theme.color.hoverBg : "transparent"

            Row {
                anchors.fill: parent
                anchors.leftMargin: 7
                anchors.rightMargin: 8
                spacing: 7

                LineIcon {
                    anchors.verticalCenter: parent.verticalCenter
                    name: treeRow.modelData.isDir ? "folder" : "file"
                    size: 14
                    color: treeRow.modelData.isDir ? Theme.color.accent : Theme.color.textTertiary
                }
                Text {
                    width: parent.width - 70
                    anchors.verticalCenter: parent.verticalCenter
                    text: treeRow.modelData.name
                    color: Theme.color.textPrimary
                    font.family: pane.uiFont
                    font.pixelSize: Theme.font.caption
                    elide: Text.ElideRight
                }
                Text {
                    visible: !treeRow.modelData.isDir && treeRow.modelData.sizeText.length > 0
                    anchors.verticalCenter: parent.verticalCenter
                    text: treeRow.modelData.sizeText
                    color: Theme.color.textTertiary
                    font.family: pane.monoFont
                    font.pixelSize: Theme.font.small
                }
            }

            MouseArea {
                id: treeRowMouse
                anchors.fill: parent
                hoverEnabled: true
                cursorShape: Qt.PointingHandCursor
                onClicked: {
                    if (treeRow.modelData.isDir)
                        FileBrowser.navigate(treeRow.modelData.path)
                    else
                        FileBrowser.openFile(treeRow.modelData.path)
                }
            }
        }

        Text {
            anchors.centerIn: parent
            visible: tree.count === 0 && FileBrowser.error.length === 0
            text: FileBrowser.currentPath.length > 0 ? "空目录" : "选择会话后显示工作区文件"
            color: Theme.color.textTertiary
            font.family: pane.uiFont
            font.pixelSize: Theme.font.caption
        }
    }

    // 底部状态：错误信息或当前目录条目数
    Rectangle {
        id: treeStatus
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.bottom: parent.bottom
        height: 22
        color: "transparent"

        Text {
            anchors.left: parent.left
            anchors.verticalCenter: parent.verticalCenter
            text: FileBrowser.error.length > 0 ? FileBrowser.error : FileBrowser.entries.length + " 项"
            color: FileBrowser.error.length > 0 ? Theme.color.danger : Theme.color.textTertiary
            font.family: pane.uiFont
            font.pixelSize: Theme.font.small
            elide: Text.ElideRight
            width: parent.width
        }
    }
}
