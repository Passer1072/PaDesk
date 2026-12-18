import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Layouts

Sheet {
    id: friend
    objectName: "friendSheet"
    required property var host
    property string account: ""
    property string fallbackDevice: ""
    property bool editing: false
    property var chooser: null
    readonly property var peers: desk.devices.filter(d => !d.mine && !d.pending &&
            (account ? d.ownerId === account : d.id === fallbackDevice) &&
            (!chooser || chooser.filtered.some(other => other.id === d.id)))
    readonly property var first: peers[0] || ({})
    readonly property string name: first.alias || first.owner || "好友"
    title: name
    subtitle: (first.alias ? "@" + first.owner + " · " : "") + peers.length + " 台已绑定设备"
    helpText: first.accountFriend
        ? "好友、备注、置顶和上次打开的好友设备随账号同步。备注仅自己可见。聊天记录和草稿按设备保留。文件直连需逐台授权。"
        : "选择具体设备进入会话。好友只能使用已绑定设备互发消息和文件。备注仅自己可见。"
    function showFor(group, picker = null) {
        account = group.ownerId || ""
        fallbackDevice = group.ids[0]
        chooser = picker
        editing = false
        if (peers.length) open()
    }
    function choose(id) {
        if (!peers.some(d => d.id === id)) return
        const previous = chooser
        close()
        if (previous) previous.choose(id)
        else host.switchTo(id)
    }
    function updateAlias() {
        if (!account || !editing || !validAlias()) return
        desk.renameContact(account, note.text.trim())
        editing = false
    }
    function validAlias() {
        return !/[\u0000-\u001f\u007f-\u009f]/.test(note.text) && note.text.trim() !== (first.alias || "")
    }
    onClosed: { chooser = null; editing = false; note.clear() }
    onPeersChanged: if (visible && !peers.length) close()
    ListView {
        id: devices
        width: parent.width
        height: Math.min(Math.max(64, count * 64), Math.max(103, Math.min(338, friend.host.height - 275)))
        model: friend.visible ? friend.peers : []
        spacing: 3; clip: true
        boundsBehavior: Flickable.StopAtBounds
        ScrollBar.vertical: ScrollBar { policy: ScrollBar.AsNeeded }
        delegate: PeerRow {
            required property var modelData
            device: modelData
            width: devices.width - 4
            onActivated: id => friend.choose(id)
            onInformation: if (!friend.chooser) friend.host.details(device)
        }
    }
    Column {
        visible: !!friend.account && !friend.chooser
        width: parent.width
        spacing: 5
        Divider { width: parent.width }
        OptionRow {
            objectName: "editFriendAlias"
            visible: !friend.editing
            width: parent.width
            glyph: "pencil"; text: "设置备注"
            onClicked: {
                note.text = friend.first.alias || ""
                friend.editing = true
                note.forceActiveFocus()
                note.selectAll()
            }
        }
        RowLayout {
            visible: friend.editing
            width: parent.width
            spacing: 6
            Field {
                id: note
                objectName: "friendAlias"
                Layout.fillWidth: true; Layout.minimumWidth: 70
                placeholderText: "清空可恢复账号名"
                maximumLength: 40
                clearable: true
                onAccepted: friend.updateAlias()
            }
            ActionButton {
                objectName: "saveFriendAlias"
                text: "保存"; kind: "accent"
                enabled: friend.validAlias() && !desk.busy
                onClicked: friend.updateAlias()
            }
            ActionButton {
                glyph: "x"; hint: "取消编辑"; extent: 34
                onClicked: friend.editing = false
            }
        }
        OptionRow {
            objectName: "deleteFriend"
            width: parent.width
            text: "删除好友"; glyph: "trash"; destructive: true
            onClicked: {
                const owner = friend.account
                friend.host.confirm("删除好友 " + friend.name + "？",
                    "将解除双方账号之间的全部设备绑定，并删除双方备注。已归档文件保留。重新添加需要新的好友码。",
                    "删除好友", () => {
                        if (owner && owner === friend.account) { friend.close(); desk.removeFriend(owner) }
                    }, true)
            }
        }
    }
}
