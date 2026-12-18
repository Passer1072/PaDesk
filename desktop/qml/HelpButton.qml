import QtQuick
import QtQuick.Controls.Basic
import "theme"

// Keep explanations out of the reading path. The larger hit area surrounds
// a small question mark. Pointer, touch, keyboard and screen readers share the copy.
AbstractButton {
    id: help
    required property string explanation
    property string subject: ""
    property bool pinned: false
    property bool dismissed: false
    property bool settled: false
    property color ink: Theme.muted
    property color activeInk: Theme.accent
    property int extent: 32
    objectName: "contextHelp"
    visible: !!explanation
    implicitWidth: extent
    implicitHeight: extent
    focusPolicy: Qt.StrongFocus
    hoverEnabled: true
    Accessible.name: subject ? (subject + "帮助") : "帮助"
    Accessible.description: explanation
    onClicked: {
        dismissed = pinned
        pinned = !pinned
    }
    onHoveredChanged: {
        settled = false
        if (hovered) dwell.restart()
        else { dwell.stop(); dismissed = false }
    }
    onVisualFocusChanged: if (visualFocus) dismissed = false
    onActiveFocusChanged: if (!activeFocus) { pinned = false; dismissed = false }
    onVisibleChanged: if (!visible) { pinned = false; dismissed = false }
    Keys.onEscapePressed: event => {
        event.accepted = tooltip.visible || help.pinned
        if (event.accepted) { help.pinned = false; help.dismissed = true }
    }
    background: Rectangle {
        color: help.hovered || help.pinned ? Qt.alpha(help.activeInk, 0.1) : "transparent"
        radius: width / 2
        border.color: help.activeInk
        border.width: help.visualFocus ? 2 : 0
    }
    contentItem: Item {
        Rectangle {
            anchors.centerIn: parent
            width: 17; height: 17; radius: 9
            color: "transparent"
            border.width: 1.3
            border.color: help.pinned || help.visualFocus || help.hovered ? help.activeInk : help.ink
            Ink {
                anchors.centerIn: parent
                text: "?"
                color: parent.border.color
                font.pixelSize: 12; font.weight: Font.DemiBold
                Accessible.ignored: true
            }
        }
    }
    HoverHandler { cursorShape: Qt.PointingHandCursor }
    Timer {
        id: dwell
        interval: 560
        onTriggered: help.settled = help.hovered
    }
    Hint {
        id: tooltip
        objectName: "helpBubble"
        text: help.explanation
        show: help.visible && !help.dismissed && (help.pinned || help.visualFocus || help.settled)
        delay: 0
        timeout: help.pinned || help.visualFocus ? -1 : 12000
        closePolicy: Popup.CloseOnEscape | Popup.CloseOnPressOutsideParent
        onClosed: {
            if (help.pinned) { help.pinned = false; help.dismissed = true }
        }
    }
}
