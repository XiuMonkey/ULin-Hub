import QtQuick
import QtWebEngine
import ULinHub 1.0
import "../../../widgets"

// 办公文档：本机 Office/WPS 导出 PDF，PDF.js 渲染；失败则走下面的原始文本降级。
Item {
    id: pane

    property string uiFont: ""
    property bool pdfReady: false   // 面板壳告知 PDF 字节已就绪；未就绪时不注入
    property bool pdfRendered: false   // 本文件是否已把字节推给 viewer（换文件时复位）

    anchors.fill: parent
    anchors.margins: 8

    // PDF.js 的 viewer 页还在加载时 runJavaScript 会打空，所以未就绪就延后重试。
    function renderPdfIntoView() {
        if (!pdfReady || !pdfView)
            return
        if (pdfView.loading) {
            Qt.callLater(renderPdfIntoView)
            return
        }
        console.log("[OfficeViewer] render pdf bytes(base64)=", FileBrowser.officePdfBase64.length)
        pdfView.runJavaScript("renderPdf(" + JSON.stringify(FileBrowser.officePdfBase64) + ")")
        pdfRendered = true
    }

    // 字节可能比 viewer 页晚到（转换慢）；到货时 viewer 已加载好的话不会再触发 onLoadingChanged
    onPdfReadyChanged: if (pdfReady) Qt.callLater(renderPdfIntoView)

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
                font.family: pane.uiFont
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
                Qt.callLater(pane.renderPdfIntoView)
        }
    }

    Connections {
        target: FileBrowser
        function onFileChanged() {
            pane.pdfRendered = false
            Qt.callLater(pane.renderPdfIntoView)
        }
    }
}
