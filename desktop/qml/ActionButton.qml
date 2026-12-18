import QtQuick
import QtQuick.Controls.Basic
import "theme"

Button {
    id: action
    property string glyph: ""
    property string hint: ""
    property string kind: "quiet"    // quiet, accent, soft, outline, destructive
    property bool selected: false
    property int iconSize: 18
    property int roundness: Theme.radius
    property int extent: 38
    property color tone: kind === "accent" ? Theme.accentInk
                         : kind === "destructive" ? "white"
                         : selected || kind === "soft" ? Theme.accent
                         : kind === "outline" ? Theme.fg : Theme.muted
    horizontalPadding: text ? 13 : 0
    verticalPadding: 0
    hoverEnabled: true
    focusPolicy: Qt.StrongFocus
    implicitHeight: extent
    implicitWidth: text ? Math.max(extent, textItem.implicitWidth + (glyph ? iconSize + 7 : 0) + 2 * horizontalPadding) : extent
    font.pixelSize: 13
    font.weight: kind === "accent" || kind === "destructive" || selected ? Font.DemiBold : Font.Medium
    opacity: enabled ? 1 : 0.45
    Accessible.name: text || hint
    Accessible.description: text && hint ? hint : ""
    background: Rectangle {
        radius: action.roundness
        border.width: action.visualFocus ? 2 : action.kind === "outline" ? 1 : 0
        border.color: action.visualFocus ? (action.kind === "accent" ? Theme.fg : Theme.accent) : Theme.line
        color: {
            const c = action.kind === "accent" ? Theme.accent
                    : action.kind === "destructive" ? Theme.dangerButton
                    : action.selected ? Theme.selected
                    : action.kind === "soft" ? Theme.chip
                    : action.kind === "outline" ? Theme.panel : "transparent"
            if (action.kind === "quiet" && !action.selected)
                return action.down ? Theme.selected : action.hovered ? Theme.chip : "transparent"
            if (action.down) return Qt.darker(c, 1.18)
            if (action.hovered) return Theme.dark ? Qt.lighter(c, 1.12) : Qt.darker(c, 1.045)
            return c
        }
    }
    contentItem: Item {
        Row {
            anchors.centerIn: parent
            spacing: 7
            Glyph {
                visible: !!action.glyph
                anchors.verticalCenter: parent.verticalCenter
                name: action.glyph
                size: action.iconSize
                ink: action.tone
            }
            Ink {
                id: textItem
                visible: !!action.text
                anchors.verticalCenter: parent.verticalCenter
                text: action.text
                color: action.tone
                font: action.font
                width: Math.max(0, Math.min(implicitWidth, action.availableWidth - (action.glyph ? action.iconSize + 7 : 0)))
            }
        }
    }
    Hint { show: action.hovered && !action.down; text: action.hint }
    HoverHandler { cursorShape: action.enabled ? Qt.PointingHandCursor : Qt.ArrowCursor }
}
