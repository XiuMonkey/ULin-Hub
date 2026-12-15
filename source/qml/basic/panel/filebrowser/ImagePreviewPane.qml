import QtQuick
import ULinHub 1.0
import "../../../widgets"

// 图片预览：服务端只给一条 file:// 地址，缩放 / 旋转 / 翻转 / 平移全在 QML 侧做。
// 旋转只走 90° 整档，所以外接框永远是"宽高互换"，不需要为任意角度算包围盒。
Item {
    id: preview

    property string uiFont: ""
    property string monoFont: ""

    anchors.fill: parent
    anchors.margins: 8
    clip: true

    readonly property bool isGif: FileBrowser.imageUrl.toLowerCase().endsWith(".gif")
    readonly property real naturalWidth: isGif ? animatedImage.implicitWidth : stillImage.implicitWidth
    readonly property real naturalHeight: isGif ? animatedImage.implicitHeight : stillImage.implicitHeight

    // 旋转 90/270 后宽高互换：居中、限位、适应窗口都按这个框算
    readonly property size boxSize: (turn % 2 === 0)
        ? Qt.size(naturalWidth, naturalHeight)
        : Qt.size(naturalHeight, naturalWidth)

    property int turn: 0          // 0..3，每档 90°
    property bool flipH: false
    property bool flipV: false
    property bool fitMode: true   // 跟随窗口自适应；手动缩放过就是 false
    property real manualZoom: 1
    property real panX: 0
    property real panY: 0

    // 胶囊里按钮的悬停底：胶囊本身半透明，实心悬停块会像贴纸，改用一层薄纱。
    // 调用方必须写 preview.capsuleHoverBg —— 本对象不是本组件的根对象（根是 page），
    // 属性不在 QML 的作用域链上，裸写会 ReferenceError，绑定失效后 hoverBackground 退回类型默认值（纯黑）。
    readonly property color capsuleHoverBg: Theme.isDark
        ? Qt.rgba(1, 1, 1, 0.14) : Qt.rgba(0, 0, 0, 0.06)

    readonly property real minZoom: 0.05
    readonly property real maxZoom: 16
    readonly property real fitZoom: {
        if (boxSize.width <= 0 || boxSize.height <= 0 || viewport.width <= 0 || viewport.height <= 0)
            return 1

        // 小图不放大（1:1 就是它最清楚的状态），大图缩到装得下
        return Math.min(viewport.width / boxSize.width, viewport.height / boxSize.height, 1)
    }
    readonly property real zoom: Math.max(minZoom, Math.min(maxZoom, fitMode ? fitZoom : manualZoom))
    readonly property bool canPan: boxSize.width * zoom > viewport.width + 0.5
        || boxSize.height * zoom > viewport.height + 0.5

    // 平移不能把图拖出画布：留白最多到"图边缘贴住画布边"
    function clampPan() {
        var maxX = Math.max(0, (boxSize.width * zoom - viewport.width) / 2)
        var maxY = Math.max(0, (boxSize.height * zoom - viewport.height) / 2)
        panX = Math.max(-maxX, Math.min(maxX, panX))
        panY = Math.max(-maxY, Math.min(maxY, panY))
    }

    // 缩放到 z 且让视口坐标 (cx, cy) 下那一点保持不动（滚轮缩放的手感来源）
    function zoomTo(target, cx, cy) {
        var z = Math.max(minZoom, Math.min(maxZoom, target))
        var vw = viewport.width
        var vh = viewport.height
        var px = (cx - vw / 2 - panX) / zoom   // 光标下的图片坐标（相对图心、未缩放）
        var py = (cy - vh / 2 - panY) / zoom
        fitMode = false
        manualZoom = z
        panX = cx - vw / 2 - px * z
        panY = cy - vh / 2 - py * z
        clampPan()
    }

    function zoomBy(factor, cx, cy) {
        zoomTo(zoom * factor, cx === undefined ? viewport.width / 2 : cx,
            cy === undefined ? viewport.height / 2 : cy)
    }

    function fitToWindow() {
        fitMode = true
        panX = 0
        panY = 0
    }

    function actualSize() {
        fitMode = false
        manualZoom = 1
        panX = 0
        panY = 0
        clampPan()
    }

    function rotateBy(step) {
        turn = (turn + step + 4) % 4
        panX = 0
        panY = 0
        clampPan()
    }

    function resetView() {
        turn = 0
        flipH = false
        flipV = false
        fitMode = true
        manualZoom = 1
        panX = 0
        panY = 0
    }

    // 换一张图就回到"适应窗口、不转不翻"：上一张的姿态留着会让人以为新图本身是歪的
    Connections {
        target: FileBrowser
        function onFileChanged() {
            if (FileBrowser.imageMode)
                preview.resetView()
        }
    }

    // 页签条：返回目录 / 文件名 / 原始像素尺寸
    Rectangle {
        id: imageTabBar
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.top: parent.top
        height: 32
        radius: 5
        color: Theme.color.dockBg || Theme.color.panelBg
        border.width: 1
        border.color: Theme.color.border

        Row {
            anchors.fill: parent
            anchors.leftMargin: 6
            anchors.rightMargin: 8
            spacing: 6

            ActionButton {
                width: 24
                height: 24
                anchors.verticalCenter: parent.verticalCenter
                text: "‹"
                variant: "ghost"
                onClicked: FileBrowser.closeFile()
            }
            LineIcon {
                anchors.verticalCenter: parent.verticalCenter
                name: "file-image"
                size: 14
                color: Theme.color.accent
            }
            Text {
                width: parent.width - 132
                anchors.verticalCenter: parent.verticalCenter
                text: FileBrowser.fileName
                color: Theme.color.textPrimary
                font.family: preview.uiFont
                font.pixelSize: Theme.font.caption
                elide: Text.ElideMiddle
            }
            Text {
                width: 76
                anchors.verticalCenter: parent.verticalCenter
                visible: preview.naturalWidth > 0
                text: preview.naturalWidth + " × " + preview.naturalHeight
                color: Theme.color.textTertiary
                font.family: preview.monoFont
                font.pixelSize: Theme.font.small
                horizontalAlignment: Text.AlignRight
                elide: Text.ElideRight
            }
        }
    }

    // 画布：背景 + 图 + 交互层
    Rectangle {
        id: viewport
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.top: imageTabBar.bottom
        anchors.bottom: parent.bottom
        anchors.topMargin: 6
        radius: 5
        color: Theme.color.codeBlockBg || Theme.color.inputBg
        border.width: 1
        border.color: Theme.color.border
        clip: true

        // 图本体：位置/尺寸都按"未旋转"框算，旋转与翻转交给 transform 绕中心做
        Item {
            id: canvas
            width: Math.max(0, preview.naturalWidth * preview.zoom)
            height: Math.max(0, preview.naturalHeight * preview.zoom)
            x: (viewport.width - width) / 2 + preview.panX
            y: (viewport.height - height) / 2 + preview.panY
            visible: preview.naturalWidth > 0 && preview.naturalHeight > 0

            transform: [
                Rotation {
                    origin.x: canvas.width / 2
                    origin.y: canvas.height / 2
                    angle: preview.turn * 90
                },
                Scale {
                    origin.x: canvas.width / 2
                    origin.y: canvas.height / 2
                    xScale: preview.flipH ? -1 : 1
                    yScale: preview.flipV ? -1 : 1
                }
            ]

            // 静态格式走 Image；gif 单独用 AnimatedImage 才有逐帧动画
            Image {
                id: stillImage
                anchors.fill: parent
                visible: !preview.isGif
                source: preview.isGif ? "" : FileBrowser.imageUrl
                asynchronous: true
                smooth: true
                mipmap: true   // 缩小时逐级采样，避免网格状摩尔纹
                fillMode: Image.PreserveAspectFit
            }
            AnimatedImage {
                id: animatedImage
                anchors.fill: parent
                visible: preview.isGif
                source: preview.isGif ? FileBrowser.imageUrl : ""
                playing: visible
                smooth: true
                fillMode: AnimatedImage.PreserveAspectFit
            }
        }

        Text {
            anchors.centerIn: parent
            visible: !preview.isGif && stillImage.status === Image.Loading
            text: qsTrId("image_decoding")
            color: Theme.color.textTertiary
            font.family: preview.uiFont
            font.pixelSize: Theme.font.caption
        }
        Text {
            anchors.centerIn: parent
            width: parent.width - 32
            visible: !preview.isGif && stillImage.status === Image.Error
            text: qsTrId("image_decode_failed")
            color: Theme.color.danger
            font.family: preview.uiFont
            font.pixelSize: Theme.font.small
            horizontalAlignment: Text.AlignHCenter
            wrapMode: Text.WordWrap
        }

        MouseArea {
            id: imageMouse
            anchors.fill: parent
            hoverEnabled: true
            cursorShape: preview.canPan
                ? (pressed ? Qt.ClosedHandCursor : Qt.OpenHandCursor)
                : Qt.ArrowCursor

            property real pressX: 0
            property real pressY: 0
            property real pressPanX: 0
            property real pressPanY: 0

            onPressed: (mouse) => {
                pressX = mouse.x
                pressY = mouse.y
                pressPanX = preview.panX
                pressPanY = preview.panY
            }
            onPositionChanged: (mouse) => {
                if (!pressed)
                    return
                preview.panX = pressPanX + (mouse.x - pressX)
                preview.panY = pressPanY + (mouse.y - pressY)
                preview.clampPan()
            }
            onDoubleClicked: preview.fitMode ? preview.actualSize() : preview.fitToWindow()
            onWheel: (wheel) => {   // 每 120 单位一格 ≈ 20%，以光标为锚点
                preview.zoomBy(Math.pow(1.2, wheel.angleDelta.y / 120), wheel.x, wheel.y)
                wheel.accepted = true
            }
        }

        ImageTransformBar {
            anchors.horizontalCenter: parent.horizontalCenter
            anchors.bottom: parent.bottom
            anchors.bottomMargin: 10
            visible: preview.naturalWidth > 0
            zoomPercent: Math.round(preview.zoom * 100)
            monoFont: preview.monoFont
            onZoomOut: preview.zoomBy(1 / 1.25)
            onZoomIn: preview.zoomBy(1.25)
            onResetZoom: preview.actualSize()
            onRotateLeft: preview.rotateBy(-1)
            onRotateRight: preview.rotateBy(1)
            onFlipHorizontal: preview.flipH = !preview.flipH
            onFlipVertical: preview.flipV = !preview.flipV
            onFitWindow: preview.fitToWindow()
            onReset: preview.resetView()
        }
    }
}
