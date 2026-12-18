import QtQuick
import QtQuick.Controls.Basic
import "theme"

ToolTip {
    id: tip
    property bool show: false
    visible: show && text.length > 0
    delay: 520
    timeout: 5000
    padding: 8
    margins: 8
    width: Math.min(360, implicitWidth, (ApplicationWindow.window?.width || 380) - 20)
    contentItem: Ink {
        text: tip.text
        color: Theme.dark ? "#152333" : "#f5f9ff"
        font.pixelSize: 12
        wrapMode: Text.Wrap
        maximumLineCount: 6
    }
    background: Rectangle {
        color: Theme.dark ? "#d7e7f9" : "#263544"
        radius: 7
    }
}
