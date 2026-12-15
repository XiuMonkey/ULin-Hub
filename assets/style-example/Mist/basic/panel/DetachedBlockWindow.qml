// 单个面板栏块脱出的独立窗口：内容仍走 PanelBarDock 的 kind→view 路由。
// 无边框窗口自己画标题栏、圆角边框、窗口按钮和拖动区。
import QtQuick
import QtQuick.Window
import ULinHub 1.0
import "../../widgets"

Window {
    id: win

    // 不挂到主窗口的 transient 链：否则 Windows 把副窗口当 tool/transient，
    // 任务栏没有入口，最小化也只会缩成贴在主窗口上的条。
    transientParent: null
    flags: Qt.Window | Qt.FramelessWindowHint
    color: "transparent"

    required property string blockId
    property var info: ({})

    readonly property bool maximized: win.visibility === Window.Maximized
    Component.onCompleted: {
        info = PanelBarDock.blockInfo(blockId)
        WindowBridge.markAppWindow(win)
    }
    onBlockIdChanged: info = PanelBarDock.blockInfo(blockId)

    width: 640
    height: 480
    minimumWidth: 360
    minimumHeight: 240
    visible: true
    title: info && info.title ? info.title : qsTrId("panelBar_title")

    onClosing: {
        // 独立窗口的关闭 = 关闭这个块本身，不再把它塞回面板栏。
        if (info && info.kind === "terminal")
            Terminal.closeBlock(blockId)
        PanelBarDock.discardDetachedBlock(blockId)
    }

    Item {
        id: frame
        anchors.fill: parent

        Loader {
            anchors.fill: parent
            source: Style.url("skin/panel/PanelSurface.qml")
            onLoaded: {
                if (item.floating !== undefined)
                    item.floating = true
            }
        }

        // ---------------- 自绘标题栏 ----------------
        Item {
            id: titleBar
            anchors.left: parent.left
            anchors.right: parent.right
            anchors.top: parent.top
            height: 42
            z: 20

            Row {
                anchors.left: parent.left
                anchors.leftMargin: 15
                anchors.verticalCenter: parent.verticalCenter
                spacing: 8

                LineIcon {
                    anchors.verticalCenter: parent.verticalCenter
                    name: win.info && win.info.viewIcon && win.info.viewIcon.length > 0
                        ? win.info.viewIcon : "extensions"
                    id: titleIcon
                    size: 15
                    color: Theme.color.textTertiary
                }

                Text {
                    anchors.verticalCenter: parent.verticalCenter
                    width: Math.max(0, buttons.x - parent.x - titleIcon.width - 18)
                    text: win.info && win.info.title ? win.info.title : qsTrId("panelBar_title")
                    color: Theme.color.textPrimary
                    font.family: Theme.font.uiFamily
                    font.pixelSize: Theme.font.body
                    font.weight: Theme.font.weightMedium
                    elide: Text.ElideRight
                }
            }

            Row {
                anchors.right: parent.right
                id: buttons
                anchors.rightMargin: 10
                anchors.verticalCenter: parent.verticalCenter
                spacing: 2
                z: 30

                IconButton {
                    boxSize: 24
                    iconSize: 11
                    iconSource: "qrc:/ULinHub/icons/ui/window-minimize.svg"
                    iconColor: Theme.color.textSecondary
                    tooltip: qsTrId("common_minimize")
                    onClicked: win.showMinimized()
                }

                IconButton {
                    boxSize: 24
                    iconSize: 11
                    iconSource: win.maximized
                        ? "qrc:/ULinHub/icons/ui/window-restore.svg"
                        : "qrc:/ULinHub/icons/ui/window-maximize.svg"
                    iconColor: Theme.color.textSecondary
                    tooltip: qsTrId("common_maximize")
                    onClicked: win.maximized ? win.showNormal() : win.showMaximized()
                }

                IconButton {
                    boxSize: 24
                    iconSize: 11
                    iconSource: "qrc:/ULinHub/icons/ui/window-close.svg"
                    iconColor: Theme.color.textSecondary
                    tooltip: qsTrId("common_close")
                    onClicked: win.close()
                }
            }

            // 标题栏拖动：交给系统 move loop，QML 不逐帧写 x/y，跟手才顺。
            MouseArea {
                anchors.left: parent.left
                anchors.right: parent.right
                anchors.top: parent.top
                anchors.bottom: parent.bottom
                anchors.rightMargin: buttons.width + 10
                acceptedButtons: Qt.LeftButton
                onPressed: (mouse) => {
                    if (!win.maximized)
                        WindowBridge.startWindowMove(win)
                }
                onDoubleClicked: {
                    if (win.maximized)
                        win.showNormal()
                    else
                        win.showMaximized()
                }
            }
        }

        // ---------------- 内容 ----------------
        MistPanelLoader {
            id: blockLoader
            anchors.left: parent.left
            anchors.right: parent.right
            anchors.top: titleBar.bottom
            anchors.bottom: parent.bottom
            anchors.margins: 8
            anchors.topMargin: 0
            // 内置视图过 Style.url()，扩展注册的绝对 URL 直接给 Loader
            source: info && info.viewPath
                ? (info.viewExternal ? info.viewPath : Style.url(info.viewPath))
                : ""

            onLoaded: {
                if (!item || !win.info)
                    return

                // 所有视图都注入 blockId：网页块用它把当前 URL 写回 PanelBarDock。
                if (item.blockId !== undefined)
                    item.blockId = win.blockId
                if (typeof item.openExternal === "function")
                    item.startUrl = win.info.url
                // 扩展的整块视图：根对象声明了 context 才注入
                if (item.context !== undefined && win.info.viewContext)
                    item.context = win.info.viewContext
            }
        }

        PanelPlaceholder {
            anchors.left: parent.left
            anchors.right: parent.right
            anchors.top: titleBar.bottom
            anchors.bottom: parent.bottom
            anchors.margins: 8
            anchors.topMargin: 0
            visible: !win.info || !win.info.viewPath
            title: win.info && win.info.title ? win.info.title : qsTrId("panelBar_title")
            detail: win.info && win.info.viewDetail ? win.info.viewDetail : ""
        }

        // 无边框窗口的四边/四角 resize：同样交系统 sizing loop，避免逐帧改 QML 尺寸抖动。
        MouseArea { anchors.left: parent.left; anchors.top: parent.top; anchors.bottom: parent.bottom; width: 5; enabled: !win.maximized; cursorShape: Qt.SizeHorCursor; onPressed: WindowBridge.startWindowResize(win, Qt.LeftEdge) }
        MouseArea { anchors.right: parent.right; anchors.top: parent.top; anchors.bottom: parent.bottom; width: 5; enabled: !win.maximized; cursorShape: Qt.SizeHorCursor; onPressed: WindowBridge.startWindowResize(win, Qt.RightEdge) }
        MouseArea { anchors.top: parent.top; anchors.left: parent.left; anchors.right: parent.right; height: 5; enabled: !win.maximized; cursorShape: Qt.SizeVerCursor; onPressed: WindowBridge.startWindowResize(win, Qt.TopEdge) }
        MouseArea { anchors.bottom: parent.bottom; anchors.left: parent.left; anchors.right: parent.right; height: 5; enabled: !win.maximized; cursorShape: Qt.SizeVerCursor; onPressed: WindowBridge.startWindowResize(win, Qt.BottomEdge) }
        MouseArea { anchors.left: parent.left; anchors.top: parent.top; width: 10; height: 10; enabled: !win.maximized; cursorShape: Qt.SizeFDiagCursor; onPressed: WindowBridge.startWindowResize(win, Qt.LeftEdge | Qt.TopEdge) }
        MouseArea { anchors.right: parent.right; anchors.top: parent.top; width: 10; height: 10; enabled: !win.maximized; cursorShape: Qt.SizeBDiagCursor; onPressed: WindowBridge.startWindowResize(win, Qt.RightEdge | Qt.TopEdge) }
        MouseArea { anchors.left: parent.left; anchors.bottom: parent.bottom; width: 10; height: 10; enabled: !win.maximized; cursorShape: Qt.SizeBDiagCursor; onPressed: WindowBridge.startWindowResize(win, Qt.LeftEdge | Qt.BottomEdge) }
        MouseArea { anchors.right: parent.right; anchors.bottom: parent.bottom; width: 10; height: 10; enabled: !win.maximized; cursorShape: Qt.SizeFDiagCursor; onPressed: WindowBridge.startWindowResize(win, Qt.RightEdge | Qt.BottomEdge) }
    }
}
