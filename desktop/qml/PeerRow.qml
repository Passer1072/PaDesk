import QtQuick
import QtQuick.Controls.Basic
import "theme"

AbstractButton {
    id: row
    required property var device
    property bool selected: device.id === desk.selectedDeviceId
    property bool compact: false
    property bool horizontal: false
    readonly property bool details: !compact && !horizontal
    readonly property string tag: Theme.peerTag(device, desk.devices)
    readonly property string identity: Theme.peerIdentity(device, tag)
    readonly property bool miniTag: horizontal && compact && !!tag
    readonly property string statusText: !desk.online ? "状态未知" : device.online ? "在线" : "离线"
    property string heldId: ""
    signal activated(string deviceId)
    signal information()
    objectName: "peer_" + device.id
    text: device.name
    hoverEnabled: true
    implicitWidth: horizontal ? compact ? 54 : Math.min(200, Math.max(90, nameLabel.implicitWidth + (device.unread ? 64 : 50))) : 210
    implicitHeight: !horizontal && compact ? 67 : horizontal ? 42 : 61
    Accessible.name: "设备 " + device.name + "，" + statusText
    Accessible.description: (tag ? identity : device.mine ? "我的设备" : device.owner) +
                            (device.unread ? "，" + device.unread + " 条未读" : "")
    onPressed: heldId = device.id
    onClicked: if (!heldId || heldId === device.id) activated(device.id)
    onPressAndHold: if (heldId === device.id) information()
    background: Rectangle {
        radius: row.compact ? 12 : 10
        color: row.selected || row.down ? Theme.selected : row.hovered ? Theme.chip : "transparent"
        border.color: Theme.accent
        border.width: row.visualFocus ? 1 : 0
    }
    contentItem: Item {
        DeviceBadge {
            id: avatar
            device: row.device
            statusVisible: true
            y: row.miniTag ? 1 : row.compact && !row.horizontal ? 4 : (parent.height - height) / 2
            x: row.compact ? (parent.width - width) / 2 : row.horizontal ? 5 : 10
            size: row.miniTag ? 24 : row.details || row.compact ? 36 : 26
            color: row.details ? Theme.panel : "transparent"
            tone: row.selected ? Theme.accent : Theme.muted
            outline: row.selected ? Theme.selected : Theme.paper
        }
        Ink {
            id: nameLabel
            x: row.compact ? 2 : avatar.x + avatar.width + (row.horizontal ? 5 : 10)
            y: row.miniTag ? 26 : row.compact ? 42 : row.horizontal ? (parent.height - height) / 2 : 9
            visible: !row.horizontal || !row.compact || row.miniTag
            width: row.compact ? parent.width - 4 : parent.width - x - (row.horizontal ? row.device.unread ? 22 : 9 : row.device.unread ? 33 : row.device.pinned ? 25 : 9)
            text: !row.tag || row.details ? row.device.name : row.compact ? row.tag : row.device.name + " · " + row.tag
            elide: row.tag ? Text.ElideMiddle : Text.ElideRight
            horizontalAlignment: row.compact ? Text.AlignHCenter : Text.AlignLeft
            font.pixelSize: row.compact ? 11 : row.horizontal ? 13 : 14
            font.weight: row.selected || row.details ? Font.DemiBold : Font.Normal
            color: row.selected ? Theme.accent : row.details ? Theme.fg : Theme.muted
        }
        Ink {
            visible: row.details
            x: nameLabel.x
            y: 32
            width: nameLabel.width
            objectName: "peerSubtitle_" + row.device.id
            text: row.tag ? row.identity : !row.device.mine ? row.identity + " · " + (row.device.platform || "")
                : row.device.lastMessage || (row.statusText + " · " + (row.device.platform || ""))
            elide: row.tag ? Text.ElideMiddle : Text.ElideRight
            color: Theme.muted
            font.pixelSize: 12
            maximumLineCount: 1
        }
        Rectangle {
            visible: row.device.unread > 0
            x: parent.width - width - (row.compact ? 1 : 6)
            y: row.compact ? 1 : (parent.height - height) / 2
            width: row.horizontal && !row.compact ? 10 : row.device.unread > 99 ? 25 : 18
            height: row.horizontal && !row.compact ? 10 : 18
            radius: 9
            color: Theme.accent
            Ink {
                visible: !row.horizontal || row.compact
                anchors.centerIn: parent
                text: row.device.unread > 99 ? "99+" : String(row.device.unread || 0)
                color: Theme.accentInk
                font.pixelSize: 11
                font.weight: Font.DemiBold
            }
        }
        Glyph {
            visible: row.details && row.device.pinned && !row.device.unread
            anchors.right: parent.right; anchors.rightMargin: 8
            anchors.verticalCenter: parent.verticalCenter
            size: 15; name: "pin"; ink: Theme.accent
        }
    }
    TapHandler {
        acceptedButtons: Qt.RightButton
        onTapped: row.information()
    }
    Hint { show: row.hovered && !row.down; text: row.device.name + " · " + row.statusText + (row.tag ? " · " + row.identity : row.device.mine ? "" : " · " + row.device.owner) }
    HoverHandler { cursorShape: Qt.PointingHandCursor }
}
