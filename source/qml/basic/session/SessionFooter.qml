// 会话栏底部工具条行为壳：布局与信号转发在 basic，按钮外观在 skin/session/SessionFooter.qml。
// 扩展停靠位的溢出计算与入口调用由 Hub.sessionFooter 桥负责，风格包不再复制这套逻辑。

import QtQuick
import ULinHub 1.0
import "../../skin/session" as Skin

Item {
    id: root

    property alias busy: footer.busy
    property alias accountInitial: footer.accountInitial
    property alias accountAnchor: footer.accountAnchor

    signal accountRequested()
    signal scheduleRequested()
    signal settingsRequested()
    signal pluginsRequested()
    signal themeRequested()
    signal extensionsRequested()
    signal moreRequested()

    readonly property var overflowEntries: Hub.sessionFooter.overflowEntries
    property alias extDock: footer.extDock

    implicitHeight: footer.implicitHeight
    height: implicitHeight

    Component.onCompleted: syncOverflow()

    function syncOverflow() {
        if (!footer.actionRow || !footer.extDock)
            return
        Hub.sessionFooter.bind(footer.actionRow, footer.extDock, footer.totalInlineLimit)
    }

    Skin.SessionFooter {
        id: footer
        anchors.fill: parent
        onAccountRequested: root.accountRequested()
        onScheduleRequested: root.scheduleRequested()
        onSettingsRequested: root.settingsRequested()
        onPluginsRequested: root.pluginsRequested()
        onThemeRequested: root.themeRequested()
        onExtensionsRequested: root.extensionsRequested()
        onMoreRequested: root.moreRequested()
    }
}
