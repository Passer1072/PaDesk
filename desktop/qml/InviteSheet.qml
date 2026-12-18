import QtQuick
import "theme"

Sheet {
    id: invite
    required property var host
    property bool requesting: false
    objectName: "inviteSheet"
    title: "添加好友"
    helpText: "好友码用于绑定两台设备，不授予远控或服务器管理权限。成员邀请码用于注册独立账号。"
    onAboutToShow: {
        requesting = false
        desk.clearInvite()
        code.clear()
    }
    onClosed: {
        requesting = false
        desk.clearInvite()
        code.clear()
    }
    Field {
        id: code
        objectName: "friendCode"
        glyph: "link"
        width: parent.width
        placeholderText: "输入对方分享的好友码"
        maximumLength: 512
        clearable: true
        onAccepted: if (accept.enabled) accept.click()
    }
    ActionButton {
        id: accept
        width: parent.width
        objectName: "acceptInvite"
        text: "绑定这台设备"
        kind: "accent"
        enabled: !!code.text.trim() && !desk.busy
        onClicked: {
            const value = code.text.trim()
            invite.host.confirm("使用好友码绑定设备？", "本机「" + desk.deviceName + "」将与邀请码对应设备建立文件会话。", "确认绑定", () => {
                desk.acceptInvite(value)
                code.clear()
                invite.close()
            })
        }
    }
    Divider { width: parent.width }
    OptionRow {
        width: parent.width
        objectName: "createFriendCode"
        text: "生成我的好友码"
        glyph: "invite"
        navigate: true
        enabled: !desk.busy
        onClicked: {
            invite.requesting = true
            desk.clearInvite()
            desk.createInvite()
        }
    }
    OptionRow {
        visible: desk.owner
        objectName: "createMemberCode"
        width: parent.width
        text: "邀请新成员注册"
        hint: "生成一次性成员码，允许对方创建独立账号。"
        glyph: "key"
        navigate: true
        enabled: !desk.busy
        onClicked: {
            invite.requesting = true
            desk.clearInvite()
            desk.createMemberInvite()
        }
    }
    Rectangle {
        width: parent.width
        height: output.implicitHeight + 26
        color: Theme.paper
        radius: 12
        visible: invite.requesting && !!desk.inviteCode
        Column {
            id: output
            width: parent.width - 26
            anchors.centerIn: parent
            spacing: 9
            Ink { text: desk.inviteKind === "member" ? "成员注册邀请码" : "好友码"; color: Theme.muted; font.pixelSize: 13 }
            Ink {
                text: desk.inviteCode
                objectName: "createdCode"
                width: parent.width
                color: Theme.accent; font.pixelSize: 18; font.weight: Font.DemiBold
                wrapMode: Text.WrapAnywhere
            }
            Ink {
                width: parent.width
                text: (desk.inviteExpires ? desk.inviteExpires + " 前有效。" : "") + "请仅向可信的人分享。"
                color: Theme.muted
                font.pixelSize: 12
                wrapMode: Text.Wrap
            }
            ActionButton {
                width: parent.width
                glyph: "copy"; kind: "soft"
                text: "复制邀请码"
                onClicked: invite.host.copy(desk.inviteCode)
            }
        }
        onVisibleChanged: if (visible) Qt.callLater(() => invite.reveal(output))
    }
}
