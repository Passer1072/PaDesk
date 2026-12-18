import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Layouts
import "theme"

Rectangle {
    id: chat
    required property var host
    readonly property bool compact: host.low || width < 426 || Theme.pocket
    readonly property bool tiny: height < 252
    readonly property string peerId: host.peerId
    readonly property string peerIdentity: host.currentTag ? Theme.peerIdentity(host.current, host.currentTag) : ""
    property string loaded: ""
    property var saved: ({})
    property var quoted: null
    property bool searching: false
    property bool expanded: false
    property string highlightMessage: ""
    property bool followTail: true
    property string anchorId: ""
    property real anchorOffset: 0
    property bool restoring: false
    property bool changingDraft: false
    function saveDraft() {
        if (!changingDraft && loaded && loaded === peerId && typeof desk.saveDraft === "function")
            desk.saveDraft(loaded,editor.text,quoted?.id || "")
    }
    onQuotedChanged: saveDraft()
    property bool pagePending: false
    property string lastSentViewport: ""
    property bool userScrolling: false
    readonly property bool haveOlder: desk.hasMoreMessages && !desk.loadingOlderMessages && !pagePending
    readonly property var attachments: desk.attachmentDrafts || []
    readonly property bool canSend: loaded === peerId && !!host.activePeer && !desk.recording &&
                                    !desk.stagingAttachments && (!!editor.text.trim() || attachments.length > 0)
    color: Theme.album ? Theme.panel : Theme.bg
    clip: true

    function remember() {
        if (!loaded) return
        saved[loaded] = { text: editor.text, quoted: quoted, follow: followTail, anchor: anchorId, offset: anchorOffset }
    }
    function restore() {
        if (loaded === peerId) return
        remember()
        if (desk.recording) desk.stopRecording(false)
        if (searching) closeSearch()
        changingDraft = true
        loaded = peerId
        pagePending = false
        userScrolling = false
        lastSentViewport = ""
        const local = saved[loaded] || (loaded && typeof desk.localDraft === "function" ? desk.localDraft(loaded) : ({}))
        quoted = local.quoted || null
        editor.text = local.text || ""
        editor.cursorPosition = editor.length
        changingDraft = false
        expanded = false
        followTail = local.follow !== false
        anchorId = local.anchor || ""
        anchorOffset = local.offset || 0
        highlightMessage = ""
        restoreTimer.restart()
    }
    function viewportRows() {
        const top = history.contentY
        const bottom = top + history.height
        const rows = []
        for (const item of history.contentItem.children) {
            if (!item.message?.id || !item.visible || item.y + item.height <= top || item.y >= bottom) continue
            rows.push(item)
        }
        return rows.sort((a, b) => a.y - b.y)
    }
    function reportViewport() {
        if (!visible || !host.activePeer || !host.app.active || !host.acceptsShortcuts || history.moving ||
            loaded !== peerId || history.height <= 0 || pagePending || !desk.online) return
        const ids = viewportRows().filter(item => !item.message.mine && !item.message.retracted)
                                  .map(item => item.message.id)
        const signature = peerId + ":" + ids.join(",")
        if (!ids.length || signature === lastSentViewport) return
        lastSentViewport = signature
        for (let i = 0; i < ids.length; i += 40) desk.markVisibleMessages(ids.slice(i, i + 40))
    }
    function requestOlder(explicit) {
        if (!haveOlder || !visible || !host.activePeer || loaded !== peerId) return
        if (!explicit && (searching || history.contentY - history.originY > 132 || !userScrolling)) return
        userScrolling = false
        setAnchor(true)
        pagePending = true
        desk.loadOlderMessages()
        Qt.callLater(finishPage)
    }
    function finishPage() {
        if (!pagePending || desk.loadingOlderMessages) return
        pagePending = false
        restoreScroll()
    }
    function afterScroll() {
        if (history.moving || restoring || pagePending) return
        setAnchor(false)
        requestOlder(false)
        userScrolling = false
        readDelay.restart()
    }
    function setAnchor(force = false) {
        if (restoring || !host.activePeer) return
        followTail = !force && (history.atYEnd || history.contentHeight - history.height + history.originY - history.contentY < 30)
        if (followTail) { anchorId = ""; return }
        const item = viewportRows()[0]
        if (item) {
            anchorId = item.message.id
            anchorOffset = history.contentY - item.y
        }
    }
    function restoreScroll() {
        if (!visible || !host.activePeer || history.moving || pagePending) return
        restoring = true
        history.forceLayout()
        if (followTail) history.positionViewAtEnd()
        else if (anchorId) {
            const i = desk.messages.findIndex(m => m.id === anchorId)
            if (i >= 0) {
                history.positionViewAtIndex(i, ListView.Beginning)
                const item = history.itemAtIndex(i)
                if (item) history.contentY = Math.max(history.originY, Math.min(item.y + anchorOffset,
                    history.contentHeight + history.originY - history.height))
            }
        }
        restoring = false
        readDelay.restart()
    }
    function reveal(id) {
        if (!id) return
        const index = desk.messages.findIndex(m => m.id === id)
        if (index < 0) {
            host.alert("请先加载更早记录，或清除搜索条件。")
            return
        }
        restoreTimer.stop()
        history.forceLayout()
        history.positionViewAtIndex(index, ListView.Center)
        setAnchor()
        highlightMessage = id
        highlightTimer.restart()
    }
    function latest() {
        followTail = true
        anchorId = ""
        history.positionViewAtEnd()
    }
    function toggleSearch() {
        if (searching) closeSearch()
        else {
            searching = true
            searchInput.forceActiveFocus()
            searchInput.selectAll()
        }
    }
    function closeSearch() {
        searchDelay.stop()
        searching = false
        searchInput.clear()
        desk.searchMessages("")
        latest()
        editor.forceActiveFocus()
    }
    function quote(message) {
        quoted = { id: message.id, body: message.fileName || message.text || "" }
        if (searching) closeSearch()
        editor.forceActiveFocus()
    }
    function send() {
        if (!canSend || editor.inputMethodComposing) return
        if (searching) closeSearch()
        const accepted = attachments.length ? desk.submitDraft(loaded,editor.text,quoted?.id || "")
                       : quoted ? desk.reply(quoted.id, editor.text) : desk.sendText(editor.text)
        if (accepted === false) {
            remember()
            editor.forceActiveFocus()
            return
        }
        quoted = null
        editor.clear()
        expanded = false
        editor.forceActiveFocus()
        remember()
        latest()
    }
    function startAudio() {
        if (!host.activePeer || !desk.audioAvailable || desk.recording) return
        if (searching) closeSearch()
        desk.startRecording()
    }

    onPeerIdChanged: Qt.callLater(restore)
    Component.onCompleted: restore()
    onWidthChanged: restoreTimer.restart()
    onHeightChanged: restoreTimer.restart()
    onVisibleChanged: if (visible) restoreTimer.restart()
    Timer { id: restoreTimer; interval: 12; onTriggered: chat.restoreScroll() }
    Timer { id: readDelay; interval: 220; onTriggered: chat.reportViewport() }
    Timer { id: movementDelay; interval: 85; onTriggered: chat.afterScroll() }
    Timer { id: highlightTimer; interval: 1650; onTriggered: chat.highlightMessage = "" }
    Timer { id: searchDelay; interval: 210; onTriggered: desk.searchMessages(searchInput.text.trim()) }
    Connections {
        target: desk
        function onMessagesChanged() {
            if (chat.pagePending) Qt.callLater(chat.finishPage)
            restoreTimer.restart()
        }
        function onStatusChanged() { if (desk.online) readDelay.restart() }
        function onAttachmentDraftsChanged() {
            if (!chat.visible || chat.loaded !== chat.peerId || !desk.attachmentDrafts?.length) return
            Qt.callLater(() => {
                drafts.positionViewAtEnd()
                if (chat.visible && !desk.recording && !chat.searching) editor.forceActiveFocus()
            })
        }
        function onPaginationChanged() { Qt.callLater(chat.finishPage) }
        function onLoadingOlderMessagesChanged() { Qt.callLater(chat.finishPage) }
        ignoreUnknownSignals: true
    }
    Connections {
        target: chat.host
        function onAcceptsShortcutsChanged() { readDelay.restart() }
    }
    Connections {
        target: chat.host.app
        function onActiveChanged() { readDelay.restart() }
    }

    RowLayout {
        id: finder
        height: chat.searching ? 48 : 0
        visible: chat.searching
        x: 11; width: parent.width - 22
        spacing: 4
        Field {
            id: searchInput
            objectName: "messageQuery"
            Layout.fillWidth: true
            Layout.minimumWidth: 40
            Layout.preferredHeight: 36
            glyph: "search"; clearable: true
            placeholderText: "搜索已加载的消息和文件"
            onTextChanged: if (chat.searching) searchDelay.restart()
            onAccepted: { searchDelay.stop(); desk.searchMessages(text.trim()) }
            Keys.onEscapePressed: chat.closeSearch()
        }
        ActionButton {
            objectName: "searchOlder"
            visible: desk.hasMoreMessages
            enabled: chat.haveOlder
            glyph: "clock"; hint: "搜索更早记录"
            text: chat.width > 450 ? "搜索更早" : ""
            extent: 34
            onClicked: chat.requestOlder(true)
        }
        ActionButton { glyph: "x"; hint: "关闭搜索"; onClicked: chat.closeSearch() }
    }
    Item {
        id: scrollArea
        anchors.top: finder.bottom
        anchors.left: parent.left; anchors.right: parent.right
        anchors.bottom: editorBox.top
        anchors.bottomMargin: 5
        clip: true
        ListView {
            id: history
            objectName: "messageHistory"
            anchors.fill: parent
            clip: true
            boundsBehavior: Flickable.StopAtBounds
            reuseItems: true
            cacheBuffer: 380
            // Keep the pointer grab when a read receipt, transfer update or
            // thumbnail changes a row while the user is holding that card.
            readonly property var rows: chat.host.activePeer ? desk.messages : []
            model: rows.length
            ScrollBar.vertical: ScrollBar {
                policy: ScrollBar.AsNeeded
                onPressedChanged: {
                    chat.userScrolling = true
                    if (!pressed) movementDelay.restart()
                }
            }
            onMovementStarted: chat.userScrolling = true
            onMovementEnded: chat.afterScroll()
            onContentYChanged: {
                if (moving && !chat.restoring) chat.userScrolling = true
                if (chat.userScrolling && !chat.restoring) movementDelay.restart()
            }
            onHeightChanged: restoreTimer.restart()
            header: Item {
                width: history.width
                height: desk.hasMoreMessages && !chat.searching ? 40 : 13
                ActionButton {
                    objectName: "loadOlderMessages"
                    visible: desk.hasMoreMessages && !chat.searching
                    anchors.centerIn: parent
                    enabled: chat.haveOlder
                    text: chat.haveOlder ? "更早消息" : "正在加载…"; glyph: "clock"; extent: 30; font.pixelSize: 12
                    onClicked: chat.requestOlder(true)
                }
            }
            delegate: MessageRow {
                required property int index
                width: history.width
                host: chat.host; timeline: chat
                message: history.rows[index] || ({ id: "", type: "text" })
            }
        }
        Column {
            visible: !history.count && chat.host.activePeer
            anchors.centerIn: parent
            width: parent.width - 28
            spacing: 10
            Glyph {
                visible: scrollArea.height > 150
                name: chat.searching ? "search" : "chats"
                anchors.horizontalCenter: parent.horizontalCenter
                size: 36; ink: Theme.accent
            }
            Row {
                anchors.horizontalCenter: parent.horizontalCenter
                spacing: 3
                Ink {
                    anchors.verticalCenter: parent.verticalCenter
                    font.pixelSize: 15
                    text: chat.searching ? "未找到相关记录" : "发送第一条消息"
                    font.weight: Font.DemiBold
                }
                HelpButton {
                    objectName: "composeHelp"
                    subject: "发送消息"
                    explanation: chat.searching ? "" : "选择、拖入或粘贴附件后会先放在当前会话的草稿。Enter 发送，Shift + Enter 换行。"
                }
            }
        }
        ActionButton {
            objectName: "latestMessages"
            visible: !chat.followTail && history.contentHeight > history.height
            anchors.bottom: parent.bottom; anchors.horizontalCenter: parent.horizontalCenter
            anchors.bottomMargin: 6
            glyph: "down"; text: "回到最新"; kind: "soft"; extent: 31; font.pixelSize: 12; roundness: 16
            onClicked: chat.latest()
        }
    }
    Rectangle {
        id: editorBox
        property real inner: chat.compact ? 8 : 10
        anchors.horizontalCenter: parent.horizontalCenter
        anchors.bottom: parent.bottom; anchors.bottomMargin: chat.tiny ? 5 : chat.compact ? 10 : 16
        width: Math.min(parent.width - (chat.compact ? 18 : 38), 920)
        height: tools.height + quoteBar.height + drafts.height + writing.height + (chat.compact ? 10 : 14)
        color: Theme.pocket ? Theme.chip : Theme.panel
        radius: chat.compact && !chat.quoted ? 22 : Theme.radius + 2
        border.color: editor.activeFocus ? Qt.alpha(Theme.accent, 0.65) : Theme.line
        RowLayout {
            id: quoteBar
            visible: !!chat.quoted
            x: editorBox.inner; y: 5
            width: parent.width - x * 2
            height: chat.quoted ? 32 : 0
            spacing: 7
            Glyph { name: "reply"; size: 16; ink: Theme.accent }
            Ink {
                Layout.fillWidth: true; Layout.minimumWidth: 1
                color: Theme.muted; font.pixelSize: 12
                text: String(chat.quoted?.body || "").replace(/\s+/g, " ")
            }
            ActionButton { glyph: "x"; extent: 30; hint: "取消引用"; onClicked: chat.quoted = null }
        }
        RowLayout {
            id: tools
            objectName: "composerTools"
            x: 7; width: parent.width - 14; y: quoteBar.y + quoteBar.height
            visible: !chat.compact && !chat.tiny && !desk.recording
            height: visible ? 39 : 0
            spacing: 1
            ActionButton {
                objectName: "attachFile"; glyph: "attach"; hint: "选择文件  Ctrl+O"
                onClicked: desk.chooseFiles()
            }
            ActionButton {
                objectName: "attachImage"; glyph: "image"; hint: "添加原图"
                onClicked: desk.chooseImages()
            }
            ActionButton {
                objectName: "attachFolder"; glyph: "folder"; hint: "添加文件夹"
                onClicked: desk.chooseFolder()
            }
            ActionButton {
                objectName: "recordVoice"; glyph: "mic"; hint: "录制语音消息"
                visible: desk.audioAvailable; onClicked: chat.startAudio()
            }
            Item { Layout.fillWidth: true }
            ActionButton {
                glyph: chat.expanded ? "collapse" : "expand"
                hint: chat.expanded ? "收起编辑区" : "展开编辑区"
                iconSize: 16; onClicked: { chat.expanded = !chat.expanded; editor.forceActiveFocus() }
            }
        }
        ListView {
            id: drafts
            objectName: "draftAttachments"
            visible: !desk.recording && (count>0 || !!desk.stagingAttachments)
            x: editorBox.inner
            y: tools.y + tools.height
            width: parent.width - 2*x
            height: visible ? (chat.tiny ? 46 : 62) : 0
            model: chat.attachments
            orientation: ListView.Horizontal; spacing: 7
            flickableDirection: Flickable.HorizontalFlick
            snapMode: ListView.SnapToItem
            readonly property int columns: Math.max(1,Math.floor((width+spacing)/((chat.compact ? 183 : 208)+spacing)))
            readonly property real cell: Math.max(1,(width+spacing)/columns-spacing)
            function alignCards(delta) {
                if (!visible || !count) return
                forceLayout()
                const first = Math.round((contentX-originX)/(cell+spacing))
                const next = Math.max(0,Math.min(count-columns,first+delta))
                cancelFlick()
                contentY = originY
                positionViewAtIndex(next,ListView.Beginning)
            }
            Timer {
                id: settleDrafts
                interval: 0
                onTriggered: drafts.alignCards(0)
            }
            onWidthChanged: settleDrafts.restart()
            onCountChanged: settleDrafts.restart()
            clip: true
            boundsBehavior: Flickable.StopAtBounds
            ScrollBar.horizontal: ScrollBar { policy: ScrollBar.AsNeeded }
            WheelHandler {
                target: null
                onWheel: event => {
                    if (drafts.count <= drafts.columns) return
                    const dist = event.pixelDelta.x || event.pixelDelta.y || event.angleDelta.x || event.angleDelta.y
                    drafts.alignCards(-Math.sign(dist)*Math.max(1,Math.round(Math.abs(dist)/120)))
                    event.accepted = true
                }
            }
            Ink {
                anchors.centerIn: parent
                visible: !!desk.stagingAttachments && !drafts.count
                text: "正在准备附件…"; font.pixelSize: 12; color: Theme.muted
                verticalAlignment: Text.AlignVCenter
            }
            delegate: Rectangle {
                id: draft
                required property var modelData
                objectName: "draftAttachment_"+modelData.id
                width: drafts.count > 1 ? drafts.cell : Math.min(chat.compact ? 196 : 236,drafts.width)
                height: drafts.height-5; radius: 9
                color: Theme.chip; border.color: Theme.line
                RowLayout {
                    anchors.fill: parent; anchors.margins: 5; spacing: 7
                    FileGlyph {
                        file: draft.modelData
                        Layout.preferredWidth: chat.tiny ? 29 : 42
                        Layout.preferredHeight: Layout.preferredWidth
                    }
                    Column {
                        spacing: chat.tiny ? 0 : 3
                        Layout.minimumWidth: 0; Layout.fillWidth: true
                        Ink { width: parent.width; text: draft.modelData.fileName; font.pixelSize: 13; elide: Text.ElideMiddle }
                        Ink { width: parent.width; text: draft.modelData.sizeText; color: Theme.muted; font.pixelSize: 11 }
                    }
                    ActionButton {
                        objectName: "removeAttachment_"+draft.modelData.id
                        glyph: "x"; hint: "移除 "+draft.modelData.fileName; extent: 30; iconSize: 15
                        onClicked: { editor.forceActiveFocus(); desk.removeAttachment(draft.modelData.id) }
                    }
                }
            }
        }
        Item {
            id: writing
            x: editorBox.inner
            width: parent.width - x * 2
            y: drafts.y + drafts.height
            readonly property real maxEditorHeight: Math.max(38, Math.min(chat.height * (chat.expanded ? 0.5 : 0.26),
                                                                        chat.height - y - 80))
            height: desk.recording ? 43 : chat.expanded && !chat.tiny ? maxEditorHeight : Math.min(maxEditorHeight, Math.max(38, editor.contentHeight + 12))
            RowLayout {
                anchors.fill: parent
                spacing: 5
                visible: !desk.recording
                ActionButton {
                    objectName: "compactAttachments"
                    visible: chat.compact || chat.tiny
                    glyph: "add"; hint: "添加文件或语音"
                    extent: 34; roundness: 17
                    onClicked: attach.open()
                }
                Flickable {
                    id: editScroll
                    Layout.fillWidth: true; Layout.minimumWidth: 25
                    Layout.fillHeight: true
                    clip: true
                    boundsBehavior: Flickable.StopAtBounds
                    flickableDirection: Flickable.VerticalFlick
                    TextArea.flickable: TextArea {
                        id: editor
                        objectName: "messageEditor"
                        onTextChanged: chat.saveDraft()
                        Accessible.name: "消息输入框"
                        placeholderText: "发消息给" + (chat.host.current.name || "设备") + (chat.host.currentTag ? " " + chat.host.currentTag : "") + "…"
                        textFormat: TextEdit.PlainText
                        wrapMode: TextEdit.Wrap
                        font.pixelSize: 14
                        padding: 6
                        topPadding: 8
                        color: Theme.fg; placeholderTextColor: Theme.muted
                        selectByMouse: true
                        selectionColor: Theme.accent; selectedTextColor: Theme.accentInk
                        background: null
                        Keys.onPressed: event => {
                            if (inputMethodComposing) return
                            if ((event.key === Qt.Key_Enter || event.key === Qt.Key_Return) && !(event.modifiers & Qt.ShiftModifier)) {
                                event.accepted = true
                                chat.send()
                            } else if (event.matches(StandardKey.Paste) && chat.loaded === chat.peerId &&
                                       typeof desk.pasteAttachments === "function" && desk.pasteAttachments()) {
                                event.accepted = true
                            } else if (event.key === Qt.Key_Escape && (chat.quoted || chat.expanded)) {
                                event.accepted = true
                                chat.quoted = null
                                chat.expanded = false
                            }
                        }
                    }
                    ScrollBar.vertical: ScrollBar { policy: ScrollBar.AsNeeded }
                }
                ActionButton {
                    objectName: "sendMessage"; glyph: "send"
                    hint: chat.attachments.length > 0 && desk.transferOffers
                          ? "发送文件邀请。对方接收后可直连，双方会看到彼此的网络地址。空间足够时也会归档。"
                          : "Enter 发送，Shift + Enter 换行"
                    kind: "accent"; extent: 35; roundness: Theme.pocket ? 18 : 10
                    enabled: chat.canSend
                    Layout.alignment: Qt.AlignBottom
                    Layout.bottomMargin: 1
                    onClicked: chat.send()
                }
            }
            RowLayout {
                anchors.fill: parent
                visible: desk.recording
                spacing: 5
                Glyph { name: "wave"; ink: Theme.bad; size: 21 }
                Ink {
                    Layout.fillWidth: true; Layout.minimumWidth: 20
                    text: "录音中  " + desk.recordingSeconds + " 秒"
                    font.pixelSize: 13
                }
                ActionButton {
                    objectName: "cancelVoice"
                    glyph: "x"; hint: "取消录音"; extent: 35
                    onClicked: desk.stopRecording(false)
                }
                ActionButton {
                    objectName: "sendVoice"
                    glyph: "send"; hint: desk.transferOffers ? "发送语音邀请。对方接收后可直连，双方会看到彼此的网络地址。" : "结束录音并发送"; kind: "accent"; extent: 35
                    onClicked: desk.stopRecording(true)
                }
            }
        }
    }
    Sheet {
        id: attach
        title: "发送到 " + (chat.host.current.name || "")
        subtitle: chat.peerIdentity
        Column {
            width: parent.width
            OptionRow { text: "文件"; glyph: "attach"; width: parent.width; onClicked: { attach.close(); desk.chooseFiles() } }
            OptionRow { text: "原图"; glyph: "image"; width: parent.width; onClicked: { attach.close(); desk.chooseImages() } }
            OptionRow { text: "文件夹"; glyph: "folder"; width: parent.width; onClicked: { attach.close(); desk.chooseFolder() } }
            OptionRow {
                text: "语音消息"; glyph: "mic"; width: parent.width; visible: desk.audioAvailable
                onClicked: { attach.close(); chat.startAudio() }
            }
        }
    }
    ConversationDrop {
        objectName: "fileDropArea"
        anchors.fill: parent
        host: chat.host
        device: chat.host.current
    }
}
