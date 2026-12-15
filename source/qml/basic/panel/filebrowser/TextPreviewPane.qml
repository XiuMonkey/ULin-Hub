import QtQuick
import QtQuick.Controls.Basic
import ULinHub 1.0
import "../../../widgets"

// 文本与代码预览：按块虚拟化的连续滚动（chunks / ensureWindow）+ 行号列 + 语法高亮。
// 也兼作 Office 文本降级：原版预览不可用时顶部挂一条横幅，正文仍是提取出来的纯文本。
Item {
    id: preview

    // 字体族与字号由面板壳传入：面板内所有视图同一套字，改一处即全体生效
    property string uiFont: ""
    property string monoFont: ""
    property int monoSize: 12
    // Office 文本降级：类型与提取文本都有、但 PDF 字节还没就绪，顶部横幅说明原因
    property bool officeMode: false
    property bool officePdfReady: false

    anchors.fill: parent
    anchors.margins: 8

    // 横向滚动的真实内容宽：等宽字体按字号折算每字符宽，中文与全角符号按双宽记。
    // 取已加载块里最宽那块的列数 —— 不按整文件算，滚动补块时只做一次线性扫描。
    readonly property real charAdvance: Math.max(1, preview.monoSize * 0.62)
    readonly property int codeWidth: {
        var cols = 0
        for (var i = 0; i < chunks.length; ++i)
            cols = Math.max(cols, chunks[i].cols)
        return Math.ceil(70 + cols * preview.charAdvance + 12)
    }

    property var chunks: []       // 已加载的连续块，每块含文本、行号起点、最宽列数与高亮 HTML
    property int firstChunk: 0    // 窗口首块下标（往上滚时变小）
    property int lastChunk: -1    // 窗口末块下标（往下滚时变大）
    property bool windowBusy: false   // 补载重入锁：contentY 变化很密，防止同一轮反复补块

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

    readonly property string language: preview.languageOf(FileBrowser.fileName)

    function htmlFor(text) {
        if (!text || text.length === 0)
            return ""
        var html = Hub.highlightCode(preview.language, text)
        return html.length > 0 ? html : text
    }

    // 读一块：文本 + 行号起点 + 最宽列数 + 高亮 HTML；rich 表示高亮结果自带 <pre>（否则按纯文本给 TextEdit）。
    function makeChunk(index) {
        var text = FileBrowser.readPage(index)
        var html = preview.htmlFor(text)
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

    // 进入预览重建窗口；退出预览清空块，回到目录树
    onVisibleChanged: {
        if (visible) {
            rebuild()
        } else {
            chunks = []
            firstChunk = 0
            lastChunk = -1
        }
    }

    // 换文件时窗口为空就重建（FileBrowser 先置状态再发信号，两种顺序都要覆盖）
    Connections {
        target: FileBrowser
        function onFileChanged() {
            if (FileBrowser.textMode && preview.chunks.length === 0)
                preview.rebuild()
        }
    }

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
                font.family: preview.monoFont
                font.pixelSize: Theme.font.caption
                elide: Text.ElideRight
            }
            ActionButton {
                width: 38
                height: 24
                anchors.verticalCenter: parent.verticalCenter
                text: qsTrId("common_copy")
                variant: "ghost"
                onClicked: {
                    var all = ""
                    for (var i = 0; i < preview.chunks.length; ++i)
                        all += preview.chunks[i].text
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
        visible: preview.officeMode && !preview.officePdfReady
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
            font.family: preview.uiFont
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

            // 块列表：数据是 preview.chunks，chunks 变即整表重绑
            ListView {
                id: editorList
                width: Math.max(hflick.width, preview.codeWidth)
                height: hflick.height
                clip: true
                model: preview.chunks
                spacing: 0
                cacheBuffer: 2400

                onContentYChanged: preview.ensureWindow()
                onMovementEnded: preview.ensureWindow()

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
                            font.family: preview.monoFont
                            font.pixelSize: preview.monoSize
                        }

                        // 代码文本：高亮 HTML + 不折行，横向平移由外层 hflick 承担
                        TextEdit {
                            id: codeText
                            width: Math.max(10, chunkItem.width - gutterText.width - 12)
                            text: preview.htmlFor(chunkItem.modelData.text)
                            textFormat: TextEdit.RichText
                            readOnly: true
                            selectByMouse: true
                            wrapMode: TextEdit.NoWrap
                            color: Theme.color.textPrimary
                            selectionColor: Theme.color.selectionBg
                            selectedTextColor: Theme.color.textPrimary
                            font.family: preview.monoFont
                            font.pixelSize: preview.monoSize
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
                var lang = preview.language.length > 0 ? preview.language + "  ·  " : ""
                return lang + FileBrowser.totalLines + " 行  ·  UTF-8"
            }
            color: Theme.color.textTertiary
            font.family: preview.monoFont
            font.pixelSize: Theme.font.small
        }
        Text {
            anchors.right: parent.right
            anchors.verticalCenter: parent.verticalCenter
            text: FileBrowser.fileName
            color: Theme.color.textTertiary
            font.family: preview.monoFont
            font.pixelSize: Theme.font.small
            elide: Text.ElideRight
        }
    }

    TextEdit {   // 隐藏的剪贴板中转：只有 TextEdit 能 selectAll + copy
        id: codeClip
        visible: false
        readOnly: true
    }
}
