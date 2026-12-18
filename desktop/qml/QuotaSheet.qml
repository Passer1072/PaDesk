import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Layouts
import "theme"

Sheet {
    id: quotas
    objectName: "quotaSheet"
    preferredWidth: 548
    title: "成员容量"
    helpText: "登录账号共用总容量。已用文件和上传预留不能划给其他成员。调整额度不会删除原件。"
    denseHeader: heightLimit < 448
    inset: width < 440 ? 12 : 18
    startGap: denseHeader ? 6 : 14
    endGap: denseHeader ? 6 : inset
    bodyGap: denseHeader ? 6 : 10
    readonly property var members: visible && desk.owner ? desk.quotaMembers || [] : []
    readonly property bool busy: visible && !!desk.quotaManagerBusy
    readonly property double total: visible ? Number(desk.quotaCapacity || 0) : 0
    readonly property double remaining: visible ? Number(desk.quotaUnassigned || 0) : 0
    readonly property string error: visible ? (desk.quotaManagerError || "") : ""

    // Build the integer from decimal digits. Floating-point multiplication
    // can lose a byte when the bridge converts a fractional result to qint64.
    function parseBytes(input, precision) {
        const parts = input.trim().split(".")
        if (parts.length > 2 || !/^\d+$/.test(parts[0])) return -1
        const fraction = parts[1] || ""
        if (parts.length > 1 && (!/^\d+$/.test(fraction) || fraction.length > precision)) return -1
        const n = Number(parts[0] + fraction.padEnd(precision, "0"))
        return Number.isSafeInteger(n) && n >= 0 ? n : -1
    }
    function decimal(bytes, precision) {
        if (!Number.isSafeInteger(bytes) || bytes < 0) return ""
        const digits = String(bytes).padStart(precision + 1, "0")
        const fraction = digits.slice(-precision).replace(/0+$/, "")
        return digits.slice(0, -precision) + (fraction ? "." + fraction : "")
    }
    function amount(value) {
        const n = Number(value)
        if (!Number.isSafeInteger(n) || n < 0) return "—"
        if (n >= 1000000000) return decimal(n, 9) + " GB"
        if (n >= 1000000) return decimal(n, 6) + " MB"
        if (n >= 1000) return decimal(n, 3) + " KB"
        return String(n) + " B"
    }
    function startEdit(item) {
        if (!desk.owner || busy || !item?.id || editor.visible) return
        editor.target = item
        editor.precision = 9
        editor.submitted = false
        editor.problem = ""
        value.text = decimal(Number(item.quota_bytes), 9)
        editor.open()
        value.forceActiveFocus()
        value.selectAll()
    }
    onAboutToShow: if (desk.owner && !desk.quotaManagerBusy) desk.loadQuotaMembers()
    onClosed: {
        review.close()
        editor.close()
    }
    property Connections bridge: Connections {
        target: desk
        ignoreUnknownSignals: true
        function onMemberQuotaSaved(id) {
            if (editor.visible && editor.submitted && editor.target.id === id) editor.close()
        }
        function onSessionChanged() {
            if (quotas.visible && (!desk.owner || !desk.authenticated)) quotas.close()
        }
    }

    Column {
        id: summary
        width: parent.width
        spacing: 5
        RowLayout {
            width: parent.width
            spacing: 8
            Repeater {
                model: ["总容量", "剩余可分"]
                delegate: Column {
                    required property string modelData
                    required property int index
                    Layout.fillWidth: true
                    Layout.preferredWidth: 1
                    Layout.minimumWidth: 50
                    Ink { text: modelData; color: Theme.muted; font.pixelSize: 12 }
                    Ink {
                        objectName: index ? "quotaUnassigned" : "quotaCapacity"
                        width: parent.width
                        text: quotas.members.length ? quotas.amount(index ? quotas.remaining : quotas.total) : "—"
                        font.pixelSize: quotas.denseHeader ? 15 : 17
                        font.weight: Font.DemiBold
                        fontSizeMode: Text.HorizontalFit; minimumPixelSize: 11
                        color: index ? Theme.accent : Theme.fg
                    }
                }
            }
            ActionButton {
                glyph: "refresh"; hint: "刷新成员容量"
                objectName: "refreshQuotas"
                extent: 34; kind: "soft"
                enabled: desk.owner && !quotas.busy
                onClicked: desk.loadQuotaMembers()
            }
        }
        Meter {
            width: parent.width
            progress: quotas.total > 0 ? 1 - quotas.remaining / quotas.total : 0
        }
    }
    Ink {
        id: loadError
        objectName: "quotaManagerError"
        width: parent.width
        visible: !!text
        text: quotas.error
        color: Theme.bad
        wrapMode: Text.Wrap
        font.pixelSize: 13
        Accessible.role: Accessible.AlertMessage
    }
    ListView {
        id: membersList
        objectName: "quotaMembersList"
        readonly property int rowSize: quotas.denseHeader ? 74 : 82
        readonly property real budget: quotas.heightLimit - quotas.headerHeight - quotas.startGap - quotas.endGap
            - summary.height - quotas.bodyGap - (loadError.visible ? loadError.height + quotas.bodyGap : 0)
        readonly property int rowsFit: Math.max(1, Math.floor((budget + spacing) / (rowSize + spacing)))
        width: parent.width
        height: Math.max(1, Math.min(6, count, rowsFit)) * (rowSize + spacing) - spacing
        model: quotas.members
        spacing: 5
        clip: true
        boundsBehavior: Flickable.StopAtBounds
        snapMode: ListView.SnapToItem
        highlightMoveDuration: 0
        keyNavigationEnabled: true
        ScrollBar.vertical: ScrollBar { policy: ScrollBar.AsNeeded }
        WheelHandler {
            target: null
            acceptedDevices: PointerDevice.Mouse
            onWheel: event => {
                if (!event.angleDelta.y || event.pixelDelta.y || membersList.count <= membersList.rowsFit) {
                    event.accepted = false
                    return
                }
                const first = Math.round((membersList.contentY - membersList.originY) / (membersList.rowSize + membersList.spacing))
                const ticks = Math.sign(event.angleDelta.y) * Math.max(1, Math.round(Math.abs(event.angleDelta.y) / 120))
                const next = Math.max(0, Math.min(membersList.count - membersList.rowsFit, first - ticks))
                if (membersList.activeFocus)
                    membersList.currentIndex = Math.max(next, Math.min(next + membersList.rowsFit - 1, membersList.currentIndex))
                membersList.positionViewAtIndex(next, ListView.Beginning)
                event.accepted = true
            }
        }
        delegate: AbstractButton {
            id: member
            required property var modelData
            required property int index
            readonly property var entry: modelData
            readonly property bool mine: entry.role === "owner"
            objectName: "quotaMember_" + entry.id
            width: membersList.width - (membersList.count > membersList.rowsFit ? 8 : 0)
            height: membersList.rowSize
            enabled: desk.owner && !quotas.busy
            hoverEnabled: true
            focusPolicy: Qt.StrongFocus
            Accessible.name: "设置 " + entry.username + " 的容量"
            Accessible.description: "已用 " + quotas.amount(entry.used_bytes) + "，上传预留 "
                + quotas.amount(entry.reserved_bytes) + "，配额 " + quotas.amount(entry.quota_bytes)
            onClicked: quotas.startEdit(entry)
            onActiveFocusChanged: if (activeFocus) {
                membersList.currentIndex = index
                membersList.positionViewAtIndex(index, ListView.Contain)
            }
            Keys.onReturnPressed: quotas.startEdit(entry)
            Keys.onEnterPressed: quotas.startEdit(entry)
            background: Rectangle {
                color: member.down ? Theme.selected : member.hovered ? Theme.chip : Theme.paper
                border.color: member.visualFocus ? Theme.accent : Theme.line
                border.width: member.visualFocus ? 2 : 1
                radius: Theme.radius
            }
            contentItem: Item {
                RowLayout {
                    anchors.left: parent.left; anchors.right: parent.right
                    anchors.leftMargin: 11; anchors.rightMargin: 4
                    y: quotas.denseHeader ? 1 : 4
                    spacing: 7
                    Ink {
                        id: usernameLabel
                        Layout.fillWidth: true; Layout.minimumWidth: 20
                        objectName: "quotaName_" + member.entry.id
                        text: member.entry.username
                        elide: Text.ElideMiddle
                        font.weight: Font.DemiBold
                        HoverHandler { id: nameHover }
                        Hint { show: nameHover.hovered && usernameLabel.truncated; text: member.entry.username }
                    }
                    Ink {
                        text: (member.mine ? "本人 · " : "") + (member.entry.custom_quota ? "自定义" : "默认")
                        color: member.mine ? Theme.accent : Theme.muted
                        font.pixelSize: 12
                    }
                    ActionButton {
                        objectName: "quotaEdit_" + member.entry.id
                        focusPolicy: Qt.NoFocus
                        glyph: "pencil"; hint: "设置 " + member.entry.username + " 的容量"
                        extent: 32; iconSize: 16
                        onClicked: quotas.startEdit(member.entry)
                    }
                }
                Row {
                    id: metrics
                    x: 11; width: parent.width - 22
                    anchors.bottom: parent.bottom
                    anchors.bottomMargin: quotas.denseHeader ? 5 : 8
                    spacing: 6
                    Repeater {
                        model: ["已用", "上传预留", "配额"]
                        delegate: Column {
                            required property string modelData
                            required property int index
                            readonly property var metric: [member.entry.used_bytes, member.entry.reserved_bytes, member.entry.quota_bytes][index]
                            width: (metrics.width - 2 * metrics.spacing) / 3
                            Ink { text: modelData; color: Theme.muted; font.pixelSize: 11 }
                            Ink {
                                objectName: ["quotaUsed_", "quotaReserved_", "quotaLimit_"][index] + member.entry.id
                                width: parent.width
                                text: quotas.amount(parent.metric)
                                font.pixelSize: 13; font.weight: Font.Medium
                                fontSizeMode: Text.HorizontalFit; minimumPixelSize: 10
                                color: index === 1 && parent.metric > 0 ? Theme.warning : Theme.fg
                            }
                        }
                    }
                }
            }
        }
        Ink {
            visible: membersList.count === 0
            anchors.centerIn: parent
            text: quotas.busy ? "正在加载…" : quotas.error ? "请刷新后重试" : "暂无成员"
            color: Theme.muted
        }
    }

    property ConfirmSheet confirmation: ConfirmSheet {
        id: review
        objectName: "quotaConfirmation"
    }
    property Sheet editSheet: Sheet {
        id: editor
        objectName: "quotaEditor"
        preferredWidth: 430
        title: "设置容量"
        helpText: "1 GB 等于 1,000 MB，1 MB 等于 1,000,000 字节。最少须保留已用和上传预留。设为 0 后可继续登录和聊天，不能上传非空文件。"
        denseHeader: heightLimit < 390
        inset: denseHeader ? 12 : 18
        bodyGap: denseHeader ? 6 : 12
        startGap: denseHeader ? 6 : 14
        endGap: denseHeader ? 8 : inset
        property var target: ({})
        property int precision: 9
        property string problem: ""
        property bool submitted: false
        readonly property var current: visible ? quotas.members.find(item => item.id === target.id) : null
        readonly property double expected: Number(target.quota_bytes || 0)
        readonly property double minimum: current ? Number(current.used_bytes) + Number(current.reserved_bytes) : 0
        readonly property double maximum: expected + quotas.remaining
        readonly property double bytes: quotas.parseBytes(value.text, precision)
        readonly property string invalid: visible ? validate(bytes) : ""
        readonly property bool writable: visible && desk.owner && !quotas.busy && !review.visible

        function validate(n) {
            if (!current || Number(current.quota_bytes) !== expected || current.custom_quota !== target.custom_quota)
                return "配额已更改，请返回列表刷新。"
            if (!Number.isSafeInteger(maximum) || !Number.isSafeInteger(minimum)) return "容量数据异常，请刷新。"
            if (!Number.isSafeInteger(n) || n < 0)
                return "请输入非负数，最多 " + precision + " 位小数。"
            if (n < minimum) return "不能低于已用和预留的 " + quotas.amount(minimum) + "。"
            if (n > maximum) return "剩余可分不足，最多可设 " + quotas.amount(maximum) + "。"
            return ""
        }
        function changed() {
            problem = ""
            if (!quotas.busy) submitted = false
        }
        function chooseUnit(digits) {
            if (precision === digits) return
            const original = bytes
            precision = digits
            if (original >= 0) value.text = quotas.decimal(original, digits)
            changed()
        }
        function preview(reset) {
            if (!writable || !target.id || (reset && !target.custom_quota)) return
            const n = reset ? Number(target.default_bytes) : bytes
            const why = validate(n)
            if (why) { problem = reset ? "默认配额不可用。" + why : why; return }
            if (!reset && n === expected) return
            problem = ""
            const id = target.id, before = expected
            const count = String(n).replace(/\B(?=(\d{3})+(?!\d))/g, ",")
            const body = "@" + target.username + "\n" + quotas.amount(before) + " → " + quotas.amount(n)
                + "\n" + count + " 字节 · 剩余可分 " + quotas.amount(maximum - n)
                + (n === 0 ? "\n可继续登录和聊天，不能上传非空文件。" : "")
            review.ask(reset ? "恢复默认容量？" : "修改成员容量？", body, reset ? "确认恢复" : "确认修改", () => {
                if (!quotas.visible || !visible || !desk.owner || quotas.busy || target.id !== id) return
                const error = validate(n)
                if (error || before !== expected || (reset && Number(current.default_bytes) !== n)) {
                    problem = error || "默认值已变化，请返回列表刷新。"
                    return
                }
                submitted = true
                desk.setMemberQuota(id, n, before, reset)
            })
        }
        onClosed: { review.close(); target = ({}); submitted = false; problem = "" }
        Ink {
            objectName: "quotaTarget"
            width: parent.width
            text: "@" + (editor.target.username || "")
            wrapMode: Text.Wrap
            font.weight: Font.DemiBold
        }
        Row {
            width: parent.width
            spacing: 12
            Repeater {
                model: ["当前配额", "默认配额"]
                delegate: Column {
                    required property string modelData
                    required property int index
                    width: (parent.width - parent.spacing) / 2
                    Ink { text: modelData; font.pixelSize: 12; color: Theme.muted }
                    Ink {
                        objectName: index ? "quotaDefault" : "quotaCurrent"
                        width: parent.width
                        text: quotas.amount(index ? editor.target.default_bytes : editor.expected)
                        fontSizeMode: Text.HorizontalFit; minimumPixelSize: 11
                    }
                }
            }
        }
        RowLayout {
            width: parent.width
            spacing: 5
            Field {
                id: value
                objectName: "quotaValue"
                label: "新配额，单位 " + (editor.precision === 9 ? "GB" : "MB")
                placeholderText: "输入容量"
                Layout.fillWidth: true; Layout.minimumWidth: 50
                Layout.preferredHeight: editor.denseHeader ? 36 : 42
                topPadding: editor.denseHeader ? 5 : 10
                bottomPadding: topPadding
                inputMethodHints: Qt.ImhFormattedNumbersOnly
                enabled: !quotas.busy
                invalid: !!editor.invalid
                onTextChanged: editor.changed()
                onAccepted: if (next.enabled) editor.preview(false)
            }
            Repeater {
                model: ["GB", "MB"]
                delegate: ActionButton {
                    required property string modelData
                    required property int index
                    objectName: "quota" + modelData
                    text: modelData; selected: editor.precision === (index ? 6 : 9)
                    enabled: !quotas.busy
                    extent: editor.denseHeader ? 36 : 42; horizontalPadding: 12
                    onClicked: editor.chooseUnit(index ? 6 : 9)
                }
            }
        }
        Ink {
            objectName: editor.submitted && !!quotas.error ? "quotaSaveError" : error ? "quotaValidationError" : "quotaRange"
            width: parent.width
            readonly property string error: editor.submitted && quotas.error ? quotas.error : editor.problem || editor.invalid
            text: error || "可设 " + quotas.amount(editor.minimum) + " – " + quotas.amount(editor.maximum)
            font.pixelSize: 12; wrapMode: Text.Wrap
            color: error ? Theme.bad : Theme.muted
            Accessible.role: error ? Accessible.AlertMessage : Accessible.StaticText
        }
        RowLayout {
            width: parent.width
            spacing: 6
            ActionButton {
                objectName: "quotaReset"
                text: "恢复默认"
                extent: editor.denseHeader ? 34 : 38
                horizontalPadding: 9
                enabled: editor.writable && !!editor.target.custom_quota
                onClicked: editor.preview(true)
            }
            Item { Layout.fillWidth: true }
            ActionButton {
                objectName: "quotaCancel"
                text: "取消"; kind: "outline"
                extent: editor.denseHeader ? 34 : 38
                horizontalPadding: 11
                onClicked: editor.close()
            }
            ActionButton {
                id: next
                objectName: "quotaPreview"
                text: quotas.busy ? "保存中…" : "下一步"
                kind: "accent"; extent: editor.denseHeader ? 34 : 38
                enabled: editor.writable && !editor.invalid && editor.bytes !== editor.expected
                onClicked: editor.preview(false)
            }
        }
    }
}
