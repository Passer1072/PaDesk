import QtQuick
import "theme"

Sheet {
    id: detail
    objectName: "deviceSheet"
    property SecuritySheet security: SecuritySheet {}
    required property var host
    property string target: ""
    readonly property bool local: !!target && target === desk.deviceId
    readonly property var peer: local
        ? { id: desk.deviceId, name: desk.deviceName, mine: true, fingerprint: desk.fingerprint, online: desk.online }
        : desk.devices.concat(desk.pendingDevices).find(d => d.id === target) || ({})
    readonly property bool pending: !!peer.pending || desk.pendingDevices.some(d => d.id === target)
    readonly property bool contact: !local && !pending && !!peer.id && peer.mine === false
    helpText: contact ? "文件直连只适用于这两台设备。双方允许后，连接时对方可能看到你的公网和局域网 IP。关闭后仍可使用家庭归档，直连不会授予远程控制权限。" : ""
    title: local ? "本机信息" : pending ? "核对新设备" : "设备详情"
    subtitle: (peer.mine ? "我的设备" : (peer.owner || "好友")) + (peer.platform ? " · " + peer.platform : "")

    function showFor(d) {
        target = d.id
        nameField.text = peer.name || ""
        open()
    }
    onPeerChanged: if (visible && !peer.id) close()
    Ink {
        width: parent.width
        text: detail.peer.name || ""
        font.pixelSize: 17
        font.weight: Font.DemiBold
        wrapMode: Text.Wrap
    }
    Ink {
        visible: !detail.pending && !detail.local && !!detail.peer.lastSeen
        width: parent.width
        text: "最近在线  " + (detail.peer.lastSeen || "")
        color: Theme.muted; font.pixelSize: 13
    }
    Column {
        width: parent.width
        visible: !!detail.peer.fingerprint || detail.pending
        spacing: 8
        Ink { text: "设备公钥指纹"; color: Theme.muted; font.pixelSize: 12 }
        Ink {
            width: parent.width
            text: detail.peer.fingerprint || "指纹不可用，请稍后重试。"
            wrapMode: Text.WrapAnywhere
            font.pixelSize: 13
        }
        Ink {
            visible: detail.pending
            text: "请与新设备屏幕上的指纹逐字核对。" + (desk.accountFriends
                  ? "批准后，它将可以访问当前账号、查看好友并与好友聊天。"
                  : "批准后，它将可以访问当前账号。")
            color: Theme.warning
            wrapMode: Text.Wrap
            width: parent.width
            font.pixelSize: 13
        }
    }
    ActionButton {
        visible: detail.pending
        enabled: !!detail.peer.fingerprint && !desk.busy
        objectName: "approveDevice"
        width: parent.width; kind: "accent"; glyph: "shield"; text: "指纹一致，批准设备"
        onClicked: {
            const id = detail.target
            const fp = detail.peer.fingerprint
            detail.host.confirm("确认批准这台设备？", detail.peer.name + "\n" + fp, "批准", () => {
                if (detail.target === id && detail.pending && detail.peer.fingerprint === fp) {
                    detail.close()
                    desk.approveDevice(id)
                } else detail.host.alert("设备信息已变化，请重新核对。")
            })
        }
    }
    Column {
        width: parent.width
        visible: detail.peer.mine === true && !detail.pending
        spacing: 9
        Field {
            id: nameField
            objectName: "editDeviceName"
            width: parent.width
            placeholderText: "设备名称"; glyph: "pencil"
            maximumLength: 64
            onAccepted: if (rename.enabled) rename.click()
        }
        ActionButton {
            id: rename
            objectName: "renameDevice"
            width: parent.width
            text: "保存设备名称"
            kind: "soft"
            enabled: !!nameField.text.trim() && nameField.text.trim() !== detail.peer.name && !desk.busy
            onClicked: { desk.renameDevice(detail.target, nameField.text.trim()); detail.close() }
        }
    }
    Column {
        width: parent.width
        visible: detail.contact
        spacing: 6
        Ink {
            width: parent.width
            text: "本机与此设备直连 · " + (detail.peer.directAllowed ? "双方已允许" :
                  detail.peer.directRequested ? "等待对方同意" : "未允许")
            color: Theme.muted
            font.pixelSize: 13
            wrapMode: Text.Wrap
        }
        ActionButton {
            width: parent.width
            objectName: "toggleDirectFiles"
            enabled: detail.contact && !desk.busy && !!detail.peer.fingerprint
            kind: "soft"
            glyph: "shield"
            text: detail.peer.directRequested ? "撤销文件直连" : "允许文件直连"
            onClicked: {
                const id = detail.target
                const fp = detail.peer.fingerprint
                const allow = !detail.peer.directRequested
                const message = allow
                    ? "仅限本机与“" + detail.peer.name + "”。双方同意后，连接时会向对方披露公网和局域网 IP。你可以随时撤销。"
                    : "停止与“" + detail.peer.name + "”的文件直连。已托管的附件仍可从家庭归档下载。"
                detail.host.confirm(text + "？", message, allow ? "允许" : "撤销", () => {
                    if (detail.contact && detail.target === id && detail.peer.fingerprint === fp &&
                            !!detail.peer.directRequested !== allow)
                        desk.setDirectAllowed(id, allow)
                    else detail.host.alert("设备或授权状态已变化，请重新核对。")
                }, !allow)
            }
        }
    }
    OptionRow {
        width: parent.width
        visible: !detail.pending && !detail.local
        objectName: "togglePin"
        text: detail.peer.pinned ? "取消置顶" : "置顶会话"
        glyph: "pin"
        onClicked: { desk.pinDevice(detail.target, !detail.peer.pinned); detail.close() }
    }
    OptionRow {
        visible: detail.contact && !!detail.peer.ownerId
        width: parent.width
        objectName: "manageFriend"
        text: "管理好友"; glyph: "person"; navigate: true
        onClicked: {
            const d = detail.peer
            if (!d.id || !d.ownerId || d.mine) return
            detail.close()
            detail.host.friendInfo({ownerId: d.ownerId, ids: [d.id]})
        }
    }
    OptionRow {
        visible: detail.local && desk.canRecover
        width: parent.width
        objectName: "accountSecurity"
        text: "账号安全"; glyph: "shield"; navigate: true
        onClicked: detail.security.open()
    }
    OptionRow {
        visible: desk.historySync && !detail.local && !detail.pending && !!detail.peer.mine
        width: parent.width
        objectName: "logoutDevice"
        text: "让设备下线"; glyph: "lock"
        onClicked: {
            const d = detail.peer
            detail.host.confirm("让设备下线？", d.name + "\n退出此设备的所有会话，保留授权和聊天记录。下次可凭密码登录。",
                "下线", () => {
                    if (detail.target !== d.id || detail.peer.fingerprint !== d.fingerprint) return
                    detail.close()
                    desk.logoutDevice(d.id)
                })
        }
    }
    OptionRow {
        visible: !detail.local
        width: parent.width
        objectName: "removeDevice"
        destructive: true
        text: detail.pending ? "拒绝此设备" : detail.peer.mine ? "删除设备授权" : "解除此设备绑定"
        glyph: "x"
        onClicked: {
            const d = detail.peer
            const owned = detail.pending || d.mine
            const effect = owned ? (desk.historySync ? "退出所有会话并移除授权。再次登录需要批准，设备已有的本机记录不会被远程删除。" : "此设备将无法以当前身份连接服务器。")
                : d.accountFriend ? "这台好友设备将与本账号的全部设备断开。其他好友设备和已归档文件保留。重新配对需要新的好友码。"
                : "仅解除当前两台设备的会话，保留其他设备绑定和归档。"
            const label = owned ? d.name : d.name + " · " + Theme.peerIdentity(d, Theme.peerTag(d, desk.devices))
            detail.host.confirm(text + "？", label + "\n" + effect, owned ? "确认" : "确认解绑", () => {
                                    if (!detail.peer.id || detail.target !== d.id ||
                                            detail.peer.fingerprint !== d.fingerprint || detail.peer.accountFriend !== d.accountFriend) {
                                        detail.host.alert("设备或授权状态已变化，请重新核对。")
                                        return
                                    }
                                    detail.close()
                                    if (owned) desk.revokeDevice(d.id)
                                    else desk.removeContact(d.id)
                                }, true)
        }
    }
}
