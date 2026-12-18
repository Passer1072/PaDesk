import QtQuick
import QtQuick.Layouts
import "theme"

Sheet {
    id: account
    objectName: "accountSheet"
    required property var host
    title: "账号与设备"
    subtitle: (desk.displayName || desk.loginName) + (desk.owner ? "  ·  所有者" : "")
    preferredWidth: 474
    property QuotaSheet memberQuotas: QuotaSheet {}
    onAboutToShow: if (desk.owner && desk.canRecover) desk.refreshRecovery()
    OptionRow {
        objectName: "manageMemberQuotas"
        visible: desk.owner
        width: parent.width
        text: "成员容量"
        glyph: "cloud"; navigate: true
        onClicked: if (desk.owner) account.memberQuotas.open()
    }
    Column {
        width: parent.width
        spacing: 5
        visible: desk.pendingDevices.length > 0
        Ink { color: Theme.warning; text: "待批准设备"; font.pixelSize: 13; font.weight: Font.DemiBold }
        Repeater {
            model: account.visible ? desk.pendingDevices : []
            delegate: OptionRow {
                required property var modelData
                objectName: "pending_" + modelData.id
                width: parent.width
                glyph: "shield"
                text: modelData.name
                detail: modelData.platform + " · 核对公钥指纹后批准"
                navigate: true
                onClicked: account.host.details(modelData)
            }
        }
        Divider { width: parent.width }
    }
    Column {
        width: parent.width
        spacing: 3
        OptionRow {
            width: parent.width
            objectName: "openLocalDevice"
            text: desk.deviceName
            detail: "本机"
            glyph: "pc"; navigate: true
            onClicked: account.host.details({id: desk.deviceId})
        }
        OptionRow {
            width: parent.width
            objectName: "openAccountSecurity"
            text: "账号安全"; glyph: "shield"; navigate: true
            detail: desk.owner && desk.recoveries?.length ? "待处理恢复申请 " + desk.recoveries.length : ""
            visible: !!desk.canRecover
            onClicked: account.host.securityPanel()
        }
        OptionRow {
            width: parent.width
            objectName: "openAccountStorage"
            text: "存储管理"; glyph: "cloud"; navigate: true
            onClicked: account.host.storagePanel()
        }
        OptionRow {
            width: parent.width
            text: "添加好友" + (desk.owner ? "或邀请成员" : "")
            objectName: "accountInvite"
            glyph: "invite"; navigate: true
            onClicked: account.host.invitations()
        }
        OptionRow {
            width: parent.width
            text: "外观与布局"
            detail: Theme.names[Theme.layoutIndex] + "布局 · " + Theme.names[Theme.paletteIndex] + "配色"
            glyph: "palette"; navigate: true
            onClicked: account.host.app.editAppearance()
        }
        OptionRow {
            width: parent.width
            objectName: "downloadLocation"
            text: "文件保存位置"
            detail: desk.downloadDir || "选择下载目录"
            hint: desk.downloadDir
            glyph: "folder"; navigate: true
            onClicked: desk.chooseDownloadDir()
        }
    }
    Column {
        width: parent.width - 20
        x: 10; spacing: 8
        visible: desk.quotaBytes > 0 || !!desk.quotaText
        Ink {
            width: parent.width; font.pixelSize: 13
            text: desk.quotaBytes === 0 ? "云盘未分配容量" : "云盘已用  " + desk.usedText + "  /  " + desk.quotaText
            color: Theme.muted
        }
        Meter {
            width: parent.width
            progress: desk.quotaBytes > 0 ? desk.usedBytes / desk.quotaBytes : 0
            ink: progress > 0.95 ? Theme.warning : Theme.accent
        }
        Ink {
            visible: desk.reservedBytes > 0
            text: "上传预留  " + desk.reservedText
            color: Theme.muted; font.pixelSize: 12
        }
    }
    Divider { width: parent.width }
    Column {
        width: parent.width; spacing: 3
        OptionRow {
            width: parent.width
            text: desk.online ? "核心服务器在线" : "核心服务器离线"
            detail: desk.serverUrl + (desk.statusText ? "\n" + desk.statusText : "")
            glyph: "refresh"
            hint: "刷新连接状态"
            onClicked: desk.refresh()
        }
        OptionRow {
            width: parent.width
            objectName: "openSshSheet"
            visible: desk.owner && desk.sshAvailable && Qt.platform.os === "windows"
            text: "SSH 终端"
            hint: "使用系统终端，保留 OpenSSH 主机校验。"
            glyph: "out"; navigate: true
            onClicked: ssh.open()
        }
        Repeater {
            model: account.visible && desk.owner ? desk.services : []
            delegate: Column {
                id: service
                required property var modelData
                width: parent.width
                Repeater {
                    model: service.modelData.actions || []
                    delegate: OptionRow {
                        required property var modelData
                        readonly property string actionId: typeof modelData === "string" ? modelData : modelData.id
                        width: parent.width
                        visible: !!actionId
                        enabled: !desk.busy
                        glyph: "core"
                        text: (service.modelData.name || service.modelData.id) + " · " + (modelData.name || actionId)
                        onClicked: {
                            const id = service.modelData.id
                            const action = actionId
                            account.host.confirm("在核心上执行操作？", text, "确认执行", () => desk.runService(id, action))
                        }
                    }
                }
            }
        }
        OptionRow {
            width: parent.width
            objectName: "logOut"
            text: "退出登录"
            glyph: "logout"
            destructive: true
            onClicked: account.host.confirm("退出登录？", "当前设备将断开连接，本机记录和草稿保留。",
                                           "退出登录", () => { account.close(); desk.logout() }, true)
        }
    }
    property Sheet sshSheet: Sheet {
        id: ssh
        objectName: "ownerSsh"
        title: "SSH 终端"
        preferredWidth: 400
        property bool direct: !desk.coreSshAvailable
        denseHeader: heightLimit < 360
        startGap: denseHeader ? 6 : 14
        bodyGap: denseHeader ? 5 : 12
        endGap: denseHeader ? 6 : inset
        readonly property bool stackPort: heightLimit >= 246
        readonly property int controlHeight: denseHeader ? 34 : 42
        readonly property int fieldPadding: denseHeader ? 5 : 10
        helpText: (desk.coreSshAvailable ? "PaCore 自动核对主机密钥，退出 PaDesk 登录会断开。"
                     : "PaCore 专用 SSH 需要预设入口和已配置的主机公钥。")
                  + "自定义主机由本机直连，请核对指纹。密码只在系统终端输入。"
        onAboutToShow: direct = !desk.coreSshAvailable
        RowLayout {
            width: parent.width
            spacing: 6
            ActionButton {
                Layout.fillWidth: true; Layout.preferredWidth: 1
                extent: ssh.denseHeader ? 34 : 38
                objectName: "coreSshMode"
                enabled: desk.coreSshAvailable
                kind: !ssh.direct ? "soft" : "quiet"
                text: "PaCore"; glyph: "core"
                onClicked: ssh.direct = false
            }
            ActionButton {
                Layout.fillWidth: true; Layout.preferredWidth: 1
                extent: ssh.denseHeader ? 34 : 38
                objectName: "customSshMode"
                kind: ssh.direct ? "soft" : "quiet"
                text: "自定义主机"
                onClicked: ssh.direct = true
            }
        }
        GridLayout {
            width: parent.width
            columns: ssh.stackPort ? 1 : 2
            rowSpacing: ssh.bodyGap
            columnSpacing: 6
            Field {
                id: sshHost; objectName: "sshHost"; visible: ssh.direct; Layout.fillWidth: true
                Layout.minimumWidth: 60; Layout.preferredHeight: ssh.controlHeight
                topPadding: ssh.fieldPadding; bottomPadding: topPadding
                glyph: "core"; placeholderText: "主机名或 IP 地址"; maximumLength: 253
            }
            Field {
                id: port; objectName: "sshPort"; visible: ssh.direct
                Layout.preferredHeight: ssh.controlHeight; Layout.preferredWidth: 82
                Layout.fillWidth: ssh.stackPort
                topPadding: ssh.fieldPadding; bottomPadding: topPadding
                text: "22"; glyph: ssh.stackPort ? "link" : ""
                label: "SSH 端口"; placeholderText: "端口"
                validator: IntValidator { bottom: 1; top: 65535 }
                maximumLength: 5
                inputMethodHints: Qt.ImhDigitsOnly
            }
            Field {
                id: sshUser; objectName: "sshUser"; Layout.fillWidth: true; Layout.columnSpan: ssh.stackPort ? 1 : 2
                Layout.preferredHeight: ssh.controlHeight; Layout.minimumWidth: 60
                topPadding: ssh.fieldPadding; bottomPadding: topPadding
                glyph: "person"
                placeholderText: ssh.direct ? "SSH 用户名" : "Ubuntu 用户名"; maximumLength: 64
            }
        }
        ActionButton {
            width: parent.width
            objectName: "launchSsh"
            extent: ssh.denseHeader ? 34 : 38
            kind: "accent"; text: ssh.direct ? "打开系统终端" : "连接 PaCore"; glyph: "out"
            enabled: !!sshUser.text.trim() && desk.owner && desk.sshAvailable
                     && (ssh.direct ? !!sshHost.text.trim() && port.acceptableInput : desk.online && desk.coreSshAvailable)
            onClicked: {
                if (ssh.direct) desk.openSsh(sshHost.text.trim(), sshUser.text.trim(), Number(port.text))
                else desk.openCoreSsh(sshUser.text.trim())
                ssh.close()
            }
        }
        onClosed: { direct = !desk.coreSshAvailable; sshHost.clear(); sshUser.clear(); port.text = "22" }
    }
}


