import QtQuick
import "theme"

// Dragged files always go to the device's own chat inbox. A desktop frame is
// not a filesystem, and nothing is sent across the remote-input channels.
DropArea {
    id: drop
    required property var host
    required property var device
    property var session: null
    property string targetId: ""
    property string targetName: ""
    property string targetIdentity: ""
    enabled: !!device?.id && !desk.recording
    function localPaths(urls) {
        const paths = Array.from(urls).map(url => String(url))
        return paths.length && paths.every(path => /^file:/i.test(path)) ? paths : []
    }
    onEntered: drag => {
        if (session) session.release()
        drag.accepted = drag.hasUrls && localPaths(drag.urls).length > 0
        if (!drag.accepted) return
        targetId = device.id
        const tag = Theme.peerTag(device, desk.devices)
        targetName = device.name + (tag && device.platform ? " · " + device.platform : "")
        targetIdentity = Theme.peerIdentity(device, tag) + (!tag && device.platform ? " · " + device.platform : "")
    }
    onDropped: event => {
        const id = targetId
        const paths = localPaths(event.urls)
        if (!paths.length || !id || device.id !== id || (session && (!session.viewer || session.targetId !== id))) {
            event.accepted = false
            host.alert("目标设备已改变，请重新选择。")
            return
        }
        if (session) session.conversation()
        if (!host.stillSelected(id)) { event.accepted = false; return }
        const names = paths.slice(0, 5).map(p => {
            try { return decodeURIComponent(p.replace(/\/$/, "").split("/").pop()) }
            catch (e) { return p.split("/").pop() }
        })
        event.accept(Qt.CopyAction)
        const owner = host
        owner.confirm("发送到 " + targetName + "？", targetIdentity + "\n共 " + paths.length + " 项\n"
                      + names.join("\n") + (paths.length > 5 ? "\n…" : ""),
                      "发送附件", () => { if (owner.stillSelected(id)) desk.sendFilesTo(paths, id) })
    }
    Rectangle {
        anchors.fill: parent
        anchors.margins: 8
        visible: drop.containsDrag
        color: Qt.alpha(Theme.panel, 0.97)
        border.width: 2; border.color: Theme.accent; radius: 14
        Column {
            anchors.centerIn: parent; width: parent.width - 24; spacing: 8
            Glyph { visible: drop.height > 134; anchors.horizontalCenter: parent.horizontalCenter; name: "upload"; ink: Theme.accent; size: 32 }
            Ink {
                width: parent.width; text: "发送到 " + drop.targetName + " 的会话"
                color: Theme.accent; font.weight: Font.DemiBold
                horizontalAlignment: Text.AlignHCenter
            }
            Ink {
                width: parent.width; text: drop.targetIdentity
                elide: Text.ElideMiddle; font.pixelSize: 12
                horizontalAlignment: Text.AlignHCenter; color: Theme.muted
            }
        }
    }
}
