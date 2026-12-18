import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Layouts
import "theme"

Popup {
    id: sheet
    default property alias body: contents.data
    property string title: ""
    property string subtitle: ""
    property string helpText: ""
    property int preferredWidth: 460
    property int inset: 20
    property bool denseHeader: false
    property real bodyGap: 12
    property real startGap: 14
    property real endGap: inset
    readonly property real headerHeight: top.implicitHeight
    readonly property real heightLimit: Math.max(190, parent.height / zoom - 24)
    readonly property var windowHost: ApplicationWindow.window
    readonly property real zoom: windowHost?.zoomFactor || 1
    property alias bodyColumn: contents
    property alias headingTools: extraTools.data
    property alias scroll: scroller
    parent: Overlay.overlay
    transformOrigin: Popup.TopLeft
    // Qt's Popup positioner retains the scale from open(). Bind the top-left
    // to the actual painted bounds so resizing and live zoom stay centered.
    x: Math.round((parent.width - width * zoom) / 2)
    y: Math.round((parent.height - height * zoom) / 2)
    width: Math.min(preferredWidth, Math.max(280, parent.width / zoom - 24))
    height: Math.min(heightLimit, headerHeight + contents.implicitHeight + endGap + startGap)
    scale: zoom
    focus: true
    modal: true
    padding: 0
    closePolicy: Popup.CloseOnEscape | Popup.CloseOnPressOutside
    background: Rectangle {
        color: Theme.panel
        border.color: Theme.line
        radius: 16
    }
    Overlay.modal: Rectangle {
        // A near-full sheet leaves only a sliver of the underlying toolbars.
        // Use a solid backdrop there so cropped controls never look actionable.
        readonly property bool edgeToEdge: sheet.width * sheet.zoom > width - 112 * sheet.zoom
            || (sheet.width * sheet.zoom > width * 0.78 && sheet.height * sheet.zoom > height - 108 * sheet.zoom)
        color: edgeToEdge ? (Theme.dark ? "#0b121e" : Theme.paper) : "#95050c19"
    }
    // Keep drop targets and overlays outside the managed layout.
    contentItem: Item {
      ColumnLayout {
        anchors.fill: parent
        spacing: 0
        Item {
            id: top
            Layout.fillWidth: true
            implicitHeight: sheet.denseHeader ? Math.max(44, heading.implicitHeight + 8) : Math.max(58, heading.implicitHeight + 32)
            Column {
                id: heading
                x: sheet.inset
                width: parent.width - 2 * sheet.inset - 37 - extraTools.width
                anchors.verticalCenter: parent.verticalCenter
                spacing: 4
                Row {
                    width: parent.width
                    spacing: 3
                    Ink {
                        anchors.verticalCenter: parent.verticalCenter
                        width: Math.min(implicitWidth, Math.max(0, parent.width - (help.visible ? help.width + 3 : 0)))
                        text: sheet.title
                        font.pixelSize: 18
                        font.weight: Font.DemiBold
                    }
                    HelpButton {
                        id: help
                        objectName: sheet.objectName + "Help"
                        subject: sheet.title
                        explanation: sheet.helpText
                    }
                }
                Ink {
                    visible: !!sheet.subtitle
                    text: sheet.subtitle
                    color: Theme.muted
                    width: parent.width
                    font.pixelSize: 12
                    wrapMode: Text.Wrap
                }
            }
            Row {
                id: extraTools
                anchors.right: closeControl.left
                anchors.rightMargin: 6
                anchors.verticalCenter: parent.verticalCenter
            }
            ActionButton {
                id: closeControl
                glyph: "x"
                hint: "关闭"
                objectName: "closeSheet"
                anchors.top: parent.top
                anchors.right: parent.right
                anchors.margins: sheet.denseHeader ? 3 : 10
                onClicked: sheet.close()
            }
            Divider { width: parent.width; anchors.bottom: parent.bottom }
        }
        Flickable {
            id: scroller
            Layout.fillWidth: true
            Layout.fillHeight: true
            Layout.bottomMargin: sheet.endGap
            clip: true
            contentWidth: width
            contentHeight: contents.implicitHeight + sheet.startGap
            boundsBehavior: Flickable.StopAtBounds
            flickableDirection: Flickable.VerticalFlick
            onHeightChanged: if (sheet.visible) sheet.recheckFocus.restart()
            ScrollBar.vertical: ScrollBar { policy: ScrollBar.AsNeeded }
            Column {
                id: contents
                y: sheet.startGap
                x: sheet.inset
                width: parent.width - 2 * sheet.inset
                spacing: sheet.bodyGap
            }
        }
      }
    }
    property Timer recheckFocus: Timer {
        interval: 0
        onTriggered: {
            const item = sheet.windowHost?.activeFocusItem
            if (sheet.visible && item?.visible && item.activeFocus) sheet.reveal(item)
        }
    }
    function reveal(item) {
        if (!item || !visible) return
        let node = item
        while (node && node !== contents) node = node.parent
        if (!node) return
        // A nested ListView can focus a row just before scrolling it into
        // view. The outer sheet must never scroll beyond its own content.
        const limit = Math.max(0, scroller.contentHeight - scroller.height)
        const p = item.mapToItem(scroller.contentItem, 0, 0)
        let y = scroller.contentY
        if (p.y < y) y = p.y - 6
        else if (p.y + item.height > y + scroller.height)
            y = p.y + item.height - scroller.height + 6
        scroller.contentY = Math.min(limit, Math.max(0, y))
    }
    property Connections activeControl: Connections {
        target: sheet.ApplicationWindow.window
        enabled: sheet.visible
        function onActiveFocusItemChanged() { sheet.reveal(sheet.windowHost?.activeFocusItem) }
    }
    // Previous success notices must not cover the next dialog's actions.
    // Errors remain bound to desk.errorText and must still be acknowledged.
    property Connections transientNotice: Connections {
        target: sheet
        function onAboutToShow() {
            if (typeof sheet.windowHost?.dismissTransient === "function") sheet.windowHost.dismissTransient()
        }
    }
    onOpened: {
        scroller.contentY = 0
        recheckFocus.restart()
    }
}




