import QtQuick
import QtQuick.Controls.Basic
import "theme"

AbstractButton {
    id: row
    required property var device
    property bool selected: device.id === desk.selectedDeviceId
    property bool compact: false
    property bool horizontal: false
    property bool nested: false
    property bool tight: false
    readonly property bool details: !compact && !horizontal
    readonly property string tag: Theme.peerTag(device, desk.devices)
    readonly property string identity: Theme.peerIdentity(device, tag)
    readonly property bool miniTag: horizontal && compact && (nested || !!tag)
    readonly property string statusText: !desk.online ? "状态未知" : device.online ? "在线" : "离线"
    property string heldId: ""
    signal activated(string deviceId)
    signal information()
    objectName: "peer_" + device.id
    text: device.name
    hoverEnabled: true
    implicitWidth: horizontal ? compact ? miniTag ? Math.min(116, Math.max(54, Math.ceil(nameLabel.implicitWidth) + 8)) : 54
                              : Math.min(200, Math.max(90, nameLabel.implicitWidth + (device.unread ? 74 : 50))) : 210
    implicitHeight: horizontal ? 42 : compact ? (tight ? 59 : 67) : (tight ? 46 : 61)
    Accessible.name: "设备 " + device.name + "，" + statusText
    Accessible.description: (tag ? identity : device.mine ? "我的设备" : device.owner) +
                            (device.unread ? "，" + device.unread + " 条未读" : "")
    onPressed: heldId = device.id
    onClicked: if (!heldId || heldId === device.id) activated(device.id)
    onPressAndHold: if (heldId === device.id) information()
    Keys.onReturnPressed: activated(device.id)
    Keys.onEnterPressed: activated(device.id)
    background: Rectangle {
        radius: row.compact ? 12 : 10
        color: row.selected || row.down ? Theme.selected : row.hovered ? Theme.chip : "transparent"
        border.color: Theme.accent
        border.width: row.visualFocus ? 1 : 0
    }
    contentItem: Item {
        Rectangle {
            visible: row.nested && !row.horizontal
            x: row.compact ? 1 : 15
            y: 7; height: row.compact ? 28 : parent.height - 14
            width: row.selected ? 3 : 2; radius: 1
            color: row.selected ? Theme.accent : Theme.line
        }
        DeviceBadge {
            id: avatar
            device: row.device
            statusVisible: true
            y: row.miniTag ? 1 : row.compact && !row.horizontal ? 4 : (parent.height - height) / 2
            x: row.compact ? (parent.width - width) / 2 : row.horizontal ? 5 : row.nested ? 27 : 10
            size: row.miniTag ? 24 : row.details || row.compact ? row.nested || row.tight ? 32 : 36 : 26
            color: row.details ? Theme.panel : "transparent"
            tone: row.selected ? Theme.accent : Theme.muted
            outline: row.selected ? Theme.selected : Theme.paper
        }
        Ink {
            id: nameLabel
            x: row.compact ? 2 : avatar.x + avatar.width + (row.horizontal ? 5 : 10)
            y: row.miniTag ? 26 : row.compact ? row.tight ? 39 : 42
                           : row.horizontal ? (parent.height - height) / 2 : row.tight ? 4 : 9
            visible: !row.horizontal || !row.compact || row.miniTag
            width: row.compact ? parent.width - 4 : parent.width - x - (row.device.unread ? unreadBadge.width + 10 : row.details && row.device.pinned ? 25 : 9)
            text: !row.tag || row.details ? row.device.name : row.compact ? row.tag : row.device.name + " · " + row.tag
            elide: row.tag || row.nested && row.compact ? Text.ElideMiddle : Text.ElideRight
            horizontalAlignment: row.compact ? Text.AlignHCenter : Text.AlignLeft
            font.pixelSize: row.compact ? 11 : row.horizontal ? 13 : 14
            font.weight: row.selected || row.details ? Font.DemiBold : Font.Normal
            color: row.selected ? Theme.accent : row.details ? Theme.fg : Theme.muted
        }
        Ink {
            visible: row.details
            x: nameLabel.x
            y: row.tight ? 24 : 32
            width: nameLabel.width
            objectName: "peerSubtitle_" + row.device.id
            text: row.tag ? row.identity : !row.nested && !row.device.mine ? row.identity + " · " + (row.device.platform || "")
                : row.device.lastMessage || (row.statusText + " · " + (row.device.platform || ""))
            elide: row.tag ? Text.ElideMiddle : Text.ElideRight
            color: Theme.muted
            font.pixelSize: 12
            maximumLineCount: 1
        }
        Rectangle {
            id: unreadBadge
            visible: row.device.unread > 0
            objectName: "peerUnread_" + row.device.id
            x: parent.width - width - (row.compact ? 1 : 6)
            y: row.compact ? 0 : (parent.height - height) / 2
            width: Math.max(height, Math.ceil(unreadCount.implicitWidth) + 7)
            height: row.miniTag ? 15 : 17
            radius: 9
            color: row.nested ? Theme.unread : Theme.accent
            Ink {
                id: unreadCount
                objectName: "peerUnreadText_" + row.device.id
                anchors.centerIn: parent
                text: row.device.unread > 99 ? "99+" : String(row.device.unread || 0)
                color: row.nested ? "#ffffff" : Theme.accentInk
                font.pixelSize: row.miniTag ? 10 : 11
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
        acceptedDevices: PointerDevice.Mouse | PointerDevice.TouchPad | PointerDevice.Stylus
        acceptedButtons: Qt.RightButton
        onTapped: row.information()
    }
    Hint { show: row.hovered && !row.down; text: row.device.name + " · " + row.statusText + (row.tag ? " · " + row.identity : row.device.mine ? "" : " · " + row.device.owner) }
    HoverHandler { cursorShape: Qt.PointingHandCursor }
}
