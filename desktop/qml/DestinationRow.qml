import QtQuick
import QtQuick.Controls.Basic
import "theme"

Loader {
    id: entry
    required property var destination
    property bool horizontal: false
    property bool compact: false
    signal choose(string deviceId)
    signal contact(var group)
    signal details(var device)
    sourceComponent: destination.kind === "separator" ? section
                   : destination.kind === "friend" ? friend : own
    Component {
        id: own
        PeerRow {
            device: entry.destination.device
            compact: entry.compact
            horizontal: entry.horizontal
            onActivated: id => entry.choose(id)
            onInformation: entry.details(device)
        }
    }
    Component {
        id: section
        Item {
            objectName: "friendDivider"
            implicitWidth: entry.horizontal ? 10 : 200
            implicitHeight: entry.horizontal ? 42 : entry.compact ? 19 : 32
            Divider {
                width: entry.horizontal ? 1 : parent.width - (entry.compact ? 8 : 14)
                height: entry.horizontal ? 22 : 1
                anchors.centerIn: parent
            }
            Rectangle {
                visible: !entry.horizontal
                color: entry.compact ? Theme.paper : Theme.panel
                width: label.implicitWidth + (entry.compact ? 7 : 12)
                height: label.implicitHeight
                x: entry.compact ? (parent.width - width) / 2 : 9
                anchors.verticalCenter: parent.verticalCenter
                Ink {
                    id: label
                    anchors.centerIn: parent
                    text: "好友"
                    color: Theme.muted
                    font.pixelSize: entry.compact ? 10 : 12
                }
            }
        }
    }
    Component {
        id: friend
        AbstractButton {
            id: user
            readonly property var friend: entry.destination
            readonly property bool selected: friend.ids.includes(desk.selectedDeviceId)
            readonly property bool small: entry.compact
            readonly property bool row: entry.horizontal
            objectName: "friend_" + friend.id
            hoverEnabled: true
            implicitHeight: row ? 42 : small ? 65 : 61
            implicitWidth: row ? small ? 59 : Math.min(194, identity.implicitWidth + 65) : 204
            Accessible.name: "好友 " + friend.name
            Accessible.description: friend.ids.length + " 台已绑定设备，" + friend.unread + " 条未读"
            onClicked: entry.contact(friend)
            TapHandler { acceptedButtons: Qt.RightButton; onTapped: entry.contact(user.friend) }
            background: Rectangle {
                radius: 11
                color: user.down || user.selected ? Theme.selected : user.hovered ? Theme.chip : "transparent"
                border.color: Theme.accent
                border.width: user.visualFocus ? 1 : 0
            }
            contentItem: Item {
                Rectangle {
                    id: profile
                    x: user.small ? (parent.width - width) / 2 : 8
                    y: user.small ? user.row ? 0 : 5 : (parent.height - height) / 2
                    width: user.row ? 23 : 34; height: width; radius: width / 2
                    color: Qt.alpha(Theme.accent, user.selected ? 0.18 : 0.1)
                    Glyph {
                        anchors.centerIn: parent
                        size: user.row ? 16 : 19; name: "person"; ink: Theme.accent
                    }
                    Rectangle {
                        anchors.right: parent.right; anchors.bottom: parent.bottom
                        width: 9; height: 9; radius: 5; border.width: 1.5
                        color: user.friend.online && desk.online ? Theme.good : Theme.muted
                        border.color: user.selected ? Theme.selected : Theme.paper
                    }
                }
                Ink {
                    id: identity
                    x: user.small ? 2 : user.row ? 37 : 54
                    y: user.small ? user.row ? 24 : 42 : user.row ? (parent.height - height) / 2 : 9
                    width: parent.width - x - (user.small ? 2 : user.friend.unread ? 31 : 10)
                    text: user.friend.name
                    color: user.selected ? Theme.accent : user.small ? Theme.muted : Theme.fg
                    font.pixelSize: user.small ? 11 : user.row ? 13 : 14
                    font.weight: user.selected || !user.small ? Font.DemiBold : Font.Normal
                    horizontalAlignment: user.small ? Text.AlignHCenter : Text.AlignLeft
                }
                Ink {
                    visible: !user.small && !user.row
                    x: identity.x; y: 32; width: identity.width
                    text: (user.friend.name !== user.friend.owner ? "@" + user.friend.owner + " · " : "") + user.friend.ids.length + " 台设备"
                    color: Theme.muted; font.pixelSize: 12
                }
                Rectangle {
                    visible: user.friend.unread > 0
                    color: Theme.accent
                    width: user.friend.unread > 99 ? 23 : 17; height: 17; radius: 9
                    x: parent.width - width - 3; y: user.small ? 1 : (parent.height - height) / 2
                    Ink {
                        anchors.centerIn: parent; font.pixelSize: 11
                        text: user.friend.unread > 99 ? "99+" : String(user.friend.unread)
                        color: Theme.accentInk
                    }
                }
            }
            Hint {
                show: user.hovered && !user.down
                text: user.friend.name + "  ·  @" + user.friend.owner + "  ·  " + user.friend.ids.length + " 台设备"
            }
            HoverHandler { cursorShape: Qt.PointingHandCursor }
        }
    }
}
