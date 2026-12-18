import QtQuick
import QtQuick.Window
import QtQuick.Controls.Basic
import "theme"

ApplicationWindow {
    id: window
    objectName: "paDeskWindow"
    visible: true
    title: "PaDesk"
    minimumWidth: 360
    minimumHeight: 294
    width: Math.max(minimumWidth, Math.min(1160, Screen.desktopAvailableWidth - 64))
    height: Math.max(minimumHeight, Math.min(746, Screen.desktopAvailableHeight - 88))
    color: Theme.bg
    font.pixelSize: 14
    font.family: Qt.platform.os === "windows" ? "Microsoft YaHei UI" : "Noto Sans CJK SC"
    readonly property real zoomFactor: Math.min(Theme.zoom / 100, width / 360, height / 294)
    function editAppearance() { appearance.open() }
    function changeZoom(step) {
        Theme.preferences.zoomPercent = Math.min(150, Math.max(90, Theme.zoom + step))
    }
    function dismissTransient() { notifyTimer.stop() }
    function notify(text) {
        statusToast.textCopy = text
        notifyTimer.restart()
    }

    readonly property var activePage: pages.item
    readonly property bool remoteInput: desk.authenticated && !!activePage?.inputCaptured
    Shortcut { enabled: !window.remoteInput; sequences: [StandardKey.ZoomIn]; onActivated: window.changeZoom(10) }
    Shortcut { enabled: !window.remoteInput; sequences: [StandardKey.ZoomOut]; onActivated: window.changeZoom(-10) }
    Shortcut { enabled: !window.remoteInput; sequence: "Ctrl+0"; onActivated: Theme.preferences.zoomPercent = 100 }

    Item {
        id: canvas
        objectName: "stage"
        width: window.width / window.zoomFactor
        height: window.height / window.zoomFactor
        transformOrigin: Item.TopLeft
        scale: window.zoomFactor
        Loader {
            id: pages
            anchors.fill: parent
            focus: true
            sourceComponent: desk.authenticated ? workspaceComponent : authComponent
            Component { id: authComponent; LoginPage {} }
            Component { id: workspaceComponent; Workspace {} }
        }
    }
    AppearanceSheet { id: appearance }
    // Above modal overlays so failed invitations and permission requests stay visible.
    Rectangle {
        id: notice
        objectName: "deskNotice"
        parent: Overlay.overlay
        z: 10000
        readonly property bool isError: desk.authenticated && !!desk.errorText
        visible: isError || notifyTimer.running
        anchors.horizontalCenter: parent.horizontalCenter
        anchors.bottom: parent.bottom
        anchors.bottomMargin: 14
        width: Math.min(560, window.width - 28, Math.max(154, statusToast.implicitWidth + 87))
        height: Math.max(48, statusToast.implicitHeight + 22)
        radius: 11
        color: Theme.panel
        border.color: isError ? Theme.bad : Theme.accent
        Glyph {
            x: 13
            anchors.verticalCenter: parent.verticalCenter
            name: notice.isError ? "alert" : "check"
            ink: notice.isError ? Theme.bad : Theme.good
            size: 17
        }
        Ink {
            id: statusToast
            x: 40
            width: parent.width - 82
            property string textCopy: ""
            anchors.verticalCenter: parent.verticalCenter
            text: notice.isError ? desk.errorText : textCopy
            font.pixelSize: 13
            maximumLineCount: 4
            wrapMode: Text.Wrap
            color: notice.isError ? Theme.bad : Theme.fg
            Accessible.role: Accessible.AlertMessage
        }
        ActionButton {
            glyph: "x"
            hint: "关闭提示"
            focusPolicy: Qt.TabFocus
            anchors.right: parent.right
            anchors.rightMargin: 4
            anchors.verticalCenter: parent.verticalCenter
            onClicked: {
                notifyTimer.stop()
                if (notice.isError) desk.clearError()
            }
        }
        Timer { id: notifyTimer; interval: 2400 }
    }
}


