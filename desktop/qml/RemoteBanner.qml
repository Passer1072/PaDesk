import QtQuick
import QtQuick.Layouts
import "theme"

Rectangle {
    id: banner
    required property var controller
    objectName: "remoteBanner"
    visible: controller.showBanner
    height: visible ? 45 : 0
    color: controller.hosting ? Qt.alpha(Theme.warning, 0.12) : Theme.selected
    RowLayout {
        anchors.fill: parent
        anchors.leftMargin: 12; anchors.rightMargin: 9
        spacing: 7
        Glyph {
            name: banner.controller.hosting ? "shield" : "remote"
            size: 17
            ink: banner.controller.hosting ? Theme.warning : Theme.accent
        }
        Ink {
            Layout.fillWidth: true; Layout.minimumWidth: 25
            text: banner.width < 395 && banner.controller.active ? banner.controller.status
                 : banner.controller.labelledName + " · " + banner.controller.status
            color: banner.controller.hosting ? Theme.warning : Theme.fg
            font.weight: Font.Medium
            font.pixelSize: 13
            elide: Text.ElideMiddle
        }
        ActionButton {
            objectName: "backToRemote"
            visible: banner.controller.viewer
            text: banner.width >= 490 ? (banner.controller.detached ? "显示窗口" : "返回桌面") : ""
            glyph: banner.controller.detached ? "out" : "mac"
            hint: "返回远程画面"; extent: 34; kind: "soft"
            onClicked: banner.controller.bringBack()
        }
        ActionButton {
            objectName: "endRemoteBanner"
            text: banner.controller.hosting ? "停止共享" : "结束"
            hint: banner.controller.hosting ? "停止共享  Ctrl+Alt+Shift+F9" : "结束远程会话"
            kind: "destructive"; extent: 34; horizontalPadding: 12
            onClicked: banner.controller.stop()
        }
    }
}
