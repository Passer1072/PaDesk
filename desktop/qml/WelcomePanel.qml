import QtQuick
import QtQuick.Controls.Basic
import "theme"

Flickable {
    id: welcome
    required property var host
    readonly property bool pending: desk.pendingDevices.length > 0
    readonly property bool hasDevices: desk.devices.length > 0
    clip: true
    contentWidth: width
    contentHeight: Math.max(height, info.implicitHeight + 30)
    boundsBehavior: Flickable.StopAtBounds
    ScrollBar.vertical: ScrollBar { policy: ScrollBar.AsNeeded }
    Column {
        id: info
        width: Math.min(410, welcome.width - 40)
        y: Math.max(15, (welcome.height - implicitHeight) * 0.43)
        anchors.horizontalCenter: parent.horizontalCenter
        spacing: welcome.height > 320 ? 16 : 10
        Item {
            anchors.horizontalCenter: parent.horizontalCenter
            width: 196; height: 83
            visible: welcome.height > 290
            Rectangle {
                color: Theme.line; width: 126; height: 2; anchors.centerIn: parent
            }
            Repeater {
                model: ["pc", "core", "phone"]
                Rectangle {
                    required property int index
                    required property string modelData
                    x: [4, 63, 148][index]; y: [21, 8, 21][index]
                    width: index === 1 ? 70 : 44; height: width
                    radius: index === 1 ? 21 : 14
                    color: index === 1 ? Theme.selected : Theme.panel
                    border.color: Theme.line
                    Glyph {
                        anchors.centerIn: parent
                        size: parent.index === 1 ? 32 : 22
                        name: parent.modelData
                        ink: parent.index === 1 ? Theme.accent : Theme.muted
                    }
                }
            }
        }
        Row {
            anchors.horizontalCenter: parent.horizontalCenter
            spacing: 4
            Ink {
                id: heading
                anchors.verticalCenter: parent.verticalCenter
                font.weight: Font.DemiBold
                font.pixelSize: welcome.height > 350 ? 23 : 18
                text: welcome.pending ? "有新设备等待批准" : welcome.hasDevices ? "选择一台设备" : "连接你的另一台设备"
            }
            HelpButton {
                anchors.verticalCenter: parent.verticalCenter
                objectName: "welcomeHelp"
                subject: heading.text
                explanation: welcome.pending ? ""
                    : welcome.hasDevices ? "选择设备即可查看聊天记录和会话文件。"
                    : "在另一台设备上登录同一个账号，然后在这里批准它。也可以使用好友码与朋友建立会话。"
            }
        }
        Ink {
            visible: welcome.pending
            width: parent.width
            text: "请核对公钥指纹，确认是你的设备后再批准。"
            color: Theme.warning
            font.pixelSize: 14
            horizontalAlignment: Text.AlignHCenter
            lineHeight: 1.38
            wrapMode: Text.Wrap
        }
        ActionButton {
            objectName: "welcomeAction"
            anchors.horizontalCenter: parent.horizontalCenter
            text: welcome.pending ? "查看待批准设备" : welcome.hasDevices ? "查看全部设备" : "添加好友"
            glyph: welcome.pending ? "shield" : welcome.hasDevices ? "grid" : "invite"
            kind: "accent"
            extent: 42; horizontalPadding: 19
            onClicked: {
                if (welcome.pending) welcome.host.accounts()
                else if (welcome.hasDevices) welcome.host.devices()
                else welcome.host.invitations()
            }
        }
        ActionButton {
            visible: !welcome.pending && !welcome.hasDevices
            anchors.horizontalCenter: parent.horizontalCenter
            glyph: "refresh"; text: "刷新设备列表"
            onClicked: desk.refresh()
        }
    }
}
