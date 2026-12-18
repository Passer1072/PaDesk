import QtQuick
import QtQuick.Controls.Basic
import "theme"

Sheet {
    id: chooser
    required property var host
    property var forwarding: null
    property var driveIds: []
    property string fromId: ""
    readonly property var filtered: {
        if (!visible) return []
        const q = search.text.trim().toLowerCase()
        return desk.devices.filter(d => (!forwarding || d.id !== fromId)
            && (!q || [d.name, d.owner, d.alias, d.platform, Theme.peerTag(d, desk.devices)].join(" ").toLowerCase().includes(q)))
    }
    title: driveIds.length ? "发送云盘文件" : forwarding ? "转发到设备" : "全部设备"
    subtitle: forwarding ? (forwarding.fileName || forwarding.text || "").slice(0, 64) : ""
    objectName: "deviceChooser"
    denseHeader: heightLimit < 440
    inset: width < 400 ? 12 : 20
    startGap: denseHeader ? 6 : 14
    endGap: denseHeader ? 6 : inset
    bodyGap: denseHeader ? 6 : 12

    function showFor(message = null, files = []) {
        forwarding = message
        driveIds = files.slice()
        fromId = host.peerId
        search.clear()
        open()
        search.forceActiveFocus()
    }
    function choose(id) {
        const d = filtered.find(x => x.id === id)
        if (!d) return
        const m = forwarding
        const files = driveIds.slice()
        const sourceId = fromId
        close()
        if (files.length) {
            const owner = Theme.peerIdentity(d, Theme.peerTag(d, desk.devices))
            host.confirm("发送到 " + d.name + "？", owner + " · " + d.platform + "\n共 " + files.length + " 项",
                         "确认发送", () => {
                             if (desk.devices.some(x => x.id === id)) desk.sendLibraryTo(files, id)
                         })
        } else if (m) {
            const tag = Theme.peerTag(d, desk.devices)
            const owner = tag ? Theme.peerIdentity(d, tag) : d.mine ? "我的设备" : "好友 " + d.owner
            host.confirm("转发到 " + d.name + "？",
                         owner + " · " + d.platform + "\n" + (m.fileName || m.text || ""),
                         "确认转发", () => {
                             if (host.stillSelected(sourceId) && desk.devices.some(x => x.id === id))
                                 desk.forward(m.id, id)
                         })
        } else host.switchTo(id)
    }
    onClosed: { forwarding = null; driveIds = [] }
    Field {
        id: search
        objectName: "findDevice"
        width: parent.width
        height: chooser.denseHeader ? 36 : 42
        topPadding: chooser.denseHeader ? 5 : 10
        bottomPadding: topPadding
        glyph: "search"
        clearable: true
        placeholderText: "搜索设备名称、好友、系统或编号"
        onAccepted: if (chooser.filtered.length === 1) chooser.choose(chooser.filtered[0].id)
    }
    ListView {
        id: list
        width: parent.width
        readonly property real budget: chooser.heightLimit - chooser.headerHeight - chooser.startGap
              - chooser.endGap - search.height - chooser.bodyGap
              - (invite.visible ? invite.height + chooser.bodyGap : 0)
        height: Math.max(1, Math.min(6, count, Math.floor((budget + spacing) / (61 + spacing)))) * (61 + spacing) - spacing
        snapMode: ListView.SnapToItem
        // This is the explicit destination picker. Keep concrete devices
        // searchable in one step, even when the sidebar groups friends.
        model: chooser.filtered
        clip: true; spacing: 4
        boundsBehavior: Flickable.StopAtBounds
        ScrollBar.vertical: ScrollBar { policy: ScrollBar.AsNeeded }
        delegate: PeerRow {
            required property var modelData
            device: modelData
            width: list.width
            onActivated: id => chooser.choose(id)
            onInformation: if (!chooser.forwarding && !chooser.driveIds.length) chooser.host.details(device)
        }
        Ink {
            visible: list.count === 0
            anchors.centerIn: parent
            text: chooser.forwarding ? "暂无可转发的其他设备" : "没有匹配设备"
            color: Theme.muted
        }
    }
    ActionButton {
        id: invite
        extent: chooser.denseHeader ? 34 : 38
        visible: !chooser.forwarding && !chooser.driveIds.length
        width: parent.width
        glyph: "invite"; text: "添加好友或邀请成员"; kind: "soft"
        onClicked: { chooser.close(); chooser.host.invitations() }
    }
}
