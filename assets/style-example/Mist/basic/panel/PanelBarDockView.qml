// 面板栏的"面板坞"：顶部块页签 + 新建按钮，下面是当前块内容或启动器。
// 打开面板栏先进启动器（终端 / 网页浏览 / 文件浏览），点一项在顶部开块；＋ 回启动器且保留已开块；
// ✕ 关块，关光自动回主界面。
// 本文件是纯 delegate：块列表、增删、活动索引、kind 中文名都在 C++ 的 PanelBarDockModel
// （QML 单例 `PanelBarDock`），这里只剩布局/绘制、命中区、内容重放动画与内容路由。
// ⚠️ 网页/终端块需要 Qt WebEngine（运行时 QML 模块依赖：vcxproj 的 webenginequick + main.cpp 的
// initialize）：缺了会降级成说明页，判定必须在决定装载之前 —— 未 initialize 时建 WebEngineView 直接崩。
// 子界面一律经 Style.url() 装载（不用相对 import，否则拿不到风格包的遮蔽能力）。

import QtQuick
import QtQuick.Controls.Basic   // ScrollBar.vertical（启动器条目多了要能滚动；与其它列表同一套）
import QtQuick.Window
import ULinHub 1.0
import "../../widgets"

Item {
    id: dock

    // 块列表 / 显示状态都在模型里；这两个只读镜像**只为接信号**：
    // 值一变（开块、切块、回主界面）就重放一次内容动画。判定语义保持一致 ——
    // 模型侧"值没变不发通知"，所以点当前块不会白播一次动画。
    readonly property int activeIndex: PanelBarDock.activeIndex
    readonly property bool homeVisible: PanelBarDock.homeVisible

    property real contentT: 1   // 内容出现/切换的动态：开块、切块、回主界面都重放一次（0 → 1）

    NumberAnimation {
        id: contentIn
        target: dock
        property: "contentT"
        from: 0
        to: 1
        duration: Theme.motion.normal
        easing.type: Easing.OutCubic
    }

    function replayContent() {
        contentT = 0;
        contentIn.start();
    }

    onActiveIndexChanged: replayContent()
    onHomeVisibleChanged: replayContent()

    Column {
        anchors.fill: parent
        spacing: 0

        Item {
            id: tabStrip
            width: parent.width
            // 空面板直接显示启动器。打开过面板后，＋ 回到同一启动器并保留所有页签。
            height: tabList.count > 0 ? 36 : 0
            visible: height > 0
            z: dragGhost.visible ? 1000 : 0

            IconButton {
                id: addButton
                anchors.right: parent.right
                anchors.rightMargin: 8
                anchors.verticalCenter: parent.verticalCenter
                boxSize: 26
                selected: dock.homeVisible
                iconSize: 14
                iconSource: "qrc:/ULinHub/icons/ui/plus.svg"
                iconColor: Theme.color.iconButtonText
                tooltip: qsTrId("panel_open")
                onClicked: PanelBarDock.showHome()
            }

            // 块页签：横向排，多了可滚动。
            // 横向 ListView 而不是 Row：rowsMoved 有 move/displaced 过渡，拖动跨过邻居中点时
            // 直接 moveBlock，页签会平滑让位，不需要等松手。
            ListView {
                id: tabList
                anchors.top: parent.top
                anchors.bottom: parent.bottom
                anchors.left: parent.left
                anchors.leftMargin: 8
                anchors.right: addButton.left
                anchors.rightMargin: 1
                orientation: ListView.Horizontal
                model: PanelBarDock
                currentIndex: dock.activeIndex
                spacing: 2
                clip: true
                interactive: false
                boundsBehavior: Flickable.StopAtBounds
                ScrollBar.horizontal: AppScrollBar { }
                WheelHandler {
                    enabled: tabList.contentWidth > tabList.width
                    target: null
                    onWheel: event => {
                        const delta = event.pixelDelta.x || event.pixelDelta.y
                            || (event.angleDelta.x || event.angleDelta.y) / 2
                        const start = tabList.originX
                        const end = start + tabList.contentWidth - tabList.width
                        tabList.contentX = Math.max(start, Math.min(end, tabList.contentX - delta))
                        event.accepted = true
                    }
                }
                // 短、直的位移，不要弹性/回弹；拖拽时只做 90ms 的线性让位，
                // 避免长缓动与实时换位叠加成来回抖动。
                move: Transition {
                    NumberAnimation { properties: "x"; duration: 90; easing.type: Easing.Linear }
                }
                displaced: Transition {
                    NumberAnimation { properties: "x"; duration: 90; easing.type: Easing.Linear }
                }

                delegate: Item {
                    id: block
                    required property string title
                    required property string kind
                    required property string blockId
                    required property string icon
                    required property int index

                    // 默认宽度下并排容纳三个中文页签，先收图标，再省略长标题。
                    readonly property bool compact: equalWidth < 100
                    readonly property real closeZone: compact ? 17 : 22
                    readonly property bool closeHover: blockMouse.containsMouse
                                                       && blockMouse.mouseX > width - closeZone
                    readonly property bool current: !dock.homeVisible
                        && block.index === PanelBarDock.activeIndex

                    property bool dragging: false
                    property bool suppressClick: false
                    property bool reorderPending: false
                    property real pressX: 0
                    property real lastReorderX: 0

                    function beginGhost(pos) {
                        dragGhostWindow.blockIcon = block.icon
                        dragGhostWindow.blockTitle = block.title
                        dragGhostWindow.width = block.width
                        dragGhostWindow.height = Math.max(24, block.height - 6)
                        dragGhostWindow.visible = true
                        updateGhost(pos)
                    }
                    function updateGhost(pos) {
                        if (!dragGhostWindow.visible)
                            return

                        // 用屏幕坐标而不是面板栏内坐标：窗口是独立顶层，不受面板栏 body 的 layer/mask 裁剪。
                        const g = block.mapToGlobal(pos.x, pos.y)
                        dragGhostWindow.x = Math.round(g.x - dragGhostWindow.width / 2)
                        dragGhostWindow.y = Math.round(g.y - dragGhostWindow.height / 2)
                    }
                    function endGhost() {
                        dragGhostWindow.visible = false
                    }

                    height: tabList.height
                    z: dragging ? 100 : 0
                    opacity: dragging ? 0 : 1

                    readonly property real naturalWidth: Math.ceil(blockLabel.implicitWidth) + (compact ? 23 : 50)
                    readonly property real equalWidth: {
                        const count = Math.max(1, tabList.count)
                        return (tabList.width - tabList.spacing * (count - 1)) / count
                    }
                    width: Math.min(174, Math.min(naturalWidth, Math.max(70, equalWidth)))

                    // 与下面那条指示条同一手法：底色固定、只淡不透明度。
                    // 颜色动画淡到 "transparent" 会经过半透明的黑，离开悬停时会先压深一下。
                    Rectangle {
                        anchors.fill: parent
                        anchors.topMargin: 4
                        anchors.bottomMargin: 4
                        radius: Theme.radius.chip
                        color: block.current ? Theme.color.activeBg : Theme.color.iconButtonHoverBg
                        opacity: block.current || blockMouse.containsMouse ? 1 : 0
                        Behavior on opacity { NumberAnimation { duration: Theme.motion.fast } }
                    }

                    LineIcon {
                        id: blockIcon
                        visible: !block.compact
                        anchors.left: parent.left
                        anchors.leftMargin: 8
                        anchors.verticalCenter: parent.verticalCenter
                        // 图标来自注册表（C++ 的 IconRole）；扩展块没给图标时用通用图标
                        name: block.icon.length > 0 ? block.icon : "extensions"
                        size: 12
                        color: block.current ? Theme.color.textPrimary : Theme.color.textTertiary
                    }

                    Text {
                        id: blockLabel
                        anchors.left: block.compact ? parent.left : blockIcon.right
                        anchors.leftMargin: block.compact ? 6 : 5
                        anchors.right: closeGlyph.left
                        anchors.rightMargin: block.compact ? 2 : 4
                        anchors.verticalCenter: parent.verticalCenter
                        text: block.title
                        elide: Text.ElideRight
                        color: block.current ? Theme.color.textPrimary : Theme.color.textSecondary
                        font.family: Theme.font.uiFamily
                        font.pixelSize: Theme.font.caption
                        font.weight: block.current ? Theme.font.weightMedium : Font.Normal
                    }

                    LineIcon {
                        id: closeGlyph
                        anchors.right: parent.right
                        anchors.rightMargin: block.compact ? 4 : 6
                        anchors.verticalCenter: parent.verticalCenter
                        name: "close"
                        size: 10
                        color: block.closeHover ? Theme.color.textPrimary : Theme.color.textTertiary
                        opacity: blockMouse.containsMouse ? 1 : block.current ? 0.8 : 0.45
                    }

                    AppToolTip {
                        text: block.title
                        visible: blockLabel.truncated && blockMouse.containsMouse
                            && !block.closeHover && !block.dragging
                    }

                    Timer {
                        id: reorderCooldown
                        interval: 120
                        repeat: false
                        onTriggered: block.reorderPending = false
                    }

                    MouseArea {
                        id: blockMouse
                        anchors.fill: parent
                        hoverEnabled: true
                        preventStealing: true
                        cursorShape: block.dragging ? Qt.ClosedHandCursor
                            : block.closeHover ? Qt.PointingHandCursor : Qt.ArrowCursor

                        onPressed: (mouse) => {
                            block.pressX = mouse.x
                            block.lastReorderX = 0
                            block.suppressClick = false
                        }
                        onPositionChanged: (mouse) => {
                            if (!pressed || block.closeHover)
                                return
                            const dx = mouse.x - block.pressX
                            if (!block.dragging && Math.abs(dx) < 6)
                                return
                            block.dragging = true
                            block.beginGhost(mouse)

                            const cursorX = block.mapToItem(tabList.contentItem, mouse.x, 0).x
                            let target = tabList.count - 1
                            for (let i = 0; i < tabList.count; ++i) {
                                const item = tabList.itemAtIndex(i)
                                if (item && cursorX < item.x + item.width / 2) {
                                    target = i
                                    break
                                }
                            }

                            // 换位需要同时满足：不在动画冷却期、方向确实变了、
                            // 且光标比上一次换位点又多走了 12px。后者是防抖滞回，
                            // 否则鼠标停在中线附近时模型会反复左右换位。
                            block.updateGhost(mouse)

                            if (!block.reorderPending && target !== block.index
                                    && (block.lastReorderX === 0
                                        || Math.abs(cursorX - block.lastReorderX) >= 12)) {
                                block.reorderPending = true
                                block.lastReorderX = cursorX
                                const from = block.index
                                PanelBarDock.moveBlock(from, target)
                                reorderCooldown.restart()
                            }
                        }
                        onReleased: {
                            const wasDragging = block.dragging
                            if (wasDragging) {
                                // 拖出面板栏边界 = 把这个块单独变成窗口；落在栏内仍按原逻辑重排。
                                const p = block.mapToItem(dock, mouse.x, mouse.y)
                                if (p.x < -8 || p.y < -8
                                    || p.x > dock.width + 8 || p.y > dock.height + 8) {
                                    block.dragging = false
                                    block.reorderPending = false
                                    reorderCooldown.stop()
                                    block.endGhost()
                                    PanelBarDock.detachBlock(block.blockId)
                                    return
                                }
                            }
                            block.dragging = false
                            block.reorderPending = false
                            reorderCooldown.stop()
                            block.endGhost()
                            if (wasDragging) {
                                block.suppressClick = true
                                Qt.callLater(function () { block.suppressClick = false })
                            }
                        }
                        onCanceled: {
                            block.dragging = false
                            block.reorderPending = false
                            reorderCooldown.stop()
                            block.endGhost()
                        }
                        onClicked: {
                            if (block.suppressClick)
                                return
                            if (block.closeHover) {
                                Terminal.closeBlock(block.blockId)
                                PanelBarDock.close(block.index)
                            } else {
                                PanelBarDock.activate(block.index)
                            }
                        }
                    }
                }
            }

            Rectangle {
                id: dragGhost
                property string blockIcon: ""
                property string blockTitle: ""
                visible: false
                width: 0
                height: 34
                radius: Theme.radius.small
                color: Theme.color.dockBg || Theme.color.panelBg
                border.width: 1
                border.color: Theme.color.inputBorder
                opacity: 0.97
                z: 200

                Row {
                    anchors.centerIn: parent
                    spacing: 5

                    LineIcon {
                        anchors.verticalCenter: parent.verticalCenter
                        name: dragGhost.blockIcon.length > 0 ? dragGhost.blockIcon : "extensions"
                        size: 12
                        color: Theme.color.accent
                    }

                    Text {
                        anchors.verticalCenter: parent.verticalCenter
                        width: Math.max(0, dragGhost.width - 42)
                        text: dragGhost.blockTitle
                        elide: Text.ElideRight
                        color: Theme.color.textPrimary
                        font.family: Theme.font.uiFamily
                        font.pixelSize: Theme.font.caption
                        font.weight: Theme.font.weightMedium
                    }
                }
            }
        }

        Item {
            id: body
            width: parent.width

            // ⚠️ 夹 0 下界：首帧/尺寸未定时，父链（面板栏的 Column）还没有高度，直接算
            // `parent.height - tabStrip.height - 1` 会得到负数，子项（启动器列、内容 Loader）跟着变负高。
            // 负高与 0 高的可见行为一致（都不画），所以这是纯防御，不改任何正常路径的尺寸。
            height: Math.max(0, parent.height - tabStrip.height)

            opacity: dock.contentT   // 出现/切换时淡入 + 轻微放大（顶栏那条块不动，只动内容区）
            scale: 0.985 + 0.015 * dock.contentT

            // 启动器来自注册表，内置与扩展使用同一套无边框列表。
            Flickable {
                id: launcherScroll

                anchors.fill: parent
                visible: dock.homeVisible
                contentWidth: width
                contentHeight: launcherColumn.height + 2 * launcherColumn.y
                clip: true
                boundsBehavior: Flickable.StopAtBounds
                ScrollBar.vertical: AppScrollBar { }

                Column {
                    id: launcherColumn
                    x: 8
                    y: 8
                    width: Math.max(0, launcherScroll.width - 2 * x)
                    spacing: 3

                    Repeater {
                        model: PanelBarDock.launcherItems

                        delegate: Rectangle {
                            id: launcherRow
                            required property var modelData

                            // 图标由注册表给（与块页签同源）；扩展行没给图标时兜底成"扩展"
                            readonly property string iconName: modelData.icon
                                && modelData.icon.length > 0 ? modelData.icon : "extensions"

                            width: launcherColumn.width
                            height: Math.max(48, labels.height + 14)
                            radius: Theme.radius.chip
                            color: launcherMouse.pressed ? Theme.color.activeBg
                                : launcherMouse.containsMouse ? Theme.color.iconButtonHoverBg : "transparent"
                            Behavior on color { ColorAnimation { duration: Theme.motion.fast } }

                            LineIcon {
                                id: launcherIcon
                                anchors.left: parent.left
                                anchors.leftMargin: 9
                                anchors.verticalCenter: parent.verticalCenter
                                name: launcherRow.iconName
                                size: 16
                                color: launcherMouse.containsMouse ? Theme.color.textPrimary : Theme.color.textSecondary
                            }

                            LineIcon {
                                id: hintChevron
                                anchors.right: parent.right
                                anchors.rightMargin: 10
                                anchors.verticalCenter: parent.verticalCenter
                                name: "chevron-right"
                                size: 12
                                color: Theme.color.textSecondary
                                opacity: launcherMouse.containsMouse ? 1 : 0
                                Behavior on opacity { NumberAnimation { duration: Theme.motion.fast } }
                            }

                            Column {
                                id: labels
                                anchors.left: launcherIcon.right
                                anchors.leftMargin: 10
                                anchors.right: hintChevron.left
                                anchors.rightMargin: 2
                                anchors.verticalCenter: parent.verticalCenter
                                spacing: 2

                                Text {
                                    width: parent.width
                                    text: launcherRow.modelData.label
                                    color: Theme.color.textPrimary
                                    font.family: Theme.font.uiFamily
                                    font.pixelSize: Theme.font.body
                                    font.weight: Theme.font.weightMedium
                                    elide: Text.ElideRight
                                }
                                Text {
                                    width: parent.width
                                    text: launcherRow.modelData.hint || ""
                                    visible: text.length > 0
                                    wrapMode: Text.Wrap
                                    color: Theme.color.textTertiary
                                    font.family: Theme.font.uiFamily
                                    font.pixelSize: Theme.font.small
                                }
                            }

                            MouseArea {
                                id: launcherMouse
                                anchors.fill: parent
                                hoverEnabled: true
                                cursorShape: Qt.PointingHandCursor
                                onClicked: PanelBarDock.open(launcherRow.modelData.kind)
                            }
                        }
                    }

                    // 页脚一句说明：面板栏的块与会话是解绑的（切块/收面板栏不会杀进程），
                    // 这句放这儿比藏在 tooltip 里更有效 —— 它是这一页最容易被误解的语义。
                    Text {
                        width: parent.width
                        visible: tabList.count > 0
                        topPadding: 14
                        leftPadding: 9
                        rightPadding: 9
                        text: qsTrId("panel_persist_hint")
                        wrapMode: Text.WordWrap
                        color: Theme.color.textCaption
                        font.family: Theme.font.uiFamily
                        font.pixelSize: Theme.font.small
                        lineHeight: 1.3
                    }
                }
            }

            MistPanelLoader {
                id: tabContent
                anchors.fill: parent
                anchors.leftMargin: 8
                anchors.rightMargin: 8
                anchors.topMargin: 3
                visible: !dock.homeVisible

                // 内容路由：`kind → 视图` 的映射表在 C++（PanelBarDockModel::viewFor），这里只按 C++ 给的
                // 那组值装机 —— 路由里不再出现任何 kind 字符串（与启动器表、中文块名同一条分层）。
                // 活动块的那组值都绑在带通知的属性上，关掉活动块前面那块时会跟着重算，不会停在旧块上。
                sourceComponent: {
                    if (dock.homeVisible || PanelBarDock.activeIndex < 0)
                        return null
                    if (PanelBarDock.activeViewPath.length === 0)
                        return placeholderComp  // 没有视图：未接入 or 缺运行时依赖（文案由 C++ 给）
                    return PanelBarDock.activeViewBlockScoped ? blockScopedComp : plainComp
                }
            }

            Component {   // 纯 url 视图：路径来自 C++ 的视图表，这里只过风格包解析（<exe>/ui/ 同名文件优先于 qrc）
                id: plainComp
                Loader {
                    anchors.fill: parent
                    // 内置视图是逻辑路径，过 Style.url() 让 <exe>/ui/ 同名文件遮蔽；
                    // 扩展注册的是绝对 URL，直接给 Loader —— 不能进遮蔽链，否则旧副本会盖掉第三方视图。
                    source: PanelBarDock.activeViewExternal
                        ? PanelBarDock.activeViewPath
                        : Style.url(PanelBarDock.activeViewPath)

                    // 扩展面板（kPanelBarDock 的 openUrl 写进块记录）的地址存在块记录里，这里**活绑**给面板
                    // 的 startUrl —— 与 blockScopedComp 把 blockId 绑给终端同一个手法：切到另一块同类
                    // 视图时 Loader 不重建，靠活绑定把新地址推下去。
                    // 用户自己开的浏览器块 URL 是空串 ⇒ openExternal 直接返回，行为与从前一致。
                    onLoaded: {
                        if (item) {
                            // 浏览器/文件预览这类纯 URL 面板没有 blockId；只有终端那类
                            // block-scoped 视图才需要。无条件赋值会报
                            // "Cannot assign to non-existent property blockId"。
                            if (item.blockId !== undefined)
                                item.blockId = Qt.binding(function () { return PanelBarDock.activeBlockId })
                            if (typeof item.openExternal === "function")
                                item.startUrl = Qt.binding(function () { return PanelBarDock.activeViewUrl })
                            // 扩展的整块视图：根对象声明了 context 才注入（扩展自己的 C++ 句柄）
                            if (item.context !== undefined && PanelBarDock.activeViewContext)
                                item.context = Qt.binding(function () { return PanelBarDock.activeViewContext })
                        }
                    }
                }
            }

            // 要跟着"当前块"走的视图（终端）：url 同样来自视图表，但面板还要拿到当前块的稳定 id。
            // ⚠️ 用 Qt.binding 而不是 setSource 的初始属性：切到另一个同类块时宿主**不重建** item
            // （契约与路径都没变），靠这条活绑定把新块推给面板（TerminalPanel.onBlockIdChanged
            // → 换绑会话）。初始属性只能给一次快照，切块就会串台。
            Component {
                id: blockScopedComp
                Loader {
                    anchors.fill: parent
                    // 内置视图是逻辑路径，过 Style.url() 让 <exe>/ui/ 同名文件遮蔽；
                    // 扩展注册的是绝对 URL，直接给 Loader —— 不能进遮蔽链，否则旧副本会盖掉第三方视图。
                    source: PanelBarDock.activeViewExternal
                        ? PanelBarDock.activeViewPath
                        : Style.url(PanelBarDock.activeViewPath)

                    onLoaded: {
                        if (item)
                            item.blockId = Qt.binding(function () { return PanelBarDock.activeBlockId })
                    }
                }
            }

            Component {   // 没有视图的块：标题照常是块名，说明文案由 C++ 给（与中文块名同一层，QML 不拼）
                id: placeholderComp
                PanelPlaceholder {
                    anchors.fill: parent
                    title: PanelBarDock.activeTitle
                    detail: PanelBarDock.activeViewDetail
                }
            }
        }
    }

    // 拖块时的浮层必须是独立顶层窗口：面板栏 body 有 layer+mask，
    // 把 ghost 留在栏内时一旦拖出面板栏就会被裁掉，看起来像“控件消失”。
    Window {
        id: dragGhostWindow
        transientParent: null
        flags: Qt.Tool | Qt.FramelessWindowHint | Qt.WindowStaysOnTopHint | Qt.WindowDoesNotAcceptFocus
        color: "transparent"
        visible: false
        width: 0
        height: 34
        property string blockIcon: ""
        property string blockTitle: ""

        Rectangle {
            anchors.fill: parent
            radius: Theme.radius.small
            color: Theme.color.dockBg || Theme.color.panelBg
            border.width: 1
            border.color: Theme.color.inputBorder
            opacity: 0.97

            Row {
                anchors.centerIn: parent
                spacing: 5

                LineIcon {
                    anchors.verticalCenter: parent.verticalCenter
                    name: dragGhostWindow.blockIcon.length > 0 ? dragGhostWindow.blockIcon : "extensions"
                    size: 12
                    color: Theme.color.accent
                }

                Text {
                    anchors.verticalCenter: parent.verticalCenter
                    width: Math.max(0, dragGhostWindow.width - 42)
                    text: dragGhostWindow.blockTitle
                    elide: Text.ElideRight
                    color: Theme.color.textPrimary
                    font.family: Theme.font.uiFamily
                    font.pixelSize: Theme.font.caption
                    font.weight: Theme.font.weightMedium
                }
            }
        }
    }
}
