import QtQuick
import QtQuick.Controls.Basic
import "theme"

Rectangle {
    id: strip
    required property var host
    property bool compact: false
    property bool horizontal: false
    readonly property bool full: !compact && !horizontal
    readonly property bool roomy: full && height >= 480
    color: Theme.paper
    clip: true
    Field {
        id: filter
        visible: strip.full
        x: 12; y: 15
        glyph: "search"; placeholderText: "搜索设备或好友"; clearable: true
        width: Math.max(32, parent.width - 24); height: 36
    }
    Ink {
        visible: strip.full
        x: 19; y: 66
        text: "我的设备  " + desk.devices.filter(d => d.mine).length
        font.pixelSize: 12
        color: Theme.muted
    }
    ActionButton {
        visible: strip.full
        y: 58; x: parent.width - width - 11
        glyph: "add"; hint: "添加好友"; extent: 32
        onClicked: strip.host.invitations()
    }
    ListView {
        id: peers
        readonly property int margin: strip.compact ? 8 : 10
        readonly property int start: strip.full ? 95 : strip.horizontal ? 0 : 11
        x: margin
        y: strip.horizontal ? (strip.height - height) / 2 : start
        width: Math.max(1, strip.width - margin * 2 - (strip.compact && strip.horizontal ? 45 : 0))
        height: strip.horizontal ? 42 : Math.max(1, strip.height - start - (strip.roomy ? 113 : 47))
        clip: true
        spacing: strip.horizontal ? 5 : 4
        orientation: strip.horizontal ? ListView.Horizontal : ListView.Vertical
        boundsBehavior: Flickable.StopAtBounds
        ScrollBar.vertical: ScrollBar { policy: strip.horizontal ? ScrollBar.AlwaysOff : ScrollBar.AsNeeded }
        ScrollBar.horizontal: ScrollBar { policy: strip.horizontal ? ScrollBar.AsNeeded : ScrollBar.AlwaysOff }
        model: {
            if (!strip.visible) return []
            const term = strip.full ? filter.text.trim().toLowerCase() : ""
            const items = term ? desk.devices.filter(d => [d.name, d.owner, d.alias, d.platform, Theme.peerTag(d, desk.devices)]
                                      .join(" ").toLowerCase().includes(term)) : desk.devices
            return Theme.destinations(items)
        }
        delegate: DestinationRow {
            required property var modelData
            destination: modelData
            horizontal: strip.horizontal
            compact: strip.compact
            width: strip.horizontal ? implicitWidth : peers.width
            onChoose: id => strip.host.switchTo(id)
            onContact: group => strip.host.friendInfo(group)
            onDetails: device => strip.host.details(device)
        }
        WheelHandler {
            enabled: strip.horizontal && peers.contentWidth > peers.width
            acceptedDevices: PointerDevice.Mouse
            onWheel: event => {
                peers.contentX = Math.max(0, Math.min(peers.contentWidth - peers.width, peers.contentX - event.angleDelta.y))
                event.accepted = true
            }
        }
        Ink {
            visible: strip.full && peers.count === 0
            width: parent.width
            text: "没有匹配设备"
            color: Theme.muted; font.pixelSize: 12
            horizontalAlignment: Text.AlignHCenter
        }
    }
    Column {
        visible: strip.roomy
        width: Math.max(0, parent.width - 34)
        x: 17
        anchors.bottom: parent.bottom; anchors.bottomMargin: 14
        spacing: 8
        Ink {
            width: parent.width
            text: desk.quotaBytes > 0 ? ("云盘   " + desk.usedText + " / " + desk.quotaText) : "云盘"
            font.pixelSize: 12
            color: Theme.muted
        }
        Meter {
            visible: desk.quotaBytes > 0
            width: parent.width
            progress: desk.quotaBytes > 0 ? desk.usedBytes / desk.quotaBytes : 0
        }
        Divider { width: parent.width }
        OptionRow {
            width: parent.width
            glyph: "settings"
            text: desk.deviceName
            navigate: true
            onClicked: strip.host.accounts()
        }
    }
    ActionButton {
        visible: !strip.horizontal && !strip.roomy || strip.horizontal && strip.compact
        x: strip.horizontal ? parent.width - width - 11 : (parent.width - width) / 2
        y: strip.horizontal ? (parent.height - height) / 2 : parent.height - height - 6
        glyph: "grid"; hint: "全部设备  Ctrl+K"
        onClicked: strip.host.devices()
    }
    Divider {
        visible: !strip.horizontal
        width: 1; height: parent.height
        anchors.right: parent.right
    }
    Divider { visible: strip.horizontal && strip.compact; width: parent.width }
}
