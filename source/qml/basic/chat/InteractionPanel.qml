// 提问 / 审批面板行为壳：数据与动作走 Hub，视觉由 skin/chat/InteractionPanel.qml 负责。

import QtQuick
import ULinHub 1.0
import "../../skin/chat" as Skin

Item {
    id: root

    readonly property bool activePanel: Hub.questionActive || Hub.approvalActive
    implicitHeight: view.implicitHeight

    Skin.InteractionPanel {
        id: view
        anchors.fill: parent
        activePanel: root.activePanel
        questionActive: Hub.questionActive
        approvalActive: Hub.approvalActive
        questions: Hub.questions
        approvalToolName: Hub.approvalToolName
        approvalReason: Hub.approvalReason
        answerSelections: Hub.answerSelections
        optionSelected: function(questionIndex, label) {
            return Hub.answerOptionSelected(questionIndex, label)
        }

        onOptionToggled: (questionIndex, label) => Hub.toggleAnswerOption(questionIndex, label)
        onCustomAnswerChanged: (questionIndex, text) => Hub.setAnswerCustom(questionIndex, text)
        onSubmitRequested: Hub.submitAnswerSelections()
        onApprovalResponded: (allow) => Hub.respondApproval(allow)
    }
}
