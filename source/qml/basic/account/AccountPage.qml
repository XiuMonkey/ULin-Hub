import QtQuick
import ULinHub 1.0
import "../../widgets"

// 账户管理：DeepSeek 官方账号。独立于设置页，由左下角头像打开。
Item {
    id: page
    implicitWidth: 632
    implicitHeight: 432

    Component.onCompleted: Hub.settings.refreshAccount()

    // 登录流程第一步：宿主给出授权 URL 后，用面板栏网页块打开官方登录页并收起本页。
    Connections {
        target: Hub.settings
        function onAccountAuthorizeRequested(url) {
            if (url.length > 0) {
                PanelBarDock.openUrl(url, qsTrId("account_login_title"))
                Hub.openPanelBar()
                Hub.settings.closeAccountPage()
            }
        }
    }

    Item {
        anchors.fill: parent

        Item {
            id: titleRow
            anchors.left: parent.left
            anchors.right: parent.right
            anchors.top: parent.top
            anchors.leftMargin: 20
            anchors.rightMargin: 20
            anchors.topMargin: 16
            implicitHeight: 32

            Text {
                anchors.left: parent.left
                anchors.verticalCenter: parent.verticalCenter
                text: qsTrId("account_manage")
                color: Theme.color.textPrimary
                font.family: Theme.font.uiFamily
                font.pixelSize: 15
                font.weight: Theme.font.weightBold
            }

            IconButton {
                anchors.right: parent.right
                anchors.verticalCenter: parent.verticalCenter
                boxSize: 28
                glyph: "✕"
                tooltip: qsTrId("common_close")
                onClicked: Hub.settings.closeAccountPage()
            }
        }

        Column {
            anchors.left: parent.left
            anchors.right: parent.right
            anchors.top: titleRow.bottom
            anchors.bottom: parent.bottom
            anchors.leftMargin: 20
            anchors.rightMargin: 20
            anchors.topMargin: 12
            anchors.bottomMargin: 20
            spacing: 12

            // 账号卡：头像（首字母圆形底）+ 名称 / 联系方式
            Row {
                width: parent.width
                spacing: 12

                Rectangle {
                    width: 52
                    height: 52
                    radius: 26
                    color: Theme.color.accent
                    Text {
                        anchors.centerIn: parent
                        text: (Hub.settings.account.name || "D").substring(0, 1)
                        color: Theme.color.textOnAccent
                        font.family: Theme.font.uiFamily
                        font.pixelSize: Theme.font.title
                        font.weight: Theme.font.weightBold
                    }
                }

                Column {
                    anchors.verticalCenter: parent.verticalCenter
                    spacing: 3
                    Text {
                        text: Hub.settings.account.signedIn
                            ? (Hub.settings.account.name || qsTrId("account_official_ds"))
                            : qsTrId("account_not_signed_in")
                        color: Theme.color.textPrimary
                        font.family: Theme.font.uiFamily
                        font.pixelSize: Theme.font.body
                    }
                    Text {
                        text: Hub.settings.account.signedIn
                            ? (Hub.settings.account.contact || qsTrId("account_connected"))
                            : qsTrId("account_login_usage_hint")
                        color: Theme.color.textSecondary
                        font.family: Theme.font.uiFamily
                        font.pixelSize: Theme.font.caption
                    }
                }
            }

            Rectangle { width: parent.width; height: 1; color: Theme.color.border }

            Text {
                width: parent.width
                text: qsTrId("account_official_ds")
                color: Theme.color.textPrimary
                font.family: Theme.font.uiFamily
                font.pixelSize: Theme.font.body
                font.weight: Theme.font.weightBold
            }

            // 余额与状态：有余额就显示余额；拿不到 / 未登录各给一条提示
            Text {
                width: parent.width
                visible: Hub.settings.account.balanceText.length > 0
                text: qsTrId("account_balance_fmt").arg(Hub.settings.account.balanceText)
                color: Theme.color.textPrimary
                font.family: Theme.font.uiFamily
                font.pixelSize: Theme.font.body
                wrapMode: Text.WordWrap
            }
            Text {
                width: parent.width
                visible: Hub.settings.account.bonusText.length > 0
                text: qsTrId("account_bonus_fmt").arg(Hub.settings.account.bonusText)
                color: Theme.color.textSecondary
                font.family: Theme.font.uiFamily
                font.pixelSize: Theme.font.caption
                wrapMode: Text.WordWrap
            }
            Text {
                width: parent.width
                visible: Hub.settings.account.signedIn && Hub.settings.account.balanceText.length === 0
                    && !Hub.settings.account.busy
                text: qsTrId("account_balance_unavailable")
                color: Theme.color.textTertiary
                font.family: Theme.font.uiFamily
                font.pixelSize: Theme.font.caption
            }
            Text {
                width: parent.width
                visible: !Hub.settings.account.signedIn
                text: qsTrId("account_not_logged_in")
                color: Theme.color.textSecondary
                font.family: Theme.font.uiFamily
                font.pixelSize: Theme.font.caption
                wrapMode: Text.WordWrap
            }

            // 登录 / 退出 / 刷新 / 取消登录：登录由宿主发起官方授权流程（见上面的 Connections）
            Row {
                spacing: 8
                ActionButton {
                    width: 116
                    height: 32
                    text: Hub.settings.account.signedIn ? qsTrId("account_sign_out") : qsTrId("account_sign_in")
                    visible: !Hub.settings.account.busy
                    onClicked: {
                        if (Hub.settings.account.signedIn)
                            Hub.settings.signOutAccount()
                        else
                            Hub.settings.startAccountSignIn()
                    }
                }
                ActionButton {
                    width: 72
                    height: 32
                    text: qsTrId("common_refresh")
                    variant: "ghost"
                    visible: !Hub.settings.account.busy
                    onClicked: Hub.settings.refreshAccount()
                }
                ActionButton {
                    width: 96
                    height: 32
                    text: qsTrId("account_cancel_login")
                    variant: "ghost"
                    visible: Hub.settings.account.attemptPhase.length > 0
                        && Hub.settings.account.attemptPhase !== "succeeded"
                        && Hub.settings.account.attemptPhase !== "failed"
                    onClicked: Hub.settings.cancelAccountSignIn()
                }
            }

            // 已登录才有：查看用量 / 充值都打开官方页面
            Row {
                spacing: 8
                visible: Hub.settings.account.signedIn
                ActionButton {
                    width: 104
                    height: 30
                    text: qsTrId("account_view_usage")
                    variant: "ghost"
                    onClicked: Hub.settings.openAccountUsage()
                }
                ActionButton {
                    width: 88
                    height: 30
                    text: qsTrId("account_top_up")
                    variant: "ghost"
                    onClicked: Hub.settings.openAccountTopUp()
                }
            }

            Text {
                width: parent.width
                visible: Hub.settings.account.error.length > 0
                text: Hub.settings.account.error
                color: Theme.color.danger
                font.family: Theme.font.uiFamily
                font.pixelSize: Theme.font.caption
                wrapMode: Text.WordWrap
            }
        }
    }
}
