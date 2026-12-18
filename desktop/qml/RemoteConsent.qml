import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Layouts
import "theme"

Popup {
    id: consent
    objectName: "remoteConsent"
    required property var controller
    property string peerId: ""
    property string peerName: ""
    property string fingerprint: ""
    property bool requestedControl: false
    property bool answered: false
    readonly property var remote: controller.bridge
    readonly property bool matches: controller.incoming && !!remote?.canHost
        && peerId === remote.peerId && !!fingerprint && fingerprint === remote.fingerprint
        && requestedControl === remote.control && remote.secondsLeft > 0
    readonly property real zoom: controller.host.app.zoomFactor || 1
    parent: Overlay.overlay
    transformOrigin: Popup.TopLeft
    // Qt's Popup positioner retains the scale from open(). Bind the top-left
    // to the actual painted bounds so resizing and live zoom stay centered.
    x: Math.round((parent.width - width * zoom) / 2)
    y: Math.round((parent.height - height * zoom) / 2)
    width: Math.min(486, parent.width / zoom - 18)
    height: Math.min(parent.height / zoom - 16, body.implicitHeight + 119)
    scale: zoom
    padding: 0
    focus: true
    modal: true
    z: 30000
    closePolicy: Popup.CloseOnEscape
    Overlay.modal: Rectangle { color: "#bd040b14" }
    background: Rectangle {
        radius: 16
        color: Theme.panel
        border.color: Theme.line
    }
    function present() {
        peerId = remote.peerId
        peerName = controller.labelledName
        fingerprint = remote.fingerprint
        requestedControl = remote.control
        answered = false
        open()
        reject.forceActiveFocus(Qt.TabFocusReason)
    }
    function respond(accept, control) {
        if (answered || !controller.incoming || peerId !== remote.peerId) return
        if (accept && (!matches || (control && !requestedControl))) return
        answered = true
        remote.respond(accept, accept && requestedControl && control)
        close()
    }
    onClosed: {
        // Esc or dismissing the window never grants a capability.
        if (!answered && controller.incoming && peerId === remote.peerId)
            remote.respond(false, false)
        answered = true
    }
    contentItem: Item {
        RowLayout {
            height: 52
            x: 16; width: parent.width - 32
            spacing: 8
            Glyph { name: "shield"; size: 20; ink: Theme.warning }
            Ink {
                Layout.fillWidth: true
                text: "远程桌面请求"
                font.weight: Font.DemiBold
                font.pixelSize: 17
            }
            Ink {
                text: (consent.remote?.secondsLeft || 0) + " 秒后拒绝"
                color: Theme.muted
                font.pixelSize: 12
            }
        }
        Divider { width: parent.width; y: 51 }
        Flickable {
            id: scroller
            x: 16; y: 58; width: parent.width - 32; height: parent.height - 117
            contentWidth: width
            contentHeight: body.implicitHeight
            clip: true
            boundsBehavior: Flickable.StopAtBounds
            ScrollBar.vertical: ScrollBar { policy: ScrollBar.AsNeeded }
            Column {
                id: body
                width: parent.width
                spacing: consent.width < 390 ? 5 : 8
                Ink {
                    objectName: "requesterName"
                    width: parent.width
                    text: consent.peerName
                    elide: Text.ElideMiddle
                    font.weight: Font.DemiBold
                    font.pixelSize: 16
                }
                Ink {
                    objectName: "remoteRisk"
                    width: parent.width
                    text: consent.requestedControl
                        ? "对方将看到主屏幕全部内容。允许操作后，对方还可以使用本机键盘和鼠标。"
                        : "对方将看到主屏幕全部内容，包括通知和私密信息。仅限查看。"
                    wrapMode: Text.Wrap
                    color: Theme.warning
                    font.pixelSize: 13
                    lineHeight: 1.2
                }
                Ink {
                    width: parent.width
                    text: "核对设备指纹   ·   Ctrl + Alt + Shift + F9 停止共享"
                    color: Theme.muted
                    font.pixelSize: 12
                    wrapMode: Text.Wrap
                }
                Ink {
                    objectName: "requesterFingerprint"
                    width: parent.width
                    text: consent.fingerprint || "指纹不可用"
                    font.pixelSize: 12
                    font.family: Qt.platform.os === "windows" ? "Consolas" : "Monospace"
                    wrapMode: Text.WrapAnywhere
                }
            }
        }
        RowLayout {
            x: 12; width: parent.width - 24
            anchors.bottom: parent.bottom
            anchors.bottomMargin: 10
            spacing: 6
            ActionButton {
                id: reject
                objectName: "remoteReject"
                Layout.fillWidth: true
                Layout.minimumWidth: 61
                text: "拒绝"; kind: "accent"; extent: 40
                onClicked: consent.respond(false, false)
                Keys.onReturnPressed: consent.respond(false, false)
                Keys.onEnterPressed: consent.respond(false, false)
            }
            ActionButton {
                objectName: "remoteAllowView"
                enabled: consent.matches && !consent.answered
                Layout.fillWidth: true
                text: "仅查看"; kind: "outline"; extent: 40
                onClicked: consent.respond(true, false)
            }
            ActionButton {
                objectName: "remoteAllowControl"
                visible: consent.requestedControl
                enabled: consent.matches && !consent.answered
                Layout.fillWidth: true
                text: "允许操作"; kind: "outline"; extent: 40
                onClicked: consent.respond(true, true)
            }
        }
    }
}

