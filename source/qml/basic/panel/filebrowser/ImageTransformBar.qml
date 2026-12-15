import QtQuick
import ULinHub 1.0
import "../../../widgets"

// 图片预览底部的半透明胶囊：缩放百分比 / 放大缩小 / 旋转 / 翻转 / 适应窗口 / 还原。
// 只发信号，缩放、旋转、翻转、平移的状态全在 ImagePreviewPane —— 本件没有自己的编辑状态。
Rectangle {
    id: bar

    property int zoomPercent: 100   // 由壳给：当前缩放百分比（整数，500 表示 500%）
    property string monoFont: ""    // 百分比用等宽字体，跟面板其余数字一致

    signal zoomOut()
    signal zoomIn()
    signal resetZoom()        // 百分比点一下：回到 100%
    signal rotateLeft()
    signal rotateRight()
    signal flipHorizontal()
    signal flipVertical()
    signal fitWindow()
    signal reset()            // 旋转、翻转、缩放一起复位

    // 胶囊本身半透明，实心悬停块会像贴纸，所以按钮悬停只叠一层薄纱（亮暗两套同一口径）
    readonly property color hoverBg: Theme.isDark
        ? Qt.rgba(1, 1, 1, 0.14) : Qt.rgba(0, 0, 0, 0.06)

    // 底色取 menuBg 再压到 86%：压在照片上仍看得清图标，也不完全挡住下面的图
    width: row.width + 10
    height: 28
    radius: height / 2
    color: Qt.rgba(Theme.color.menuBg.r, Theme.color.menuBg.g, Theme.color.menuBg.b, 0.86)
    border.width: 1
    border.color: Theme.color.menuBorder

    Row {
        id: row
        anchors.centerIn: parent
        spacing: 0

        IconButton {
            boxSize: 22
            iconSize: 12
            iconSource: "qrc:/ULinHub/icons/ui/zoom-out.svg"
            iconColor: Theme.color.iconButtonText
            hoverBackground: bar.hoverBg
            tooltip: qsTrId("browser_zoom_out")
            onClicked: bar.zoomOut()
        }
        Item {   // 百分比：点一下回到 100%
            width: 38
            height: 22
            Text {
                anchors.centerIn: parent
                text: bar.zoomPercent + "%"
                color: Theme.color.textSecondary
                font.family: bar.monoFont
                font.pixelSize: Theme.font.small
            }
            MouseArea {
                id: percentMouse
                anchors.fill: parent
                hoverEnabled: true
                cursorShape: Qt.PointingHandCursor
                onClicked: bar.resetZoom()
            }
            AppToolTip {
                text: qsTrId("image_reset_zoom")
                visible: percentMouse.containsMouse
            }
        }
        IconButton {
            boxSize: 22
            iconSize: 12
            iconSource: "qrc:/ULinHub/icons/ui/zoom-in.svg"
            iconColor: Theme.color.iconButtonText
            hoverBackground: bar.hoverBg
            tooltip: qsTrId("browser_zoom_in")
            onClicked: bar.zoomIn()
        }
        Rectangle {
            width: 1
            height: 14
            anchors.verticalCenter: parent.verticalCenter
            color: Theme.color.menuBorder
        }
        IconButton {
            boxSize: 22
            iconSize: 12
            iconSource: "qrc:/ULinHub/icons/ui/rotate-left.svg"
            iconColor: Theme.color.iconButtonText
            hoverBackground: bar.hoverBg
            tooltip: qsTrId("image_rotate_left")
            onClicked: bar.rotateLeft()
        }
        IconButton {
            boxSize: 22
            iconSize: 12
            iconSource: "qrc:/ULinHub/icons/ui/rotate-right.svg"
            iconColor: Theme.color.iconButtonText
            hoverBackground: bar.hoverBg
            tooltip: qsTrId("image_rotate_right")
            onClicked: bar.rotateRight()
        }
        Rectangle {
            width: 1
            height: 14
            anchors.verticalCenter: parent.verticalCenter
            color: Theme.color.menuBorder
        }
        IconButton {
            boxSize: 22
            iconSize: 12
            iconSource: "qrc:/ULinHub/icons/ui/flip-horizontal.svg"
            iconColor: Theme.color.iconButtonText
            hoverBackground: bar.hoverBg
            tooltip: qsTrId("image_flip_h")
            onClicked: bar.flipHorizontal()
        }
        IconButton {
            boxSize: 22
            iconSize: 12
            iconSource: "qrc:/ULinHub/icons/ui/flip-vertical.svg"
            iconColor: Theme.color.iconButtonText
            hoverBackground: bar.hoverBg
            tooltip: qsTrId("image_flip_v")
            onClicked: bar.flipVertical()
        }
        Rectangle {
            width: 1
            height: 14
            anchors.verticalCenter: parent.verticalCenter
            color: Theme.color.menuBorder
        }
        IconButton {
            boxSize: 22
            iconSize: 12
            iconSource: "qrc:/ULinHub/icons/ui/fit-window.svg"
            iconColor: Theme.color.iconButtonText
            hoverBackground: bar.hoverBg
            tooltip: qsTrId("image_fit_window")
            onClicked: bar.fitWindow()
        }
        IconButton {
            boxSize: 22
            iconSize: 12
            iconSource: "qrc:/ULinHub/icons/ui/refresh.svg"
            iconColor: Theme.color.iconButtonText
            hoverBackground: bar.hoverBg
            tooltip: qsTrId("image_reset_all")
            onClicked: bar.reset()
        }
    }
}
