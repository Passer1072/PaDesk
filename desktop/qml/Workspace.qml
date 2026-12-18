import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Layouts
import "theme"

FocusScope {
    id: stage
    objectName: "workspace"
    focus: true
    readonly property var app: ApplicationWindow.window
    readonly property var current: desk.selectedDevice || ({})
    readonly property string currentTag: Theme.peerTag(current, desk.devices)
    readonly property string peerId: desk.selectedDeviceId
    property string expandedFriendId: ""
    readonly property bool activePeer: !!peerId && current.id === peerId
    readonly property bool low: height < 425
    readonly property bool narrow: width <= 640
    readonly property bool inputCaptured: session.captured
    readonly property real listWidth: !narrow && !session.inlineView && desk.devices.length > 0
                                      ? Theme.rail ? 76 : Theme.study ? (width >= 1008 ? 248 : 222) : 0 : 0
    readonly property bool showAlbum: !session.inlineView && Theme.album && width >= 890 && !low
    readonly property bool canDock: !session.inlineView && !Theme.pocket && !Theme.album && width >= 1008
    readonly property bool showFiles: activePeer && canDock && Theme.filesVisible
    readonly property bool showTopPeers: Theme.album && width > 670 && !!desk.devices.length
    readonly property bool showBottomPeers: !session.inlineView && Theme.pocket && !low && !!desk.devices.length
    readonly property int runningCount: desk.transfers.filter(t => Theme.running(t.state)).length
    readonly property var files: desk.messages.slice().reverse().filter(m => m.type !== "text" && !m.retracted && !!m.fileName)
    readonly property bool acceptsShortcuts: {
        if (session.captured || session.incoming) return false
        let p = app?.activeFocusItem
        if (!p) return false
        while (p && p !== stage) p = p.parent
        return !!p
    }

    function switchTo(id) {
        const device = desk.devices.find(d => d.id === id && !d.pending)
        if (!device) return
        expandedFriendId = device.mine ? "" : device.ownerId || device.id
        if (id === peerId) {
            // The current chat may have been an automatic startup fallback.
            if (!device.mine) desk.selectDevice(id)
            return
        }
        session.release()
        if (stage.activePeer) chat.remember()
        desk.selectDevice(id)
    }
    function toggleFriend(group) {
        if (expandedFriendId === group.id && group.ids.includes(peerId)) {
            expandedFriendId = ""
            return
        }
        const id = group.ownerId ? desk.friendDestination(group.ownerId, group.ids) : group.ids[0]
        if (!id || !group.ids.includes(id)) return
        switchTo(id)
    }
    function goToMessage(id) {
        fileSheet.close()
        if (session.inlineView && !session.split) session.conversation()
        chat.reveal(id)
    }
    function devices() { session.release(); chooser.showFor() }
    function accounts() { session.release(); account.open() }
    function invitations() { session.release(); invite.open() }
    function friendInfo(group, picker = null) { session.release(); people.showFor(group, picker) }
    function details(d) { session.release(); detail.showFor(d) }
    function transfers() { session.release(); tasks.open() }
    function drivePanel(message = "") { session.release(); cloud.showDrive(message) }
    function storagePanel() { session.release(); cloud.storage.open() }
    function securityPanel() { session.release(); detail.security.open() }
    function sendDriveTo(ids) { session.release(); chooser.showFor(null, ids) }
    function searchInChat() {
        session.release()
        if (session.inlineView && !session.split) session.conversation()
        chat.toggleSearch()
    }
    function messageMenu(m) { session.release(); operations.showFor(m) }
    function primaryAttachment(m, fromFiles = false) {
        const latest = desk.messages.find(item => item.id === m.id && item.transferId === m.transferId)
        if (!activePeer || !latest || latest.peer !== peerId || latest.retracted) return
        const job = byTransferId(latest.transferId)
        session.release()
        if (Theme.localPhoto(latest)) {
            picture.showFor(latest)
        } else if (Theme.incomingOffer(latest, job) || Theme.canDownload(latest, job)) {
            desk.download(latest.id)
        } else if (fromFiles) {
            goToMessage(latest.id)
        } else if (latest.localPath && latest.type === "voice" && desk.audioAvailable) {
            desk.playVoice(latest.id)
        }
    }
    function quote(m) { chat.quote(m) }
    function forward(m) { chooser.showFor(m) }
    function filePane() {
        session.release()
        if (canDock) Theme.toggleFiles()
        else if (showAlbum) gallery.focusSearch()
        else fileSheet.open()
    }
    function confirm(title, detail, accept, callback, danger = false, cancel = null) {
        session.release()
        confirmation.ask(title, detail, accept, callback, danger, cancel)
    }
    function alert(text) { app.notify(text) }
    function deleteArchive(id, name) {
        cloud.preview([id], name)
    }
    function copy(text) {
        if (!text) return
        desk.copyText(text)
        alert("已复制")
    }
    function stillSelected(id) {
        if (id === stage.peerId && stage.activePeer) return true
        alert("目标设备已改变，请重新选择。")
        return false
    }
    function byTransferId(id) {
        return id ? desk.transfers.find(t => t.id === id) || ({}) : ({})
    }

    Connections {
        target: desk
        function onDevicesChanged() {
            if (stage.expandedFriendId && !desk.devices.some(d => !d.mine && !d.pending
                    && (d.ownerId || d.id) === stage.expandedFriendId)) stage.expandedFriendId = ""
        }
        function onNotice(text) { stage.alert(text) }
        function onQuotaAlert(text) { stage.drivePanel(text) }
    }
    Shortcut { enabled: stage.acceptsShortcuts; sequence: "Ctrl+K"; onActivated: stage.devices() }
    Shortcut { enabled: stage.acceptsShortcuts; sequence: "Ctrl+J"; onActivated: stage.transfers() }
    Shortcut { enabled: stage.acceptsShortcuts; sequence: "Ctrl+,"; onActivated: stage.accounts() }
    Shortcut { enabled: stage.acceptsShortcuts; sequence: "F5"; onActivated: desk.refresh() }
    Shortcut {
        enabled: stage.acceptsShortcuts && stage.activePeer
        sequence: "Ctrl+F"; onActivated: stage.searchInChat()
    }
    Shortcut {
        enabled: stage.acceptsShortcuts && stage.activePeer
        sequence: "Ctrl+O"; onActivated: desk.chooseFiles()
    }

    Rectangle {
        id: bar
        width: parent.width
        height: stage.low ? 43 : stage.showTopPeers ? 60 : 51
        color: Theme.album ? Theme.paper : Theme.panel
        RowLayout {
            anchors.fill: parent
            anchors.leftMargin: stage.narrow ? 8 : 15
            anchors.rightMargin: stage.narrow ? 8 : 12
            spacing: stage.narrow ? 2 : 7
            ActionButton {
                objectName: "deviceSwitcher"
                glyph: "menu"
                hint: "全部设备  Ctrl+K"
                extent: 36
                onClicked: stage.devices()
            }
            Mark { size: 26; visible: stage.width >= 400 }
            Ink {
                visible: stage.width >= 355
                text: "PaDesk"
                font.family: Qt.platform.os === "windows" ? "Segoe UI" : "Noto Sans"
                font.pixelSize: 21
                font.letterSpacing: -0.6
                font.weight: Font.DemiBold
                Layout.rightMargin: stage.narrow ? 0 : 9
            }
            DeviceStrip {
                host: stage
                visible: stage.showTopPeers
                horizontal: true
                Layout.fillWidth: true
                Layout.fillHeight: true
                Layout.minimumWidth: 70
            }
            Item { visible: !stage.showTopPeers; Layout.fillWidth: true }
            ActionButton {
                objectName: "coreStatus"
                hint: (desk.statusText || (desk.online ? "核心在线" : "核心离线")) + " · 刷新 F5"
                glyph: desk.online ? "bars" : "refresh"
                text: stage.width >= 590 ? (desk.online ? "PaCore 在线" : "核心离线") : ""
                tone: desk.online ? Theme.muted : Theme.warning
                extent: 35
                horizontalPadding: 8
                onClicked: desk.refresh()
            }
            Divider { visible: !stage.narrow; Layout.preferredHeight: 18; Layout.leftMargin: 2; Layout.rightMargin: 2 }
            ActionButton {
                objectName: "openDrive"
                glyph: "cloud"
                text: stage.width >= 795 ? "云盘" : ""
                hint: "私人云盘 · " + desk.usedText + " / " + desk.quotaText
                tone: desk.quotaExceeded ? Theme.bad : desk.quotaWarning ? Theme.warning : Theme.muted
                extent: 36
                onClicked: stage.drivePanel()
            }
            ActionButton {
                objectName: "transferCenter"
                glyph: "sync"; hint: "传输记录  Ctrl+J"
                extent: 36
                onClicked: stage.transfers()
                Rectangle {
                    visible: stage.runningCount > 0
                    width: 8; height: 8; radius: 4
                    color: Theme.accent
                    anchors.top: parent.top; anchors.right: parent.right; anchors.margins: 4
                }
            }
            ActionButton {
                objectName: "openAppearance"
                glyph: "palette"; hint: "外观与布局"
                extent: 36
                onClicked: stage.app.editAppearance()
            }
            ActionButton {
                objectName: "addFriend"
                visible: stage.width >= 500
                glyph: "invite"; hint: "添加好友或邀请成员"
                extent: 36
                onClicked: stage.invitations()
            }
            AbstractButton {
                id: profile
                objectName: "openAccount"
                hoverEnabled: true
                Accessible.name: "账号与设备设置"
                implicitWidth: 37; implicitHeight: 37
                onClicked: stage.accounts()
                background: Rectangle {
                    anchors.fill: parent; anchors.margins: 3
                    radius: width / 2
                    color: profile.hovered ? Theme.selected : Theme.accent
                    border.color: Theme.fg
                    border.width: profile.visualFocus ? 2 : 0
                }
                contentItem: Ink {
                    text: (desk.displayName || desk.loginName || "P").slice(0, 1).toUpperCase()
                    color: profile.hovered ? Theme.accent : Theme.accentInk
                    horizontalAlignment: Text.AlignHCenter
                    font.pixelSize: 14
                    font.weight: Font.DemiBold
                }
                Rectangle {
                    visible: desk.pendingDevices.length > 0 || (desk.owner && !!desk.recoveries?.length)
                    width: 11; height: 11; radius: 6; border.width: 2; border.color: Theme.panel
                    color: Theme.warning
                    anchors.right: parent.right; anchors.top: parent.top
                }
                Hint { show: profile.hovered; text: "账号与设备设置  Ctrl+," }
                HoverHandler { cursorShape: Qt.PointingHandCursor }
            }
        }
        Divider { anchors.bottom: parent.bottom; width: parent.width }
    }
    RemoteController { id: session; host: stage }
    RemoteBanner {
        id: activity
        controller: session
        anchors.top: bar.bottom
        width: parent.width
    }
    DeviceStrip {
        objectName: "deviceSidebar"
        id: rail
        host: stage
        anchors.top: activity.bottom; anchors.bottom: parent.bottom
        width: stage.listWidth
        visible: width > 0
        compact: Theme.rail
    }
    DeviceStrip {
        id: bottom
        objectName: "quickDevices"
        host: stage
        width: parent.width
        anchors.bottom: parent.bottom
        horizontal: true
        compact: true
        height: stage.showBottomPeers ? 59 : 0
        visible: height > 0
    }
    Item {
        id: center
        anchors.left: rail.right
        anchors.right: parent.right
        anchors.top: activity.bottom
        anchors.bottom: bottom.top
        clip: true
        WelcomePanel {
            visible: !stage.activePeer
            host: stage
            anchors.fill: parent
        }
        Item {
            id: content
            anchors.horizontalCenter: parent.horizontalCenter
            height: parent.height
            width: Theme.pocket && !session.inlineView ? Math.min(810, parent.width) : parent.width
            visible: stage.activePeer
            Rectangle {
                id: headline
                height: stage.low ? 49 : Theme.study ? 70 : 62
                color: Theme.panel
                width: parent.width
                RowLayout {
                    anchors.fill: parent
                    anchors.leftMargin: stage.narrow ? 8 : 16
                    anchors.rightMargin: stage.narrow ? 8 : 16
                    spacing: stage.narrow ? 3 : 8
                    ActionButton {
                        visible: stage.narrow
                        glyph: "left"; hint: "选择设备"; extent: 34
                        onClicked: stage.devices()
                    }
                    DeviceBadge {
                        visible: !stage.narrow && !Theme.pocket && !Theme.study
                        device: stage.current; statusVisible: false
                        size: stage.low ? 32 : 38
                        Layout.rightMargin: 3
                    }
                    Column {
                        Layout.fillWidth: true
                        Layout.minimumWidth: 35
                        spacing: 2
                        Ink {
                            objectName: "currentPeerName"
                            text: (!stage.current.mine && (stage.current.alias || stage.current.owner)
                                   ? (stage.current.alias || stage.current.owner) + " · " : "")
                                  + (stage.current.name || "") + (stage.currentTag ? " · " + stage.currentTag : "")
                            elide: stage.currentTag ? Text.ElideMiddle : Text.ElideRight
                            width: parent.width
                            font.weight: Font.DemiBold
                            font.pixelSize: stage.low ? 14 : 16
                        }
                        Row {
                            width: parent.width
                            spacing: 6
                            Rectangle {
                                anchors.verticalCenter: parent.verticalCenter
                                width: 7; height: 7; radius: 4
                                color: stage.current.online && desk.online ? Theme.good : Theme.muted
                            }
                            Ink {
                                objectName: "currentPeerStatus"
                                text: (stage.currentTag && stage.current.owner ? "@" + stage.current.owner + " · " : "")
                                    + (!desk.online ? "状态未知" : stage.current.online ? "在线" : "离线")
                                    + (stage.current.platform ? " · " + stage.current.platform : "")
                                    + (stage.current.mine || stage.currentTag ? "" : " · " + (stage.current.owner || "好友"))
                                width: parent.width - 13
                                color: Theme.muted; font.pixelSize: 12
                            }
                        }
                    }
                    ActionButton {
                        objectName: "searchMessages"
                        glyph: "search"; hint: "搜索聊天记录  Ctrl+F"
                        selected: chat.searching; onClicked: stage.searchInChat()
                    }
                    ActionButton {
                        objectName: "conversationFiles"
                        glyph: stage.canDock ? "panel" : "folder"
                        hint: stage.showFiles ? "收起会话文件" : "会话文件"
                        selected: stage.showFiles
                        onClicked: stage.filePane()
                    }
                    ActionButton {
                        objectName: "deviceDetails"
                        glyph: "more"; hint: "设备详情"
                        onClicked: stage.details(stage.current)
                    }
                    ActionButton {
                        objectName: "requestRemote"
                        visible: session.canStart
                        glyph: "remote"; text: stage.narrow ? "" : "远控"
                        kind: "accent"; hint: "请求远程桌面"; extent: 36
                        onClicked: session.ask()
                    }
                }
                Divider { anchors.bottom: parent.bottom; width: parent.width }
            }
            FilePane {
                id: gallery
                host: stage
                grid: true
                visible: stage.showAlbum
                width: visible ? Math.min(700, parent.width * 0.555) : 0
                anchors.left: parent.left; anchors.top: headline.bottom; anchors.bottom: parent.bottom
            }
            FilePane {
                id: sideFiles
                host: stage
                visible: stage.showFiles
                width: visible ? (Theme.rail ? 252 : 222) : 0
                anchors.right: parent.right; anchors.top: headline.bottom; anchors.bottom: parent.bottom
            }
            RemotePanel {
                id: monitor
                controller: session
                visible: session.inlineView
                anchors.top: headline.bottom; anchors.bottom: parent.bottom
                anchors.left: parent.left
                width: visible ? (session.split ? parent.width - Math.min(426, Math.max(318, parent.width * 0.315)) : parent.width) : 0
            }
            ChatView {
                id: chat
                objectName: "chat"
                host: stage
                visible: !session.inlineView || session.split
                anchors.top: headline.bottom; anchors.bottom: parent.bottom
                anchors.left: session.inlineView ? monitor.right : gallery.right
                anchors.right: sideFiles.left
                TapHandler {
                    acceptedButtons: Qt.AllButtons
                    onPressedChanged: if (pressed) session.release()
                }
            }
        }
    }

    DeviceChooser { id: chooser; host: stage }
    FriendSheet { id: people; host: stage }
    DeviceSheet { id: detail; host: stage }
    InviteSheet { id: invite; host: stage }
    AccountSheet { id: account; host: stage }
    MessageSheet { id: operations; host: stage }
    ImagePreview { id: picture; host: stage }
    TransferSheet { id: tasks; host: stage }
    DriveSheet { id: cloud; host: stage }
    ConfirmSheet { id: confirmation }
    Sheet {
        id: fileSheet
        title: denseHeader && stage.current.name ? "会话文件 · " + stage.current.name : "会话文件"
        subtitle: denseHeader ? "" : stage.current.name || ""
        denseHeader: heightLimit < 390
        startGap: denseHeader ? 4 : 8
        inset: 8
        FilePane {
            host: stage
            inSheet: true
            width: parent.width
            height: Math.min(520, fileSheet.heightLimit - fileSheet.headerHeight - fileSheet.startGap - fileSheet.endGap)
        }
    }
}
