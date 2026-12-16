import QtQuick
import QtQuick.Effects
import ULinHub 1.0

Item {
    id: root
    property string previewText: ""
    property string replyText: ""
    property string positionText: ""
    property bool hovered: false
    implicitWidth: 334
    implicitHeight: body.implicitHeight + 26
    visible: hovered
    opacity: 0
    Component.onCompleted: appear.start()
    NumberAnimation {
        id: appear
        target: root
        property: "opacity"
        to: 1
        duration: 100
    }

    RectangularShadow {
        anchors.fill: parent
        radius: card.radius
        blur: 18
        offset: Qt.vector2d(0, 4)
        color: Theme.isDark ? "#54000000" : "#1A19233C"
    }
    Rectangle {
        id: card
        anchors.fill: parent
        radius: 16
        color: Theme.isDark ? "#F21D283D" : "#F5FAFCFF"
        border.color: Theme.color.inputBorder
    }
    Column {
        id: body
        x: 15
        y: 13
        width: parent.width - 30
        spacing: 7
        Row {
            width: parent.width
            spacing: 12
            Text {
                width: parent.width - counter.width - parent.spacing
                text: root.previewText
                textFormat: Text.PlainText
                font.family: Theme.font.uiFamily
                font.pixelSize: Theme.font.body
                font.weight: Font.DemiBold
                color: Theme.color.textPrimary
                wrapMode: Text.Wrap
                maximumLineCount: 2
                elide: Text.ElideRight
                lineHeight: 1.2
            }
            Text {
                id: counter
                text: root.positionText
                font.family: Theme.font.uiFamily
                font.pixelSize: Theme.font.small
                color: Theme.color.accent
                topPadding: 2
            }
        }
        Text {
            width: parent.width
            visible: text.length > 0
            text: root.replyText
            textFormat: Text.PlainText
            color: Theme.color.textSecondary
            font.family: Theme.font.uiFamily
            font.pixelSize: Theme.font.body
            wrapMode: Text.Wrap
            maximumLineCount: 3
            elide: Text.ElideRight
            lineHeight: 1.35
        }
    }
}
