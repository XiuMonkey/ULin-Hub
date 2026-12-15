// ULin Core · 数据：本地设置/会话/工作目录的路径与恢复默认。
import QtQuick
import ULinHub 1.0
import "../../../widgets"

Item {
    id: page

    readonly property var cfg: Hub.settings.ulincoreBridge   // 自研内核配置桥：路径、状态与打开/恢复操作都从它来

    Column {
        anchors.fill: parent
        spacing: 8

        Text {
            text: qsTrId("ulincore_data")
            color: Theme.color.textPrimary
            font.family: Theme.font.uiFamily
            font.pixelSize: Theme.font.title
            font.weight: Theme.font.weightBold
        }

        Text {
            width: parent.width
            text: qsTrId("ulincore_data_hint")
            wrapMode: Text.WordWrap
            color: Theme.color.textSecondary
            font.family: Theme.font.uiFamily
            font.pixelSize: Theme.font.caption
        }

        Text {
            text: qsTrId("ulincore_settings_file")
            color: Theme.color.textSecondary
            font.family: Theme.font.uiFamily
            font.pixelSize: Theme.font.caption
        }
        Text {
            width: parent.width
            text: page.cfg.settingsPath
            wrapMode: Text.WrapAnywhere
            color: Theme.color.textPrimary
            font.family: Theme.font.monoFamily
            font.pixelSize: Theme.font.small
        }

        Text {
            text: qsTrId("ulincore_data_dir")
            color: Theme.color.textSecondary
            font.family: Theme.font.uiFamily
            font.pixelSize: Theme.font.caption
        }
        Text {
            width: parent.width
            text: page.cfg.dataDir
            wrapMode: Text.WrapAnywhere
            color: Theme.color.textPrimary
            font.family: Theme.font.monoFamily
            font.pixelSize: Theme.font.small
        }

        Text {
            width: parent.width
            text: qsTrId("ulincore_data_paths")
            wrapMode: Text.WordWrap
            color: Theme.color.textTertiary
            font.family: Theme.font.uiFamily
            font.pixelSize: Theme.font.caption
        }

        // 三个操作都直接调桥接，不经过本地草稿；反馈写回 cfg.status。
        Row {
            spacing: 8

            IconButton {
                label: qsTrId("ulincore_open_data_dir")
                onClicked: page.cfg.openDataDir()
            }

            IconButton {
                label: qsTrId("ulincore_reload")
                onClicked: page.cfg.reload()
            }

            IconButton {
                label: qsTrId("ulincore_restore")
                onClicked: page.cfg.resetToDefaults()
            }
        }

        Text {
            text: page.cfg.status
            color: Theme.color.textSecondary
            font.family: Theme.font.uiFamily
            font.pixelSize: Theme.font.caption
        }
    }
}
