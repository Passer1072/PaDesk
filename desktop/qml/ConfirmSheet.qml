import QtQuick
import QtQuick.Layouts
import "theme"

Sheet {
    id: confirm
    objectName: "confirmation"
    preferredWidth: 410
    denseHeader: heightLimit < 360
    inset: denseHeader ? 12 : 20
    startGap: denseHeader ? 6 : 14
    endGap: denseHeader ? 8 : inset
    bodyGap: denseHeader ? 8 : 12
    property string bodyText: ""
    property string actionLabel: ""
    property bool destructive: false
    property var acceptAction: null
    property var cancelAction: null

    function ask(heading, explanation, accept, callback, danger = false, cancel = null) {
        title = heading
        bodyText = explanation
        actionLabel = accept
        acceptAction = callback
        cancelAction = cancel
        destructive = danger
        open()
        keep.forceActiveFocus()
    }
    onClosed: {
        const cb = cancelAction
        acceptAction = null
        cancelAction = null
        if (cb) cb()
    }
    Ink {
        text: confirm.bodyText
        width: parent.width
        wrapMode: Text.Wrap
        font.pixelSize: confirm.denseHeader ? 13 : 14
        lineHeight: confirm.denseHeader ? 1.18 : 1.4
        color: Theme.muted
        maximumLineCount: 12
    }
    RowLayout {
        width: parent.width
        spacing: 10
        Item { Layout.fillWidth: true }
        ActionButton {
            id: keep
            objectName: "confirmCancel"
            text: "取消"
            kind: "outline"
            onClicked: confirm.close()
        }
        ActionButton {
            objectName: "confirmAccept"
            text: confirm.actionLabel
            kind: confirm.destructive ? "destructive" : "accent"
            onClicked: {
                const cb = confirm.acceptAction
                confirm.cancelAction = null
                confirm.close()
                if (cb) cb()
            }
        }
    }
}
