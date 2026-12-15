import QtQuick

Item {
    property bool shadow: false
    default property alias content: holder.data
    Item { id: holder; anchors.fill: parent }
}
