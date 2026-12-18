import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Layouts
import "theme"

Popup {
    id: preview
    objectName: "imagePreview"
    required property var host
    property string peerId: ""
    property string messageId: ""
    property string transferId: ""
    property string title: ""
    property string pixels: ""
    property string issue: ""
    property int ticket: 0
    property real magnification: 1
    readonly property real uiZoom: host.app?.zoomFactor || 1
    readonly property bool ready: photo.status === Image.Ready
    parent: Overlay.overlay
    transformOrigin: Popup.TopLeft
    width: parent.width / uiZoom
    height: parent.height / uiZoom
    scale: uiZoom
    x: 0
    y: 0
    modal: true
    focus: true
    padding: 0
    closePolicy: Popup.CloseOnEscape
    background: Rectangle { color: Theme.panel }
    function showFor(message) {
        if (!Theme.localPhoto(message)) return
        ticket++
        peerId = host.peerId
        messageId = message.id
        transferId = message.transferId
        title = message.fileName
        pixels = ""
        issue = ""
        magnification = 1
        open()
        desk.requestImagePreview(messageId, String(ticket))
    }
    function zoomAt(value, x = view.width / 2, y = view.height / 2) {
        if (!ready) return
        const u = (view.contentX + x - photo.x) / Math.max(1, photo.width)
        const v = (view.contentY + y - photo.y) / Math.max(1, photo.height)
        view.cancelFlick()
        magnification = Math.max(1, Math.min(6, value))
        view.contentX = Math.max(0, Math.min(view.contentWidth - view.width, photo.x + u * photo.width - x))
        view.contentY = Math.max(0, Math.min(view.contentHeight - view.height, photo.y + v * photo.height - y))
    }
    onAboutToShow: host.app.dismissTransient()
    onOpened: {
        view.contentX = 0
        view.contentY = 0
        exitButton.forceActiveFocus()
    }
    onClosed: {
        ticket++
        pixels = ""
        messageId = ""
        transferId = ""
        title = ""
        issue = ""
    }
    Connections {
        target: desk
        function onImagePreviewReady(id, ticket, dataUrl, error) {
            if (!preview.visible || preview.messageId !== id || String(preview.ticket) !== ticket
                || preview.peerId !== preview.host.peerId) return
            if (error || !Theme.isThumbnail(dataUrl)) {
                preview.issue = error || "图片无法预览。"
            } else preview.pixels = dataUrl
        }
        function onMessagesChanged() {
            if (preview.visible && !desk.messages.some(row => row.id === preview.messageId
                    && row.transferId === preview.transferId && Theme.localPhoto(row))) preview.close()
        }
    }
    Connections {
        target: preview.host
        function onPeerIdChanged() { if (preview.visible) preview.close() }
    }
    contentItem: ColumnLayout {
        spacing: 0
        RowLayout {
            Layout.fillWidth: true
            Layout.leftMargin: 16
            Layout.rightMargin: 8
            Layout.preferredHeight: 52
            spacing: 10
            Glyph { name: "image"; ink: Theme.accent; size: 19 }
            Ink {
                objectName: "previewTitle"
                Layout.fillWidth: true
                Layout.minimumWidth: 1
                text: preview.title
                elide: Text.ElideMiddle
                font.weight: Font.DemiBold
                font.pixelSize: 14
            }
            ActionButton {
                id: exitButton
                objectName: "closeImagePreview"
                glyph: "x"; text: "关闭"; hint: "关闭预览 (Esc)"
                kind: "soft"; extent: 38
                onClicked: preview.close()
            }
        }
        Rectangle {
            Layout.fillWidth: true
            Layout.fillHeight: true
            Layout.minimumHeight: 0
            color: "#10161f"
            clip: true
            Flickable {
                id: view
                objectName: "previewViewport"
                anchors.fill: parent
                clip: true
                boundsBehavior: Flickable.StopAtBounds
                contentWidth: Math.max(width, photo.width)
                contentHeight: Math.max(height, photo.height)
                interactive: preview.magnification > 1
                Image {
                    id: photo
                    objectName: "previewPhoto"
                    x: (view.contentWidth - width) / 2
                    y: (view.contentHeight - height) / 2
                    readonly property real fit: implicitWidth && implicitHeight
                        ? Math.min(view.width / implicitWidth, view.height / implicitHeight) : 0
                    width: implicitWidth * fit * preview.magnification
                    height: implicitHeight * fit * preview.magnification
                    source: preview.visible ? preview.pixels : ""
                    asynchronous: true
                    cache: false
                    fillMode: Image.PreserveAspectFit
                    onStatusChanged: if (status === Image.Error) preview.issue = "无法显示这张图片。"
                }
            }
            WheelHandler {
                target: null
                onWheel: event => {
                    const delta = event.angleDelta.y || event.pixelDelta.y
                    if (delta) preview.zoomAt(preview.magnification * (delta > 0 ? 1.25 : 0.8), event.x, event.y)
                }
            }
            TapHandler {
                onDoubleTapped: (point, button) => preview.zoomAt(preview.magnification > 1 ? 1 : 2,
                                                                 point.position.x, point.position.y)
            }
            PinchHandler {
                target: null
                property real start: 1
                onActiveChanged: if (active) start = preview.magnification
                onActiveScaleChanged: if (active) preview.zoomAt(start * activeScale, centroid.position.x, centroid.position.y)
            }
            Ink {
                objectName: "previewStatus"
                visible: !preview.ready
                anchors.centerIn: parent
                width: parent.width - 48
                horizontalAlignment: Text.AlignHCenter
                wrapMode: Text.Wrap
                text: preview.issue || "正在校验图片…"
                color: "#ecf2ff"
                font.pixelSize: 14
            }
        }
        RowLayout {
            visible: !preview.issue
            enabled: preview.ready
            Layout.alignment: Qt.AlignHCenter
            Layout.preferredHeight: 52
            spacing: 5
            ActionButton {
                objectName: "previewZoomOut"
                text: "−"; hint: "缩小"; Accessible.name: hint
                enabled: preview.magnification > 1
                extent: 38; font.pixelSize: 19
                onClicked: preview.zoomAt(preview.magnification / 1.3)
            }
            ActionButton {
                objectName: "previewFit"
                text: preview.magnification === 1 ? "适应窗口" : Math.round(preview.magnification * 100) + "%"
                hint: "适应窗口"; Accessible.name: hint
                kind: "soft"; extent: 36; Layout.preferredWidth: 92
                onClicked: preview.zoomAt(1)
            }
            ActionButton {
                objectName: "previewZoomIn"
                text: "+"; hint: "放大"; Accessible.name: hint
                enabled: preview.magnification < 6
                extent: 38; font.pixelSize: 19
                onClicked: preview.zoomAt(preview.magnification * 1.3)
            }
        }
    }
}
