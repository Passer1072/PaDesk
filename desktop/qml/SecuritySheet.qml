import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Layouts
import "theme"

Sheet {
    id: security
    objectName: "securitySheet"
    title: "账号安全"
    preferredWidth: 500
    inset: width<400 ? 12 : 20
    denseHeader: heightLimit<420
    helpText: "改密后其他设备需重新登录。在其他设备上若提示解锁本机密钥，请填写其原密码。所有授权设备均丢失时，可在新设备的待批准页申请恢复。"
    property ConfirmSheet prompt: ConfirmSheet {}
    property Sheet emergency: Sheet {
        id: emergency
        property string once: ""
        title: "一次性应急码"
        onClosed: once = ""
        Ink {
            width: parent.width; color: Theme.warning; wrapMode: Text.Wrap
            text: "仅显示一次，请离线妥善保管。原应急码已失效。"
        }
        TextEdit {
            width: parent.width; readOnly: true; selectByMouse: true
            text: emergency.once; textFormat: TextEdit.PlainText; wrapMode: TextEdit.WrapAnywhere
            color: Theme.fg; font.pixelSize: 18
        }
        ActionButton { width: parent.width; text: "已妥善保存"; kind: "soft"; onClicked: emergency.close() }
    }
    function clearPasswords() {
        current.clear(); current.conceal()
        next.clear(); next.conceal()
        repeat.clear(); repeat.conceal()
    }
    property Connections events: Connections {
        target: desk
        function onEmergencyCode(code) {
            if (!security.visible || !desk.owner) return
            security.emergency.once = code
            security.emergency.open()
        }
        function onPasswordChanged() { security.clearPasswords() }
        function onSessionChanged() { if (!desk.authenticated) security.close() }
    }
    onAboutToShow: { desk.clearError(); if (desk.owner) desk.refreshRecovery() }
    onClosed: { clearPasswords(); emergency.close(); prompt.close() }
    Ink { text: "修改密码"; font.weight: Font.DemiBold }
    Field {
        id: current; objectName: "currentPassword"
        width: parent.width; secret: true; placeholderText: "原密码"
    }
    Field {
        id: next; objectName: "newPassword"
        width: parent.width; secret: true; placeholderText: "新密码，至少 12 个字符"
    }
    Field {
        id: repeat; objectName: "repeatPassword"
        width: parent.width; secret: true; placeholderText: "重复新密码"
        invalid: !!text && text !== next.text
    }
    ActionButton {
        objectName: "changePassword"
        width: parent.width; text: "更新密码"; kind: "accent"
        enabled: !desk.busy && desk.driveReady && desk.online && current.text.length>0 &&
                 next.text.length>=12 && next.text===repeat.text && next.text!==current.text
        onClicked: security.prompt.ask("更新密码？","其他设备将退出登录。请保留原密码，以便解锁它们已有的本机记录。","确认更新",
            () => { desk.changePassword(current.text,next.text); security.clearPasswords() })
    }
    Ink {
        width: parent.width; visible: !!text; wrapMode: Text.Wrap; color: Theme.bad; font.pixelSize: 13
        text: desk.errorText || (repeat.invalid ? "两次输入的新密码不一致" : "")
    }
    Column {
        width: parent.width; visible: desk.owner; spacing: 10
        Divider { width: parent.width }
        RowLayout {
            width: parent.width
            Ink { text: "恢复申请"; font.weight: Font.DemiBold; Layout.fillWidth: true }
            ActionButton { glyph: "refresh"; hint: "刷新申请"; onClicked: desk.refreshRecovery() }
        }
        Ink { visible: !desk.recoveries.length; text: "暂无待处理申请"; font.pixelSize: 13; color: Theme.muted }
        Repeater {
            model: desk.recoveries
            Column {
                id: candidate
                required property var modelData
                width: parent.width; spacing: 4
                function decide(approve) {
                    const d=modelData
                    security.prompt.ask(approve?"指纹一致，批准恢复？":"拒绝本次申请？",
                        d.username+" · "+d.name+"\n"+d.fingerprint+
                        (approve?"\n需通过独立渠道核对申请人和设备指纹。批准后会撤销其他所有设备，申请人需在 10 分钟内用原密码重新登录。":""),
                        approve?"批准恢复":"拒绝",()=>desk.decideRecovery(d.id,approve),true)
                }
                Ink { width: parent.width; text: modelData.username+" · "+modelData.name; wrapMode: Text.Wrap }
                Ink { width: parent.width; text: modelData.fingerprint; color: Theme.muted; wrapMode: Text.WrapAnywhere; font.pixelSize: 12 }
                Row {
                    spacing: 5
                    ActionButton { text: "指纹一致，批准"; enabled: !desk.busy; kind: "soft"; onClicked: candidate.decide(true) }
                    ActionButton { text: "拒绝"; enabled: !desk.busy; tone: Theme.bad; onClicked: candidate.decide(false) }
                }
            }
        }
        ActionButton {
            objectName: "generateRecoveryCode"
            width: parent.width; text: "生成管理员一次性应急码"; kind: "outline"
            enabled: !desk.busy && desk.online && desk.driveReady
            onClicked: security.prompt.ask("生成新应急码？","生成后旧码立即失效。应急码仅显示一次，恢复账号时仍需原密码。",
                "生成",()=>desk.createRecoveryCode(),true)
        }
    }
}
