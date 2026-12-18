import QtQuick
import QtQuick.Controls.Basic
import "theme"

Loader {
    id: entry
    required property var destination
    property bool horizontal: false
    property bool compact: false
    property bool tight: false
    signal choose(string deviceId)
    signal contact(var group)
    signal manage(var group)
    signal details(var device)
    sourceComponent: !destination ? null : destination.kind === "separator" ? section
                   : destination.kind === "friend" ? friend : own
    Component {
        id: own
        PeerRow {
            device: entry.destination?.device || ({})
            nested: !!entry.destination?.nested
            compact: entry.compact
            tight: entry.tight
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
            readonly property var friend: entry.destination || ({ids: []})
            readonly property bool selected: friend.ids.includes(desk.selectedDeviceId)
            readonly property bool small: entry.compact
            readonly property bool row: entry.horizontal
            readonly property bool expanded: !!friend.expanded
            readonly property bool detailed: !small && !row
            readonly property bool twoLines: small && !row && caption.advanceWidth > width - 4
            TextMetrics { id: caption; font: identity.font; text: identity.text }
            readonly property int menuSpace: detailed ? 36 : 0
            property string pressedAccount: ""
            property bool managed: false
            objectName: "friend_" + friend.id
            hoverEnabled: true
            focusPolicy: Qt.StrongFocus
            implicitHeight: row ? 42 : small ? (entry.tight ? 59 : 65) : (entry.tight ? 46 : 61)
            implicitWidth: row ? small ? Math.min(124, Math.max(59, Math.ceil(caption.advanceWidth) + 8))
                                      : Math.min(208, Math.max(96, caption.advanceWidth + 74)) : 204
            Accessible.name: "好友 " + friend.name
            Accessible.description: (expanded ? "已展开，" : "已收起，") + friend.total
                                   + " 台已绑定设备，" + friend.unread + " 条未读。长按管理好友"
            onPressed: { pressedAccount = friend.id; managed = false }
            onClicked: if (!managed && (!pressedAccount || pressedAccount === friend.id)) entry.contact(friend)
            onPressAndHold: {
                if (pressedAccount !== friend.id) return
                managed = true
                entry.manage(friend)
            }
            Keys.onReturnPressed: entry.contact(friend)
            Keys.onEnterPressed: entry.contact(friend)
            Keys.onMenuPressed: entry.manage(friend)
            Keys.onPressed: event => {
                if (event.key === Qt.Key_F10 && (event.modifiers & Qt.ShiftModifier)) {
                    event.accepted = true
                    entry.manage(friend)
                } else if (!row && ((event.key === Qt.Key_Right && !expanded) ||
                                    (event.key === Qt.Key_Left && expanded))) {
                    event.accepted = true
                    entry.contact(friend)
                }
            }
            TapHandler {
                // Touch points have no mouse button. A normal tap must only navigate.
                acceptedDevices: PointerDevice.Mouse | PointerDevice.TouchPad | PointerDevice.Stylus
                acceptedButtons: Qt.RightButton
                onTapped: entry.manage(user.friend)
            }
            background: Rectangle {
                radius: 11
                color: user.down || user.selected && !user.expanded ? Theme.selected
                       : user.hovered || user.expanded ? Theme.chip : "transparent"
                border.color: Theme.accent
                border.width: user.visualFocus ? 1 : 0
            }
            contentItem: Item {
                Glyph {
                    x: user.small ? 0 : 2
                    y: user.small ? user.row ? 5 : 15 : (parent.height - height) / 2
                    name: user.expanded ? "down" : "right"
                    size: user.small ? 12 : 14
                    ink: user.selected ? Theme.accent : Theme.muted
                }
                Rectangle {
                    id: profile
                    objectName: "friendAvatar_" + user.friend.id
                    x: user.small ? Math.floor((parent.width - width) / 2)
                                   - (user.friend.unread > 99 && parent.width < 66 ? 3 : 0) : 16
                    y: user.small ? user.row ? 2 : 5 : (parent.height - height) / 2
                    width: user.row ? 23 : user.twoLines ? 26 : user.small ? 32 : 31; height: width; radius: width / 2
                    color: Qt.alpha(Theme.accent, user.selected ? 0.18 : 0.1)
                    Glyph {
                        anchors.centerIn: parent
                        size: user.row ? 16 : 19; name: "person"; ink: Theme.accent
                    }
                    Rectangle {
                        objectName: "friendStatus_" + user.friend.id
                        anchors.right: parent.right; anchors.bottom: parent.bottom
                        width: user.row ? 8 : 9; height: width; radius: 5; border.width: 1.5
                        color: user.friend.online && desk.online ? Theme.good : Theme.muted
                        border.color: user.selected ? Theme.selected : Theme.paper
                    }
                }
                Ink {
                    id: identity
                    objectName: "friendName_" + user.friend.id
                    x: user.small ? 2 : Math.max(profile.x + profile.width + 9,
                        unreadBadge.visible ? unreadBadge.x + unreadBadge.width + 5 : 0)
                    y: user.small ? user.row ? 25 : user.twoLines ? 31 : entry.tight ? 39 : 42
                                  : user.row ? (parent.height - height) / 2 : entry.tight ? 4 : 9
                    width: Math.max(0, parent.width - x - user.menuSpace - (user.row && !user.small ? 6 : 2))
                    height: !user.small ? 20 : user.row ? 17 : user.twoLines ? (entry.tight ? 28 : 34) : (entry.tight ? 20 : 23)
                    maximumLineCount: user.twoLines ? 2 : 1
                    wrapMode: user.twoLines ? Text.WrapAnywhere : Text.NoWrap
                    text: user.friend.name
                    color: user.selected ? Theme.accent : user.small ? Theme.muted : Theme.fg
                    font.pixelSize: user.small ? 11 : user.row ? 13 : 14
                    font.weight: user.selected || !user.small ? Font.DemiBold : Font.Normal
                    horizontalAlignment: user.small ? Text.AlignHCenter : Text.AlignLeft
                }
                Ink {
                    objectName: "friendSummary_" + user.friend.id
                    visible: !user.small && !user.row
                    x: identity.x; y: entry.tight ? 24 : 32; width: identity.width
                    text: user.friend.total + " 台设备"
                    color: Theme.muted; font.pixelSize: 12
                }
                Rectangle {
                    id: unreadBadge
                    visible: user.friend.unread > 0
                    objectName: "friendUnread_" + user.friend.id
                    color: Theme.unread
                    height: user.row && user.small ? 16 : 17; radius: height / 2
                    width: Math.max(height, Math.ceil(unreadCount.implicitWidth) + 6)
                    x: Math.min(parent.width - width - 1, profile.x + Math.round(profile.width * 0.77))
                    y: Math.max(0, Math.floor(profile.y - 6))
                    Ink {
                        id: unreadCount
                        objectName: "friendUnreadText_" + user.friend.id
                        anchors.centerIn: parent; font.pixelSize: user.friend.unread > 99 || user.row && user.small ? 10 : 11
                        font.weight: Font.DemiBold
                        text: user.friend.unread > 99 ? "99+" : String(user.friend.unread)
                        color: "#ffffff"
                    }
                }
                ActionButton {
                    visible: user.detailed
                    objectName: "manageFriend_" + user.friend.id
                    anchors.right: parent.right
                    anchors.verticalCenter: parent.verticalCenter
                    glyph: "more"; extent: 35; hint: "管理好友"
                    onClicked: entry.manage(user.friend)
                }
            }
            Hint {
                show: user.hovered && !user.down
                text: user.friend.name + (user.friend.owner && user.friend.name !== user.friend.owner ? "  ·  @" + user.friend.owner : "")
                      + "  ·  " + user.friend.total + " 台设备"
                      + (user.detailed ? "" : "\n右键或长按管理好友")
            }
            HoverHandler { cursorShape: Qt.PointingHandCursor }
        }
    }
}
