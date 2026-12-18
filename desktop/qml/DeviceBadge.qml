import QtQuick
import "theme"

Rectangle {
    id: badge
    property var device: ({})
    property int size: 38
    property bool statusVisible: true
    property color tone: Theme.accent
    property color outline: Theme.paper
    implicitHeight: size
    implicitWidth: size
    radius: Math.min(13, size * 0.28)
    color: Theme.chip
    Glyph {
        anchors.centerIn: parent
        size: Math.round(badge.size * 0.54)
        ink: badge.tone
        name: Theme.deviceIcon(badge.device.platform)
    }
    Rectangle {
        visible: badge.statusVisible
        anchors.bottom: parent.bottom
        anchors.right: parent.right
        anchors.margins: -1
        width: 11
        height: 11
        radius: 6
        color: badge.device.online ? Theme.good : Theme.muted
        border.width: 2
        border.color: badge.outline
    }
}
