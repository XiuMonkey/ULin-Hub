// 面板栏外框面（B 层可替换单元）：只画"面"，面板栏内容与几何都归 PanelBar。
// 默认保持浮起卡片；皮肤可以让它齐平（透明 + 发丝线）。
import QtQuick
import ULinHub 1.0
import "../../widgets"

Card {
    id: root

    property bool shadow: true

    radius: Theme.radius.panel
    padding: 0
    shadowEnabled: root.shadow
    color: Theme.color.panelBg
}
