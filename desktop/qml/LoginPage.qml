import QtQuick
import QtQuick.Controls.Basic
import "theme"

Item {
    id: auth
    objectName: "loginPage"
    property bool creating: false
    property bool validating: false
    property string localError: ""
    readonly property bool compact: width < 780 || height < 504
    readonly property bool waiting: desk.pendingApproval
    readonly property var app: ApplicationWindow.window
    readonly property string server: hostField.text.trim().replace(/\/+$/, "")
    readonly property string account: nameField.text.trim()
    readonly property string thisDevice: deviceField.text.trim()
    readonly property string code: invitationField.text.trim()
    readonly property bool localBootstrap: creating && desk.bootstrapAvailable(server)

    function fail(control, reason) {
        localError = reason
        control.forceActiveFocus()
        ensureVisible(control)
    }
    function submit() {
        if (desk.busy || waiting) return
        desk.clearError()
        localError = ""
        validating = true
        if (!/^https?:\/\/[^\s\/?#@]+(?:\/[^\s?#]*)?$/i.test(server))
            return fail(hostField, "请填写完整的核心服务器地址，包括 https://。")
        if (!account || (creating && !/^[a-zA-Z0-9_.-]{3,32}$/.test(account)))
            return fail(nameField, creating ? "用户名用 3 至 32 个英文字母、数字、点、横线或下划线。" : "请输入用户名。")
        if (!passwordField.text || (creating && passwordField.text.length < 12))
            return fail(passwordField, creating ? "请使用至少 12 个字符的密码。" : "请输入密码。")
        if (!thisDevice) return fail(deviceField, "请为这台设备起一个名字。")
        if (creating && !code && !localBootstrap) return fail(invitationField, "请输入初始化码或成员邀请码。")
        validating = false
        passwordField.conceal()
        if (creating) desk.registerAccount(server, account, passwordField.text, thisDevice, code)
        else desk.login(server, account, passwordField.text, thisDevice)
    }
    function chooseMode(create) {
        if (creating === create || desk.busy) return
        creating = create
        passwordField.clear()
        passwordField.conceal()
        invitationField.clear()
        desk.clearError()
        localError = ""
        validating = false
        nameField.forceActiveFocus()
    }
    function ensureVisible(target) {
        let node = target
        while (node && node !== form) node = node.parent
        if (!node) return
        const p = target.mapToItem(scroll.contentItem, 0, 0)
        const low = scroll.contentY
        const high = low + scroll.height
        if (p.y < low + 5) scroll.contentY = Math.max(0, p.y - 8)
        else if (p.y + target.height > high - 5)
            scroll.contentY = Math.min(scroll.contentHeight - scroll.height, p.y + target.height - scroll.height + 8)
    }
    Connections {
        target: auth.app
        function onActiveFocusItemChanged() { auth.ensureVisible(auth.app.activeFocusItem) }
    }
    onWaitingChanged: {
        if (waiting) {
            passwordField.clear()
            invitationField.clear()
        }
    }

    Rectangle {
        id: cover
        width: auth.compact ? 0 : Math.min(auth.width * 0.51, auth.width - 434)
        visible: !auth.compact
        height: parent.height
        color: "#101a2c"
        clip: true
        Image {
            anchors.fill: parent
            source: "../assets/harbor.svg"
            sourceSize: Qt.size(Math.ceil(width * Screen.devicePixelRatio), Math.ceil(height * Screen.devicePixelRatio))
            fillMode: Image.Stretch
        }
        Row {
            x: Math.max(32, parent.width * 0.085)
            y: Math.max(35, parent.height * 0.085)
            spacing: 9
            Mark { ink: "#9ed8ff"; size: 36; anchors.verticalCenter: parent.verticalCenter }
            Ink {
                text: "PaDesk"
                color: "#f0f7ff"
                font.family: Qt.platform.os === "windows" ? "Segoe UI" : "Noto Sans"
                font.letterSpacing: -1
                font.pixelSize: 29
                font.weight: Font.DemiBold
            }
        }
        Column {
            x: Math.max(32, parent.width * 0.085)
            y: Math.max(110, parent.height * 0.205)
            width: parent.width - 2 * x
            spacing: 11
            Ink {
                width: parent.width
                text: "设备之间，随手传递。"
                font.pixelSize: Math.min(34, parent.width / 10.4)
                font.weight: Font.DemiBold
                color: "#f2f7ff"
            }
        }
        Row {
            x: Math.max(32, parent.width * 0.085)
            anchors.bottom: parent.bottom
            anchors.bottomMargin: Math.max(28, parent.height * 0.056)
            spacing: 8
            Glyph { name: "core"; ink: "#a6c9e6"; size: 17; anchors.verticalCenter: parent.verticalCenter }
            Ink { text: "PaCore   /   私人设备网络"; font.pixelSize: 13; color: "#a6c9e6" }
        }
    }
    Item {
        anchors.left: cover.right
        anchors.right: parent.right
        anchors.top: parent.top
        anchors.bottom: parent.bottom
        Row {
            visible: auth.compact
            x: 19; y: 13; spacing: 6
            Mark { size: 27 }
            Ink { text: "PaDesk"; font.weight: Font.DemiBold; font.pixelSize: 19 }
        }
        ActionButton {
            objectName: "authAppearance"
            anchors.top: parent.top
            anchors.right: parent.right
            anchors.margins: 9
            glyph: "palette"
            hint: "外观与布局"
            onClicked: auth.app.editAppearance()
        }
        Flickable {
            id: scroll
            objectName: "loginScroll"
            anchors.fill: parent
            anchors.topMargin: 49
            anchors.bottomMargin: 12
            clip: true
            contentWidth: width
            contentHeight: Math.max(height, form.implicitHeight + 16)
            boundsBehavior: Flickable.StopAtBounds
            flickableDirection: Flickable.VerticalFlick
            ScrollBar.vertical: ScrollBar { policy: ScrollBar.AsNeeded }
            Column {
                id: form
                width: Math.min(366, scroll.width - (auth.compact ? 42 : 66))
                x: Math.round((scroll.width - width) / 2)
                y: Math.max(8, Math.round((scroll.height - implicitHeight) / 2) - 14)
                spacing: auth.height < 610 ? 11 : 16
                Column {
                    spacing: 7
                    width: parent.width
                    Row {
                        width: parent.width
                        spacing: 5
                        Ink {
                            id: authTitle
                            anchors.verticalCenter: parent.verticalCenter
                            font.pixelSize: auth.height > 510 ? 27 : 22
                            font.weight: Font.DemiBold
                            text: auth.waiting ? "等待设备批准" : auth.creating ? "创建私人账号" : "登录 PaDesk"
                        }
                        HelpButton {
                            objectName: "loginHelp"
                            anchors.verticalCenter: parent.verticalCenter
                            subject: authTitle.text
                            explanation: auth.waiting ? ""
                                : auth.creating ? "首次创建账号使用初始化码。加入现有服务器使用成员邀请码。好友码请在登录后使用。"
                                : "使用 PaCore 账号登录。可从核心服务器地址右侧选择网线、家庭 Wi-Fi 或公网入口。"
                        }
                    }
                    Ink {
                        visible: auth.waiting
                        width: parent.width
                        color: Theme.warning
                        font.pixelSize: 13
                        wrapMode: Text.Wrap
                        text: "请在已授权的设备上核对下方指纹，再批准这台设备。"
                    }
                }
                Column {
                    visible: !auth.waiting
                    enabled: !desk.busy
                    width: parent.width
                    spacing: form.spacing
                    Column {
                        width: parent.width; spacing: 5
                        Ink { text: "核心服务器"; font.pixelSize: 13; font.weight: Font.Medium }
                        Field {
                            id: hostField
                            objectName: "serverUrl"
                            width: parent.width
                            glyph: "core"; label: "核心服务器"
                            text: desk.serverUrl
                            placeholderText: "https://core.example.org"
                            inputMethodHints: Qt.ImhUrlCharactersOnly
                            maximumLength: 512
                            rightPadding: desk.serverPresets.length ? 42 : 12
                            onAccepted: nameField.forceActiveFocus()
                            ActionButton {
                                objectName: "chooseServer"
                                visible: desk.serverPresets.length > 0
                                anchors.verticalCenter: parent.verticalCenter
                                anchors.right: parent.right
                                anchors.rightMargin: 3
                                glyph: "down"; hint: "选择服务器入口"
                                extent: 36
                                onClicked: routes.open()
                            }
                        }
                    }
                    Column {
                        width: parent.width; spacing: 5
                        Ink { text: "用户名"; font.pixelSize: 13; font.weight: Font.Medium }
                        Field {
                            id: nameField
                            objectName: "loginName"
                            width: parent.width
                            glyph: "person"; label: "用户名"
                            text: desk.loginName
                            placeholderText: auth.creating ? "3–32 位英文、数字或 . _ -" : "输入用户名"
                            maximumLength: 32
                            onAccepted: passwordField.forceActiveFocus()
                        }
                    }
                    Column {
                        width: parent.width; spacing: 5
                        Ink { text: "密码"; font.pixelSize: 13; font.weight: Font.Medium }
                        Field {
                            id: passwordField
                            objectName: "password"
                            width: parent.width
                            glyph: "lock"; label: "密码"; secret: true
                            placeholderText: auth.creating ? "至少 12 个字符" : "输入密码"
                            onAccepted: {
                                if (!auth.thisDevice) deviceField.forceActiveFocus()
                                else if (auth.creating && !auth.code && !auth.localBootstrap) invitationField.forceActiveFocus()
                                else auth.submit()
                            }
                        }
                    }
                    Column {
                        width: parent.width; spacing: 5
                        Ink { text: "本机名称"; font.pixelSize: 13; font.weight: Font.Medium }
                        Field {
                            id: deviceField
                            objectName: "deviceName"
                            width: parent.width
                            glyph: "pc"; label: "本机名称"
                            text: desk.deviceName
                            placeholderText: "例如，书房电脑"
                            maximumLength: 64
                            onAccepted: auth.creating && !auth.localBootstrap ? invitationField.forceActiveFocus() : auth.submit()
                        }
                    }
                    Column {
                        visible: auth.creating
                        width: parent.width; spacing: 5
                        Ink { text: "初始化码或成员邀请码"; font.pixelSize: 13; font.weight: Font.Medium }
                        Field {
                            id: invitationField
                            objectName: "registrationCode"
                            width: parent.width
                            glyph: "key"; label: "注册邀请码"
                            secret: true
                            placeholderText: auth.localBootstrap ? "已检测到本机引导码，可留空" : "输入注册邀请码"
                            maximumLength: 512
                            onAccepted: auth.submit()
                        }
                    }
                }
                Column {
                    width: parent.width
                    visible: auth.waiting
                    spacing: 10
                    Ink { text: desk.deviceName; width: parent.width; font.weight: Font.DemiBold }
                    Ink { text: "本机公钥指纹"; color: Theme.muted; font.pixelSize: 12 }
                    Ink { text: desk.fingerprint; width: parent.width; wrapMode: Text.WrapAnywhere; font.pixelSize: 13 }
                }
                Ink {
                    id: problem
                    objectName: "authError"
                    visible: !!text
                    width: parent.width
                    wrapMode: Text.Wrap
                    text: auth.localError || desk.errorText
                    color: Theme.bad
                    font.pixelSize: 13
                    Accessible.role: Accessible.AlertMessage
                    onTextChanged: if (problem.text) Qt.callLater(function() { auth.ensureVisible(problem) })
                }
                ActionButton {
                    objectName: "submitAuth"
                    width: parent.width
                    extent: 44
                    kind: "accent"
                    enabled: !desk.busy
                    font.pixelSize: 15
                    text: desk.busy ? "正在连接…" : auth.waiting ? "检查批准状态" : auth.creating ? "注册并登录" : "登录"
                    onClicked: auth.waiting ? desk.refresh() : auth.submit()
                }
                ActionButton {
                    objectName: "changeAuthMode"
                    anchors.horizontalCenter: parent.horizontalCenter
                    text: auth.waiting ? "返回登录" : auth.creating ? "已有账号，返回登录" : "首次使用或收到邀请？创建账号"
                    tone: Theme.accent
                    enabled: !desk.busy
                    onClicked: {
                        if (auth.waiting) desk.logout()
                        else auth.chooseMode(!auth.creating)
                    }
                }
            }
        }
    }
    Sheet {
        id: routes
        objectName: "serverPicker"
        title: "选择核心服务器入口"
        helpText: "首次连接可选网线直连或家庭 Wi-Fi。离家后请使用已开通的公网入口。"
        Column {
            width: parent.width
            spacing: 4
            Repeater {
                model: desk.serverPresets
                OptionRow {
                    required property int index
                    required property var modelData
                    objectName: "serverPreset_" + index
                    width: parent.width
                    text: modelData.title
                    detail: modelData.address
                    glyph: modelData.icon
                    chosen: auth.server === modelData.address
                    onClicked: {
                        hostField.text = modelData.address
                        auth.localError = ""
                        desk.clearError()
                        routes.close()
                    }
                }
            }
        }
    }
}
