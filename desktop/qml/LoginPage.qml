import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Layouts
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
    readonly property bool windowsLogin: Qt.platform.os === "windows" && desk.loginOptionsAvailable && !creating && !waiting
    readonly property bool shortForm: windowsLogin && height < 552
    readonly property bool tinyForm: windowsLogin && height < 320
    readonly property bool restoring: windowsLogin && desk.restoringLogin
    readonly property bool canRestore: windowsLogin && desk.rememberMe && desk.hasSavedLogin(server, account)

    // Never put a saved session into a QML password field. Re-evaluate the
    // target only after a user edit, not during initial field binding.
    function targetEdited() {
        localPassword.clear()
        if (windowsLogin) desk.loginTargetChanged(server, account)
    }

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
        if ((!passwordField.text && !canRestore) || (creating && passwordField.text.length < 12))
            return fail(passwordField, creating ? "请使用至少 12 个字符的密码。" : "请输入密码。")
        if (!thisDevice) return fail(deviceField, "请为这台设备起一个名字。")
        if (creating && !code && !localBootstrap) return fail(invitationField, "请输入初始化码或成员邀请码。")
        validating = false
        passwordField.conceal()
        if (creating) desk.registerAccount(server, account, passwordField.text, thisDevice, code)
        else if (localPassword.visible && localPassword.text.length) {
            desk.loginAfterChange(server, account, passwordField.text, thisDevice, localPassword.text)
            localPassword.clear()
        }
        else desk.login(server, account, passwordField.text, thisDevice)
    }
    function chooseMode(create) {
        if (creating === create || desk.busy) return
        creating = create
        if (!create) targetEdited()
        passwordField.clear()
        localPassword.clear()
        passwordField.conceal()
        invitationField.clear()
        desk.clearError()
        localError = ""
        validating = false
        nameField.forceActiveFocus()
    }
    function ensureVisible(target) {
        let node = target
        while (node && node !== form) {
            if (shortForm && (node === preferences || node === submitButton) && (target.visualFocus || restoring)) {
                scroll.contentY = Math.max(0, scroll.contentHeight - scroll.height)
                return
            }
            node = node.parent
        }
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
    Shortcut {
        enabled: auth.restoring
        sequence: "Esc"
        onActivated: desk.cancelLogin()
    }
    onRestoringChanged: if (restoring) Qt.callLater(() => {
        if (auth.restoring) auth.ensureVisible(submitButton)
    })
    onWaitingChanged: {
        if (waiting) {
            passwordField.clear()
            localPassword.clear()
            invitationField.clear()
        }
        rescueCode.clear()
    }
    ConfirmSheet { id: rescueConfirmation }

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
            anchors.topMargin: auth.tinyForm ? 50 : auth.shortForm ? 44 : 49
            anchors.bottomMargin: auth.shortForm ? 6 : 12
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
                spacing: auth.tinyForm ? 4 : auth.shortForm ? 7 : auth.height < 610 ? 11 : 16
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
                            text: auth.waiting ? "等待设备批准" : auth.creating ? "创建私人账号"
                                  : auth.restoring ? "正在登录 PaDesk" : "登录 PaDesk"
                        }
                        HelpButton {
                            objectName: "loginHelp"
                            anchors.verticalCenter: parent.verticalCenter
                            subject: authTitle.text
                            explanation: auth.waiting ? ""
                                : auth.creating ? "首次创建账号使用初始化码。加入现有服务器使用成员邀请码。好友码请在登录后使用。"
                                : desk.serverPresets.length ? "使用 PaCore 账号登录。可从核心服务器地址右侧选择网线、家庭 Wi-Fi 或公网入口。"
                                : "输入自己的 PaCore 服务器地址和账号登录。"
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
                        width: parent.width; spacing: auth.shortForm ? 3 : 5
                        Ink { text: "核心服务器"; font.pixelSize: 13; font.weight: Font.Medium }
                        SignInField {
                            id: hostField
                            objectName: "serverUrl"
                            width: parent.width
                            glyph: "core"; label: "核心服务器"
                            text: desk.serverUrl
                            placeholderText: "https://core.example.org"
                            inputMethodHints: Qt.ImhUrlCharactersOnly
                            maximumLength: 512
                            rightPadding: desk.serverPresets.length ? 42 : 12
                            onTextEdited: auth.targetEdited()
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
                        width: parent.width; spacing: auth.shortForm ? 3 : 5
                        Ink { text: "用户名"; font.pixelSize: 13; font.weight: Font.Medium }
                        SignInField {
                            id: nameField
                            objectName: "loginName"
                            width: parent.width
                            glyph: "person"; label: "用户名"
                            text: desk.loginName
                            placeholderText: auth.creating ? "3–32 位英文、数字或 . _ -" : "输入用户名"
                            maximumLength: 32
                            onTextEdited: auth.targetEdited()
                            onAccepted: passwordField.forceActiveFocus()
                        }
                    }
                    Column {
                        width: parent.width; spacing: auth.shortForm ? 3 : 5
                        Ink { text: "密码"; font.pixelSize: 13; font.weight: Font.Medium }
                        SignInField {
                            id: passwordField
                            objectName: "password"
                            width: parent.width
                            glyph: "lock"; label: "密码"; secret: true
                            placeholderText: auth.creating ? "至少 12 个字符" : auth.canRestore ? "已记住此账号，可直接登录" : "输入密码"
                            Accessible.description: auth.canRestore ? "留空使用本机保存的登录会话" : ""
                            onAccepted: {
                                if (!auth.thisDevice) deviceField.forceActiveFocus()
                                else if (auth.creating && !auth.code && !auth.localBootstrap) invitationField.forceActiveFocus()
                                else auth.submit()
                            }
                        }
                    }
                    Column {
                        width: parent.width; spacing: auth.shortForm ? 3 : 5
                        Field {
                            id: localPassword
                            objectName: "previousLocalPassword"
                            width: parent.width; visible: !auth.creating && desk.localLocked
                            placeholderText: "其他设备改过密码？在此填本机旧密码"
                            secret: true
                            onAccepted: auth.submit()
                        }
                        Ink { text: "本机名称"; font.pixelSize: 13; font.weight: Font.Medium }
                        SignInField {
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
                    RowLayout {
                        id: preferences
                        objectName: "loginOptions"
                        visible: auth.windowsLogin
                        width: parent.width
                        spacing: 8
                        Preference {
                            objectName: "rememberMe"
                            text: "记住我"
                            checked: auth.windowsLogin && desk.rememberMe
                            hint: "仅在可信电脑上使用。保存本机登录会话，不保存密码。取消后也会关闭自动登录。"
                            onClicked: desk.setRememberMe(!checked)
                        }
                        Preference {
                            objectName: "autoLogin"
                            text: "自动登录"
                            checked: auth.windowsLogin && desk.autoLogin
                            hint: "启动 PaDesk 时使用已保存的会话登录，同时开启「记住我」。"
                            onClicked: desk.setAutoLogin(!checked)
                        }
                        Preference {
                            objectName: "startOnBoot"
                            text: "开机自启"
                            checked: auth.windowsLogin && desk.startOnBoot
                            hint: "成功登录后生效。登录当前 Windows 用户时启动 PaDesk。是否登录账号由「自动登录」决定。"
                            onClicked: desk.setStartOnBoot(!checked)
                        }
                        HelpButton {
                            objectName: "loginOptionsHelp"
                            extent: 30
                            subject: "登录选项"
                            explanation: "仅在可信电脑上记住登录会话，不保存密码。自动登录会开启「记住我」。\n开机自启在成功登录后生效。登录 Windows 时会启动 PaDesk，是否进入账号由「自动登录」决定。"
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
                    Field {
                        id: rescueCode
                        objectName: "ownerRecoveryCode"
                        width: parent.width; visible: desk.owner && desk.canRecover
                        placeholderText: "管理员应急码（可选）"; secret: true
                    }
                    ActionButton {
                        objectName: "requestRecovery"
                        visible: desk.canRecover
                        enabled: !desk.busy && desk.recoveryState !== "disabled" &&
                                 (desk.recoveryState !== "pending" || !!rescueCode.text.trim())
                        width: parent.width; kind: "outline"
                        text: desk.recoveryState === "disabled" ? "没有恢复密钥，请通过原设备批准" :
                              rescueCode.text.trim() ? "使用一次性应急码" :
                              desk.recoveryState === "pending" ? "已申请，等待管理员核对指纹" : "所有授权设备都丢失了？申请恢复"
                        onClicked: rescueConfirmation.ask("申请恢复账号？",
                            "批准后将撤销其他设备的授权并退出全部会话。请在批准后 10 分钟内在本设备用原密码重新登录。没有恢复密钥的账号需要原设备授权。",
                            "继续", () => { desk.requestRecovery(rescueCode.text.trim()); rescueCode.clear() }, true)
                    }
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
                    id: submitButton
                    objectName: "submitAuth"
                    width: parent.width
                    extent: auth.tinyForm ? 38 : auth.shortForm ? 42 : 44
                    kind: auth.restoring ? "outline" : "accent"
                    enabled: auth.restoring || !desk.busy
                    font.pixelSize: 15
                    text: auth.restoring ? "取消登录" : desk.busy ? "正在连接…" : auth.waiting ? "检查批准状态"
                          : auth.creating ? "注册并登录" : "登录"
                    onClicked: {
                        if (auth.restoring) desk.cancelLogin()
                        else if (auth.waiting) { desk.refresh(); desk.refreshRecovery() }
                        else auth.submit()
                    }
                }
                ActionButton {
                    objectName: "changeAuthMode"
                    extent: auth.tinyForm ? 31 : auth.shortForm ? 34 : 38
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
                        auth.targetEdited()
                        auth.localError = ""
                        desk.clearError()
                        routes.close()
                    }
                }
            }
        }
    }

    component SignInField: Field {
        implicitHeight: auth.shortForm ? 36 : 42
        topPadding: auth.shortForm ? 6 : 10
        bottomPadding: topPadding
    }

    component Preference: CheckBox {
        id: option
        required property string hint
        Layout.fillWidth: true
        Layout.minimumWidth: implicitWidth
        implicitWidth: 24 + caption.implicitWidth
        implicitHeight: 32
        leftInset: -3
        rightInset: 2
        padding: 0
        leftPadding: 24
        spacing: 7
        hoverEnabled: true
        focusPolicy: Qt.StrongFocus
        Accessible.name: text
        Accessible.description: hint
        // Only the backend changes the selection, including a linked option
        // or an OS setting that was not granted.
        nextCheckState: () => option.checkState
        Keys.onReturnPressed: click()
        Keys.onEnterPressed: click()
        indicator: Rectangle {
            width: 17; height: 17; radius: 5
            anchors.verticalCenter: parent.verticalCenter
            color: option.checked ? Theme.accent : option.hovered ? Theme.selected : Theme.panel
            border.width: 1
            border.color: option.checked || option.hovered ? Theme.accent : Theme.muted
            Glyph { visible: option.checked; name: "check"; ink: Theme.accentInk; size: 14; anchors.centerIn: parent }
        }
        contentItem: Ink {
            id: caption
            text: option.text
            font.pixelSize: 13
            color: option.hovered || option.visualFocus ? Theme.accent : Theme.fg
            verticalAlignment: Text.AlignVCenter
        }
        background: Rectangle {
            radius: 6
            color: "transparent"
            border.color: Theme.accent
            border.width: option.visualFocus ? 1 : 0
        }
        Hint { show: option.hovered; text: option.hint }
        HoverHandler { cursorShape: Qt.PointingHandCursor }
    }
}
