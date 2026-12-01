import QtQuick

Rectangle {
    width: Math.max(208, connector.implicitWidth + 36)
    height: 146
    radius: theme.radius
    color: theme.accent

    Text {
        anchors.centerIn: parent
        anchors.verticalCenterOffset: -12
        text: identifierNumber
        font.pixelSize: 76
        font.weight: Font.DemiBold
        color: theme.accentForeground
    }

    Text {
        id: connector

        anchors.bottom: parent.bottom
        anchors.bottomMargin: 17
        anchors.horizontalCenter: parent.horizontalCenter
        text: identifierName
        font.pixelSize: 17
        color: theme.accentForeground
    }
}
