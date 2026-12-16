import QtQuick
import ULinHub 1.0

// 面板栏的文件浏览器 = 一个壳 + 四个按浏览方式分开的件。
// 壳只管两件事：把文件树根挂到当前工作区、按 FileBrowser 的状态把四种视图互斥地播出来。
// 派发规则（互斥）：图片 → 图片件；Office 有 PDF → 原版件；其余（含 Office 文本降级）→ 文本件。
Item {
    id: root

    readonly property bool viewing: FileBrowser.textMode || FileBrowser.imageMode   // 有文件在预览：此时隐藏目录树

    // 办公文档：类型与提取文本都有才算办公模式；PDF 字节就绪才走原版预览，否则降级成纯文本。
    readonly property bool officeMode: FileBrowser.officeKind.length > 0
        && FileBrowser.officeText.length > 0
    readonly property bool officePdfReady: officeMode && FileBrowser.officePdfBase64.length > 0

    // 面板内排版常量：UI 文案与代码两套字族，子件按属性接收——只在这里写死一次
    readonly property string uiFont: Theme.font.uiFamily
    readonly property string monoFont: Theme.font.monoFamily
    readonly property int monoSize: 12

    // 文件树根目录跟着当前工作区走；工作区还没就绪时由下面的 Timer 定时重试。
    function syncRoot() {
        if (Hub.currentWorkspacePath.length > 0)
            FileBrowser.openRoot(Hub.currentWorkspacePath)
    }

    Component.onCompleted: syncRoot()

    // 换会话时把文件树根切到新工作区
    Connections {
        target: Hub
        function onCurrentSessionChanged() { root.syncRoot() }
    }

    // 工作区路径未就绪时低频重试（syncRoot 只在路径非空时开根目录）
    Timer {
        interval: 300
        repeat: true
        running: FileBrowser.rootPath.length === 0
        onTriggered: root.syncRoot()
    }

    FileTreePane {
        anchors.fill: parent
        visible: !root.viewing
        uiFont: root.uiFont
        monoFont: root.monoFont
    }

    ImagePreviewPane {
        anchors.fill: parent
        visible: FileBrowser.imageMode
        uiFont: root.uiFont
        monoFont: root.monoFont
    }

    OfficePreviewPane {
        anchors.fill: parent
        visible: root.viewing && root.officeMode && root.officePdfReady
        uiFont: root.uiFont
        pdfReady: root.officePdfReady
    }

    TextPreviewPane {
        anchors.fill: parent
        visible: root.viewing && !FileBrowser.imageMode && (!root.officeMode || !root.officePdfReady)
        uiFont: root.uiFont
        monoFont: root.monoFont
        monoSize: root.monoSize
        officeMode: root.officeMode
        officePdfReady: root.officePdfReady
    }
}
