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
    readonly property bool tight: !horizontal && height < 350
    readonly property var rows: {
        if (!visible) return []
        const term = full ? filter.text.trim().toLowerCase() : ""
        const items = term ? desk.devices.filter(d => [d.name, d.owner, d.alias, d.platform, Theme.peerTag(d, desk.devices)]
                                  .join(" ").toLowerCase().includes(term)) : desk.devices
        return Theme.destinations(items, host.expandedFriendId, desk.devices)
    }
    property var byKey: ({})
    property bool reveal: false
    // Keep delegates and scroll/focus stable when unread counters or presence change.
    ListModel { id: destinations }
    function rebuild() {
        const next = {}
        const keys = rows.map(row => {
            const key = row.kind + ":" + (row.id || row.device?.id || "")
            next[key] = row
            return key
        })
        for (let i = destinations.count - 1; i >= 0; --i)
            if (!next[destinations.get(i).rowKey]) destinations.remove(i)
        byKey = next
        for (let i = 0; i < keys.length; ++i) {
            if (i < destinations.count && destinations.get(i).rowKey === keys[i]) continue
            let from = i + 1
            while (from < destinations.count && destinations.get(from).rowKey !== keys[i]) ++from
            if (from < destinations.count) destinations.move(from, i, 1)
            else destinations.insert(i, {rowKey: keys[i]})
        }
        if (reveal && visible && keys.length) {
            reveal = false
            const selected = keys.indexOf("device:" + host.peerId)
            const target = selected >= 0 ? selected : rows.findIndex(row =>
                                row.kind === "friend" && row.ids.includes(host.peerId))
            if (target >= 0) {
                peers.forceLayout()
                peers.positionViewAtIndex(target, ListView.Contain)
            }
        }
    }
    function showSelection() { reveal = true; Qt.callLater(rebuild) }
    onRowsChanged: Qt.callLater(rebuild)
    onVisibleChanged: if (visible) showSelection()
    onWidthChanged: if (visible && horizontal) showSelection()
    onHeightChanged: if (visible && !horizontal) showSelection()
    Component.onCompleted: showSelection()
    Connections {
        target: strip.host
        function onPeerIdChanged() { strip.showSelection() }
        function onExpandedFriendIdChanged() { strip.showSelection() }
    }
    color: Theme.paper
    clip: true
    Field {
        id: filter
        objectName: "filterDevices"
        visible: strip.full
        x: 12; y: 15
        glyph: "search"; placeholderText: "搜索设备或好友"; clearable: true
        width: Math.max(32, parent.width - 24); height: 36
    }
    Ink {
        visible: strip.full && !strip.tight
        x: 19; y: 66
        text: "我的设备  " + desk.devices.filter(d => d.mine).length
        font.pixelSize: 12
        color: Theme.muted
    }
    ActionButton {
        visible: strip.full && !strip.tight
        y: 58; x: parent.width - width - 11
        glyph: "add"; hint: "添加好友"; extent: 32
        onClicked: strip.host.invitations()
    }
    ListView {
        id: peers
        objectName: "friendList"
        readonly property int margin: strip.compact ? 8 : 10
        readonly property int start: strip.full ? (strip.tight ? 56 : 95) : strip.horizontal ? 0 : 11
        readonly property int rowHeight: strip.compact ? (strip.tight ? 59 : 67) : (strip.tight ? 46 : 61)
        readonly property int available: Math.max(1, strip.height - start - (strip.roomy ? 113 : 47))
        x: margin
        y: strip.horizontal ? (strip.height - height) / 2 : start
        width: Math.max(1, strip.width - margin * 2 - (strip.compact && strip.horizontal ? 45 : 0))
        height: strip.horizontal ? 42 : strip.tight
                ? Math.max(1, Math.floor((available + spacing) / (rowHeight + spacing))) * (rowHeight + spacing) - spacing
                : available
        clip: true
        spacing: strip.horizontal ? 5 : 4
        orientation: strip.horizontal ? ListView.Horizontal : ListView.Vertical
        boundsBehavior: Flickable.StopAtBounds
        ScrollBar.vertical: ScrollBar { policy: strip.horizontal ? ScrollBar.AlwaysOff : ScrollBar.AsNeeded }
        ScrollBar.horizontal: ScrollBar { policy: strip.horizontal ? ScrollBar.AsNeeded : ScrollBar.AlwaysOff }
        model: destinations
        delegate: DestinationRow {
            required property string rowKey
            destination: strip.byKey[rowKey]
            horizontal: strip.horizontal
            compact: strip.compact || (strip.horizontal && peers.width < 240)
            tight: strip.tight
            width: strip.horizontal ? Math.min(implicitWidth, Math.max(1, peers.width)) : peers.width
            onChoose: id => strip.host.switchTo(id)
            onContact: group => strip.host.toggleFriend(group)
            onManage: group => strip.host.friendInfo(group)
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
