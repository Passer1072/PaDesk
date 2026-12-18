import QtQuick
import QtQuick.Controls.Basic
import "theme"

AbstractButton {
    id: option
    property string glyph: ""
    property string detail: ""
    property bool destructive: false
    property bool chosen: false
    property bool navigate: false
    property string hint: ""
    property color tone: destructive ? Theme.bad : chosen ? Theme.accent : Theme.fg
    hoverEnabled: true
    implicitWidth: 272
    implicitHeight: Math.max(42, labels.implicitHeight + 18)
    Accessible.name: text
    Accessible.description: detail
    background: Rectangle {
        radius: 9
        color: option.down || option.chosen ? Theme.selected : option.hovered ? Theme.chip : "transparent"
        border.color: Theme.accent
        border.width: option.visualFocus ? 1 : 0
    }
    contentItem: Item {
        Glyph {
            visible: !!option.glyph
            name: option.glyph
            size: 18
            x: 10
            ink: option.destructive || option.chosen ? option.tone : Theme.muted
            anchors.verticalCenter: parent.verticalCenter
        }
        Column {
            id: labels
            x: option.glyph ? 40 : 10
            width: parent.width - x - (option.chosen || option.navigate ? 31 : 10)
            anchors.verticalCenter: parent.verticalCenter
            spacing: 3
            Ink { width: parent.width; text: option.text; color: option.tone; font.weight: Font.Medium }
            Ink {
                visible: !!option.detail
                text: option.detail
                color: Theme.muted
                font.pixelSize: 12
                width: parent.width
                wrapMode: Text.Wrap
                maximumLineCount: 3
            }
        }
        Glyph {
            anchors.verticalCenter: parent.verticalCenter
            anchors.right: parent.right
            anchors.rightMargin: 9
            size: 16
            visible: option.chosen || option.navigate
            name: option.chosen ? "check" : "right"
            ink: option.chosen ? Theme.accent : Theme.muted
        }
    }
    Hint { text: option.hint; show: option.hovered }
    HoverHandler { cursorShape: Qt.PointingHandCursor }
}
