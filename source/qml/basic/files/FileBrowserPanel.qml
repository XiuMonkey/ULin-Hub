import QtQuick
import QtQuick.Controls.Basic
import QtWebEngine
import ULinHub 1.0
import "../../widgets"

// 面板栏文件浏览：JetBrains 风格。
// 大文件连续滚动：已加载块首尾相接，滚到边缘时按块前后补载（见 chunks / ensureWindow）。
Item {
    id: page

    readonly property bool viewing: FileBrowser.textMode || FileBrowser.imageMode   // 有文件在预览：此时隐藏目录树
    readonly property int rowHeight: 28
    readonly property string uiFont: "Microsoft YaHei UI"
    readonly property string monoFont: "JetBrains Mono"
    readonly property int monoSize: 12

    // 横向滚动的真实内容宽：等宽字体按字号折算每字符宽，中文与全角符号按双宽记。
    // 取已加载块里最宽那块的列数 —— 不按整文件算，滚动补块时只做一次线性扫描。
    readonly property real charAdvance: Math.max(1, page.monoSize * 0.62)
    readonly property int codeWidth: {
        var cols = 0
        for (var i = 0; i < chunks.length; ++i)
            cols = Math.max(cols, chunks[i].cols)
        return Math.ceil(70 + cols * page.charAdvance + 12)
    }

    property var chunks: []       // 已加载的连续块，每块含文本、行号起点、最宽列数与高亮 HTML
    property int firstChunk: 0    // 窗口首块下标（往上滚时变小）
    property int lastChunk: -1    // 窗口末块下标（往下滚时变大）
    property bool windowBusy: false   // 补载重入锁：contentY 变化很密，防止同一轮反复补块
    property bool pdfRendered: false  // PDF 字节是否已推给 viewer（换文件时复位）

    // 扩展名 → 语法高亮语言名（交给 Hub.highlightCode；未知扩展名原样返回）
    function languageOf(name) {
        var i = name.lastIndexOf(".")
        if (i < 0)
            return ""
        var ext = name.substring(i + 1).toLowerCase()
        if (ext === "js" || ext === "jsx" || ext === "mjs" || ext === "cjs") return "javascript"
        if (ext === "ts" || ext === "tsx") return "typescript"
        if (ext === "py") return "python"
        if (ext === "c" || ext === "h") return "c"
        if (ext === "cpp" || ext === "cc" || ext === "cxx" || ext === "hpp" || ext === "hh") return "cpp"
        if (ext === "cs") return "csharp"
        if (ext === "rs") return "rust"
        if (ext === "go") return "go"
        if (ext === "java") return "java"
        if (ext === "kt" || ext === "kts") return "kotlin"
        if (ext === "swift") return "swift"
        if (ext === "json" || ext === "json5") return "json"
        if (ext === "yaml" || ext === "yml") return "yaml"
        if (ext === "toml") return "toml"
        if (ext === "xml" || ext === "qrc" || ext === "ui") return "xml"
        if (ext === "html" || ext === "htm") return "html"
        if (ext === "css" || ext === "scss" || ext === "less") return "css"
        if (ext === "qml") return "qml"
        if (ext === "sh" || ext === "bash" || ext === "zsh" || ext === "ps1") return "bash"
        if (ext === "md" || ext === "markdown") return "markdown"
        if (ext === "sql") return "sql"
        return ext
    }

    readonly property string language: page.languageOf(FileBrowser.fileName)

    // 办公文档：类型与提取文本都有才算办公模式；PDF 字节就绪才走原版预览，否则降级成纯文本。
    readonly property bool officeMode: FileBrowser.officeKind.length > 0
        && FileBrowser.officeText.length > 0
    readonly property string officeKind: FileBrowser.officeKind
    readonly property bool officePdfReady: officeMode && FileBrowser.officePdfBase64.length > 0

    // PDF.js 的 viewer 页还在加载时 runJavaScript 会打空，所以未就绪就延后重试。
    function renderPdfIntoView() {
        if (!page.officePdfReady || !pdfView)
            return
        if (pdfView.loading) {
            Qt.callLater(page.renderPdfIntoView)
            return
        }
        console.log("[OfficeViewer] render pdf bytes(base64)=", FileBrowser.officePdfBase64.length)
        pdfView.runJavaScript("renderPdf(" + JSON.stringify(FileBrowser.officePdfBase64) + ")")
        page.pdfRendered = true
    }

    function htmlFor(text) {
        var dark = Theme.isDark
        if (!text || text.length === 0)
            return ""
        var html = Hub.highlightCode(page.language, text)
        return html.length > 0 ? html : text
    }

    // 读一块：文本 + 行号起点 + 最宽列数 + 高亮 HTML；rich 表示高亮结果自带 <pre>（否则按纯文本给 TextEdit）。
    function makeChunk(index) {
        var text = FileBrowser.readPage(index)
        var html = page.htmlFor(text)
        var cols = 0
        var lines = text.split("\n")
        for (var i = 0; i < lines.length; ++i) {
            var width = 0
            for (var j = 0; j < lines[i].length; ++j) {
                var code = lines[i].charCodeAt(j)
                width += (code > 0x2E7F && code < 0xFF61) ? 2 : 1
            }
            if (width > cols)
                cols = width
        }
        return {
            "index": index,
            "startLine": FileBrowser.pageStartLineAt(index),
            "lineCount": FileBrowser.pageLineCountAt(index),
            "cols": cols,
            "text": text,
            "html": html,
            "rich": html.indexOf("<pre") >= 0
        }
    }

    // 从头装窗口：初始只装前 3 块，其余等滚到底再补。
    function rebuild() {
        if (!FileBrowser.textMode || FileBrowser.pageCount <= 0) {
            chunks = []
            firstChunk = 0
            lastChunk = -1
            return
        }
        var out = []
        var end = Math.min(2, FileBrowser.pageCount)
        for (var i = 0; i < end; ++i)
            out.push(makeChunk(i))
        chunks = out
        firstChunk = 0
        lastChunk = Math.max(0, end - 1)
        Qt.callLater(function () { editorList.contentY = 0 })
    }

    // 向下补块：追加到窗口尾部（连续滚到底时触发）。
    function appendMore() {
        if (windowBusy || !FileBrowser.textMode)
            return
        if (lastChunk + 1 >= FileBrowser.pageCount)
            return
        windowBusy = true
        var out = chunks.slice()
        var end = Math.min(lastChunk + 3, FileBrowser.pageCount - 1)
        for (var i = lastChunk + 1; i <= end; ++i)
            out.push(makeChunk(i))
        chunks = out
        lastChunk = end
        windowBusy = false
    }

    // 向上补块：插到窗口头部，并按内容高度差回补 contentY（否则视口会跳）。
    function prependMore() {
        if (windowBusy || !FileBrowser.textMode || firstChunk <= 0)
            return
        windowBusy = true
        var oldHeight = editorList.contentHeight
        var out = []
        var start = Math.max(0, firstChunk - 2)
        for (var i = start; i < firstChunk; ++i)
            out.push(makeChunk(i))
        out = out.concat(chunks)
        chunks = out
        firstChunk = start
        windowBusy = false
        Qt.callLater(function () {
            editorList.contentY = Math.max(0, editorList.contentY + (editorList.contentHeight - oldHeight))
        })
    }

    // 滚动靠近边缘时补载：底部 1200px 内补后块，顶部 600px 内补前块。
    function ensureWindow() {
        if (editorList.contentHeight <= editorList.height + 100)
            return
        if (editorList.contentY + editorList.height > editorList.contentHeight - 1200)
            appendMore()
        if (editorList.contentY < 600)
            prependMore()
    }

    // 文件树根目录跟着当前工作区走；工作区还没就绪时由下面的 Timer 定时重试。
    function syncRoot() {
        if (Hub.currentWorkspacePath.length > 0)
            FileBrowser.openRoot(Hub.currentWorkspacePath)
    }

    // 进入预览重建窗口；退出预览清空块，回到目录树
    onViewingChanged: {
        if (viewing) {
            rebuild()
        } else {
            chunks = []
            firstChunk = 0
            lastChunk = -1
        }
    }

    Component.onCompleted: syncRoot()

    // 换会话时把文件树根切到新工作区
    Connections {
        target: Hub
        function onCurrentSessionChanged() { page.syncRoot() }
    }

    // 打开新文件时窗口为空就重建；换图片时把上一张的旋转/缩放复位
    Connections {
        target: FileBrowser
        function onFileChanged() {
            if (FileBrowser.textMode && page.chunks.length === 0)
                page.rebuild()
            if (FileBrowser.imageMode)
                imagePane.resetView()
        }
        function onCurrentPathChanged() {
            pathInput.text = FileBrowser.currentPath
        }
    }

    // 工作区路径未就绪时低频重试（syncRoot 只在路径非空时开根目录）
    Timer {
        interval: 300
        repeat: true
        running: FileBrowser.rootPath.length === 0
        onTriggered: page.syncRoot()
    }

    // 目录树
    Item {
        anchors.fill: parent
        anchors.margins: 8
        visible: !page.viewing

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
                        font.family: page.monoFont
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
                        font.family: page.monoFont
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
                height: page.rowHeight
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
                        font.family: page.uiFont
                        font.pixelSize: Theme.font.caption
                        elide: Text.ElideRight
                    }
                    Text {
                        visible: !treeRow.modelData.isDir && treeRow.modelData.sizeText.length > 0
                        anchors.verticalCenter: parent.verticalCenter
                        text: treeRow.modelData.sizeText
                        color: Theme.color.textTertiary
                        font.family: page.monoFont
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
                font.family: page.uiFont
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
                font.family: page.uiFont
                font.pixelSize: Theme.font.small
                elide: Text.ElideRight
                width: parent.width
            }
        }
    }

    // 办公文档：本机 Office/WPS 导出 PDF，PDF.js 渲染；失败则走下面的原始文本降级。
    Item {
        anchors.fill: parent
        anchors.margins: 8
        visible: page.viewing && page.officeMode && page.officePdfReady

        // 页签条：返回目录 + 文件名 / PDF 预览
        Rectangle {
            id: pdfTabBar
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
                anchors.rightMargin: 6
                spacing: 6

                ActionButton {
                    width: 24
                    height: 24
                    anchors.verticalCenter: parent.verticalCenter
                    text: "‹"
                    variant: "ghost"
                    onClicked: FileBrowser.closeFile()
                }
                Text {
                    width: parent.width - 44
                    anchors.verticalCenter: parent.verticalCenter
                    text: FileBrowser.fileName + "  ·  PDF 预览"
                    color: Theme.color.textPrimary
                    font.family: page.uiFont
                    font.pixelSize: Theme.font.caption
                    elide: Text.ElideRight
                }
            }
        }

        // PDF.js 查看器：页面就绪后再注入 PDF 字节（见 renderPdfIntoView）
        WebEngineView {
            id: pdfView
            anchors.left: parent.left
            anchors.right: parent.right
            anchors.top: pdfTabBar.bottom
            anchors.bottom: parent.bottom
            anchors.topMargin: 6
            backgroundColor: Theme.color.dockBg || Theme.color.panelBg
            url: FileBrowser.officeViewerUrl + "viewer.html"

            onLoadingChanged: (request) => {
                console.log("[OfficeViewer] load status=", request.status, "url=", request.url, "error=", request.errorString)
                if (request.status === WebEngineView.LoadSucceededStatus)
                    Qt.callLater(page.renderPdfIntoView)
            }
        }

        Connections {
            target: FileBrowser
            function onFileChanged() {
                page.pdfRendered = false
                Qt.callLater(page.renderPdfIntoView)
            }
        }
    }

    // 图片预览：服务端只给一条 file:// 地址，缩放 / 旋转 / 翻转 / 平移全在 QML 侧做。
    // 旋转只走 90° 整档，所以外接框永远是"宽高互换"，不需要为任意角度算包围盒。
    Item {
        id: imagePane
        anchors.fill: parent
        anchors.margins: 8
        visible: FileBrowser.imageMode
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
        // 调用方必须写 imagePane.capsuleHoverBg —— 本对象不是本组件的根对象（根是 page），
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
                    font.family: page.uiFont
                    font.pixelSize: Theme.font.caption
                    elide: Text.ElideMiddle
                }
                Text {
                    width: 76
                    anchors.verticalCenter: parent.verticalCenter
                    visible: imagePane.naturalWidth > 0
                    text: imagePane.naturalWidth + " × " + imagePane.naturalHeight
                    color: Theme.color.textTertiary
                    font.family: page.monoFont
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
                width: Math.max(0, imagePane.naturalWidth * imagePane.zoom)
                height: Math.max(0, imagePane.naturalHeight * imagePane.zoom)
                x: (viewport.width - width) / 2 + imagePane.panX
                y: (viewport.height - height) / 2 + imagePane.panY
                visible: imagePane.naturalWidth > 0 && imagePane.naturalHeight > 0

                transform: [
                    Rotation {
                        origin.x: canvas.width / 2
                        origin.y: canvas.height / 2
                        angle: imagePane.turn * 90
                    },
                    Scale {
                        origin.x: canvas.width / 2
                        origin.y: canvas.height / 2
                        xScale: imagePane.flipH ? -1 : 1
                        yScale: imagePane.flipV ? -1 : 1
                    }
                ]

                // 静态格式走 Image；gif 单独用 AnimatedImage 才有逐帧动画
                Image {
                    id: stillImage
                    anchors.fill: parent
                    visible: !imagePane.isGif
                    source: imagePane.isGif ? "" : FileBrowser.imageUrl
                    asynchronous: true
                    smooth: true
                    mipmap: true   // 缩小时逐级采样，避免网格状摩尔纹
                    fillMode: Image.PreserveAspectFit
                }
                AnimatedImage {
                    id: animatedImage
                    anchors.fill: parent
                    visible: imagePane.isGif
                    source: imagePane.isGif ? FileBrowser.imageUrl : ""
                    playing: visible
                    smooth: true
                    fillMode: AnimatedImage.PreserveAspectFit
                }
            }

            Text {
                anchors.centerIn: parent
                visible: !imagePane.isGif && stillImage.status === Image.Loading
                text: "正在解码…"
                color: Theme.color.textTertiary
                font.family: page.uiFont
                font.pixelSize: Theme.font.caption
            }
            Text {
                anchors.centerIn: parent
                width: parent.width - 32
                visible: !imagePane.isGif && stillImage.status === Image.Error
                text: "无法解码这张图片，可能是格式不受支持或文件已损坏"
                color: Theme.color.danger
                font.family: page.uiFont
                font.pixelSize: Theme.font.small
                horizontalAlignment: Text.AlignHCenter
                wrapMode: Text.WordWrap
            }

            MouseArea {
                id: imageMouse
                anchors.fill: parent
                hoverEnabled: true
                cursorShape: imagePane.canPan
                    ? (pressed ? Qt.ClosedHandCursor : Qt.OpenHandCursor)
                    : Qt.ArrowCursor

                property real pressX: 0
                property real pressY: 0
                property real pressPanX: 0
                property real pressPanY: 0

                onPressed: (mouse) => {
                    pressX = mouse.x
                    pressY = mouse.y
                    pressPanX = imagePane.panX
                    pressPanY = imagePane.panY
                }
                onPositionChanged: (mouse) => {
                    if (!pressed)
                        return
                    imagePane.panX = pressPanX + (mouse.x - pressX)
                    imagePane.panY = pressPanY + (mouse.y - pressY)
                    imagePane.clampPan()
                }
                onDoubleClicked: imagePane.fitMode ? imagePane.actualSize() : imagePane.fitToWindow()
                onWheel: (wheel) => {   // 每 120 单位一格 ≈ 20%，以光标为锚点
                    imagePane.zoomBy(Math.pow(1.2, wheel.angleDelta.y / 120), wheel.x, wheel.y)
                    wheel.accepted = true
                }
            }

            // 半透明胶囊：缩放 / 旋转 / 翻转 / 适应窗口 / 还原都收在这一条里。
            // 底色取 menuBg 再压到 86%，压在照片上仍能看清图标，也不完全挡住下面的图。
            Rectangle {
                id: capsule
                anchors.horizontalCenter: parent.horizontalCenter
                anchors.bottom: parent.bottom
                anchors.bottomMargin: 10
                width: capsuleRow.width + 10
                height: 28
                radius: height / 2
                color: Qt.rgba(Theme.color.menuBg.r, Theme.color.menuBg.g, Theme.color.menuBg.b, 0.86)
                border.width: 1
                border.color: Theme.color.menuBorder
                visible: imagePane.naturalWidth > 0

                Row {
                    id: capsuleRow
                    anchors.centerIn: parent
                    spacing: 0

                    IconButton {
                        boxSize: 22
                        iconSize: 12
                        iconSource: "qrc:/ULinHub/icons/ui/zoom-out.svg"
                        iconColor: Theme.color.iconButtonText
                        hoverBackground: imagePane.capsuleHoverBg
                        tooltip: "缩小"
                        onClicked: imagePane.zoomBy(1 / 1.25)
                    }
                    Item {   // 百分比：点一下回到 100%
                        width: 38
                        height: 22
                        Text {
                            anchors.centerIn: parent
                            text: Math.round(imagePane.zoom * 100) + "%"
                            color: Theme.color.textSecondary
                            font.family: page.monoFont
                            font.pixelSize: Theme.font.small
                        }
                        MouseArea {
                            id: percentMouse
                            anchors.fill: parent
                            hoverEnabled: true
                            cursorShape: Qt.PointingHandCursor
                            onClicked: imagePane.actualSize()
                        }
                        AppToolTip {
                            text: "点击回到 100%"
                            visible: percentMouse.containsMouse
                        }
                    }
                    IconButton {
                        boxSize: 22
                        iconSize: 12
                        iconSource: "qrc:/ULinHub/icons/ui/zoom-in.svg"
                        iconColor: Theme.color.iconButtonText
                        hoverBackground: imagePane.capsuleHoverBg
                        tooltip: "放大"
                        onClicked: imagePane.zoomBy(1.25)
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
                        hoverBackground: imagePane.capsuleHoverBg
                        tooltip: "向左旋转 90°"
                        onClicked: imagePane.rotateBy(-1)
                    }
                    IconButton {
                        boxSize: 22
                        iconSize: 12
                        iconSource: "qrc:/ULinHub/icons/ui/rotate-right.svg"
                        iconColor: Theme.color.iconButtonText
                        hoverBackground: imagePane.capsuleHoverBg
                        tooltip: "向右旋转 90°"
                        onClicked: imagePane.rotateBy(1)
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
                        hoverBackground: imagePane.capsuleHoverBg
                        tooltip: "水平翻转"
                        onClicked: imagePane.flipH = !imagePane.flipH
                    }
                    IconButton {
                        boxSize: 22
                        iconSize: 12
                        iconSource: "qrc:/ULinHub/icons/ui/flip-vertical.svg"
                        iconColor: Theme.color.iconButtonText
                        hoverBackground: imagePane.capsuleHoverBg
                        tooltip: "垂直翻转"
                        onClicked: imagePane.flipV = !imagePane.flipV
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
                        hoverBackground: imagePane.capsuleHoverBg
                        tooltip: "适应窗口（双击图片同效）"
                        onClicked: imagePane.fitToWindow()
                    }
                    IconButton {
                        boxSize: 22
                        iconSize: 12
                        iconSource: "qrc:/ULinHub/icons/ui/refresh.svg"
                        iconColor: Theme.color.iconButtonText
                        hoverBackground: imagePane.capsuleHoverBg
                        tooltip: "还原旋转、翻转与缩放"
                        onClicked: imagePane.resetView()
                    }
                }
            }
        }
    }

    // 代码预览
    Item {
        anchors.fill: parent
        anchors.margins: 8
        visible: page.viewing && !FileBrowser.imageMode && (!page.officeMode || !page.officePdfReady)

        // 页签条：返回 / 文件名 / 复制当前窗口内已加载的块
        Rectangle {
            id: editorTabBar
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
                anchors.rightMargin: 4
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
                    name: "file"
                    size: 14
                    color: Theme.color.accent
                }
                Text {
                    width: parent.width - 80
                    anchors.verticalCenter: parent.verticalCenter
                    text: FileBrowser.fileName
                    color: Theme.color.textPrimary
                    font.family: page.monoFont
                    font.pixelSize: Theme.font.caption
                    elide: Text.ElideRight
                }
                ActionButton {
                    width: 38
                    height: 24
                    anchors.verticalCenter: parent.verticalCenter
                    text: "复制"
                    variant: "ghost"
                    onClicked: {
                        var all = ""
                        for (var i = 0; i < page.chunks.length; ++i)
                            all += page.chunks[i].text
                        codeClip.text = all
                        codeClip.selectAll()
                        codeClip.copy()
                    }
                }
            }
        }

        // 原版预览不可用时的降级提示：下方直接显示提取的纯文本
        Rectangle {
            id: fallbackBanner
            anchors.left: parent.left
            anchors.right: parent.right
            anchors.top: editorTabBar.bottom
            anchors.topMargin: 4
            height: visible ? Math.max(38, fallbackText.implicitHeight + 14) : 0
            visible: page.officeMode && !page.officePdfReady
            radius: 4
            color: Theme.color.inputBg
            border.width: 1
            border.color: Theme.color.border

            Text {
                id: fallbackText
                width: parent.width - 16
                anchors.left: parent.left
                anchors.leftMargin: 8
                anchors.verticalCenter: parent.verticalCenter
                text: FileBrowser.officeConverting
                    ? "正在准备 Office 原版预览…\n转换完成前先显示提取的文本。"
                    : ("原版预览不可用\n"
                        + (FileBrowser.officeError.length > 0
                            ? FileBrowser.officeError : "未检测到可用的 Office/WPS")
                        + "。以下显示提取的纯文本。")
                color: Theme.color.textSecondary
                font.family: page.uiFont
                font.pixelSize: Theme.font.small
                wrapMode: Text.WordWrap
            }
        }

        // 代码区：横向 Flickable 包 ListView，按块虚拟化（只装窗口内那几块）
        Rectangle {
            id: editorBody
            anchors.left: parent.left
            anchors.right: parent.right
            anchors.top: fallbackBanner.bottom
            anchors.bottom: editorStatus.top
            anchors.topMargin: 6
            radius: 5
            color: Theme.color.codeBlockBg || Theme.color.inputBg
            border.width: 1
            border.color: Theme.color.border
            clip: true

            Flickable {
                id: hflick
                anchors.fill: parent
                contentWidth: editorList.width
                contentHeight: height
                flickableDirection: Flickable.HorizontalFlick
                boundsBehavior: Flickable.StopAtBounds
                clip: true
                ScrollBar.horizontal: AppScrollBar {
                    policy: hflick.contentWidth > hflick.width ? ScrollBar.AlwaysOn : ScrollBar.AlwaysOff
                }
                ScrollBar.vertical: AppScrollBar { }

                // 块列表：数据是 page.chunks，chunks 变即整表重绑
                ListView {
                    id: editorList
                    width: Math.max(hflick.width, page.codeWidth)
                    height: hflick.height
                    clip: true
                    model: page.chunks
                    spacing: 0
                    cacheBuffer: 2400

                    onContentYChanged: page.ensureWindow()
                    onMovementEnded: page.ensureWindow()

                    delegate: Item {
                        id: chunkItem
                        required property var modelData
                        width: editorList.width
                        height: Math.max(gutterText.implicitHeight, codeText.implicitHeight) + 8

                        Row {
                            anchors.left: parent.left
                            anchors.right: parent.right
                            anchors.top: parent.top
                            anchors.topMargin: 4

                            Text {   // 行号列：整块的行号一次拼成单个多行文本，省掉每行一个 item
                                id: gutterText
                                width: 50
                                rightPadding: 8
                                horizontalAlignment: Text.AlignRight
                                text: {
                                    var s = ""
                                    for (var i = 0; i < chunkItem.modelData.lineCount; ++i)
                                        s += (i === 0 ? "" : "\n") + (chunkItem.modelData.startLine + i + 1)
                                    return s
                                }
                                color: Theme.color.textTertiary
                                font.family: page.monoFont
                                font.pixelSize: page.monoSize
                            }

                            // 代码文本：高亮 HTML + 不折行，横向平移由外层 hflick 承担
                            TextEdit {
                                id: codeText
                                width: Math.max(10, chunkItem.width - gutterText.width - 12)
                                text: page.htmlFor(chunkItem.modelData.text)
                                textFormat: TextEdit.RichText
                                readOnly: true
                                selectByMouse: true
                                wrapMode: TextEdit.NoWrap
                                color: Theme.color.textPrimary
                                selectionColor: Theme.color.selectionBg
                                selectedTextColor: Theme.color.textPrimary
                                font.family: page.monoFont
                                font.pixelSize: page.monoSize
                            }
                        }
                    }
                }
            }
        }

        // 底部状态：语言 / 总行数 / 编码，右侧文件名
        Rectangle {
            id: editorStatus
            anchors.left: parent.left
            anchors.right: parent.right
            anchors.bottom: parent.bottom
            height: 22
            color: "transparent"

            Text {
                anchors.left: parent.left
                anchors.verticalCenter: parent.verticalCenter
                text: {
                    var lang = page.language.length > 0 ? page.language + "  ·  " : ""
                    return lang + FileBrowser.totalLines + " 行  ·  UTF-8"
                }
                color: Theme.color.textTertiary
                font.family: page.monoFont
                font.pixelSize: Theme.font.small
            }
            Text {
                anchors.right: parent.right
                anchors.verticalCenter: parent.verticalCenter
                text: FileBrowser.fileName
                color: Theme.color.textTertiary
                font.family: page.monoFont
                font.pixelSize: Theme.font.small
                elide: Text.ElideRight
            }
        }
    }

    TextEdit {   // 隐藏的剪贴板中转：只有 TextEdit 能 selectAll + copy
        id: codeClip
        visible: false
        readOnly: true
    }
}
