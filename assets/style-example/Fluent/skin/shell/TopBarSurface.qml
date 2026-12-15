// Fluent · 顶栏面（覆盖内置 skin/shell/TopBarSurface.qml）
// 样张没有"顶栏卡片"：顶栏直接坐在背景上。
// 2026-12：底部那条 1px 发丝线也去掉（用户要求：顶栏不要边框），
// 顶栏现在既无底色也无描边，完全融进 Mica 背景，靠留白和下方内容自己分开。
// 要恢复分隔：在 holder 前加回一个 height: 1 / anchors.bottom / color: Theme.color.border 的 Rectangle，
// 并给 holder 补 anchors.bottomMargin: 1。
// shadow 由壳层传入（宽度动画期间关阴影），这里不再需要，保留入参以兼容绑定。
import QtQuick
import ULinHub 1.0

Item {
    id: root

    default property alias content: holder.data
    property bool shadow: true   // 兼容壳层绑定；本件不画阴影

    Item {
        id: holder
        anchors.fill: parent
    }
}
