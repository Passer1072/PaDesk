import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Layouts
import "theme"

// The drive is independent from a conversation. Opening it is the only action
// that asks the bridge to fetch encrypted file metadata.
Sheet {
    id: drive
    objectName: "driveSheet"
    property StorageSheet storage: StorageSheet {}
    required property var host
    property int category: 0
    property var selectedIds: []
    property string notification: ""
    property string previewName: ""
    property int firstRow: 0
    property string firstId: ""
    property string selectedAnchor: ""
    onSelectedIdsChanged: if (selectedAnchor && !selectedIds.includes(selectedAnchor)) selectedAnchor = ""
    readonly property bool shortPanel: heightLimit < 520
    readonly property bool low: heightLimit < 365
    readonly property bool marking: selectedIds.length > 0
    readonly property real rowSize: shortPanel ? 55 : compact ? 70 : 64
    denseHeader: shortPanel
    bodyGap: low ? 5 : shortPanel ? 8 : 12
    startGap: low ? 4 : shortPanel ? 8 : 14
    endGap: shortPanel ? 8 : inset
    readonly property bool compact: width < 625
    readonly property bool tiny: width < 475
    readonly property bool unassigned: desk.authenticated && desk.quotaBytes === 0
    readonly property bool uploadingAllowed: !unassigned && desk.driveReady && desk.online && desk.availableBytes > 0 && !desk.cleanupBusy
    readonly property var filtered: {
        if (!visible) return []
        const term = filter.text.trim().toLowerCase()
        return desk.library.filter(item =>
            (category === 0 || category === 1 && item.scope === "drive" || category === 2 && item.scope === "chat"
               || category === 3 && item.state === "uploading")
            && (!term || [item.fileName, item.deviceName].join(" ").toLowerCase().includes(term)))
    }
    readonly property var selectable: filtered.filter(item => item.canDelete).map(item => item.id)
    readonly property bool allMarked: selectable.length > 0 && selectable.every(id => selectedIds.includes(id))
    readonly property bool sendable: selectedIds.length > 0 && selectedIds.every(id => filtered.some(
                   item => item.id === id && item.localPath && item.state === "committed"))
    readonly property string warning: unassigned ? "未分配容量" : notification || (desk.quotaExceeded ? "空间不足，请清理云盘"
        : desk.quotaWarning ? "可用空间不足 10%" : desk.driveStatus || "")
    preferredWidth: 846
    inset: tiny ? 12 : 20
    title: shortPanel && desk.historySync && width < 336 ? "云盘" : "私人云盘"
    // Keep the same controls reachable without spending a full file row on
    // chat usage when the list must fit below a short window's toolbars.
    headingTools: Loader {
        active: drive.shortPanel && !!desk.historySync
        width: active ? Math.min(231,drive.width - (drive.width < 336 ? 141 : 168)) : 0
        sourceComponent: drive.historySummary
    }
    property Component historySummary: Component {
        RowLayout {
            id: summary
            readonly property bool tight: drive.shortPanel && width < 193
            spacing: tight ? 2 : 6
            Rectangle { visible: summary.width >= 164; implicitWidth: 7; implicitHeight: 7; radius: 4; color: Theme.good }
            Ink {
                objectName: "historyUsage"
                text: "聊天记录 " + desk.historyText
                Layout.minimumWidth: 0
                font.pixelSize: 12; color: Theme.fg
            }
            HelpButton {
                objectName: "historyUsageHelp"
                subject: "聊天记录"
                extent: drive.shortPanel ? 22 : 24
                explanation: "加密聊天记录在本账号已批准的设备间同步。附件单独计入文件占用，清理文件不会删除聊天记录。"
            }
            Item { Layout.fillWidth: true }
            ActionButton {
                objectName: "openStorage"
                text: summary.tight ? "管理" : "存储管理"; kind: "soft"
                hint: "存储管理"
                extent: drive.shortPanel ? 28 : 33
                horizontalPadding: summary.tight ? 5 : 9
                onClicked: drive.storage.open()
            }
        }
    }
    helpText: "单独上传只放入云盘。聊天附件自动归档，共用容量。列表分批加载，按范围清理会包含未加载的文件。"
              + (desk.historySync ? "聊天记录已计入已用容量，清理文件会保留聊天记录。" : "")
    function showDrive(warningText = "") {
        notification = warningText
        if (!visible) open()
        else if (!desk.loadingLibrary) desk.refreshDrive()
    }
    function toggle(id) {
        if (selectedIds.includes(id)) selectedIds = selectedIds.filter(x => x !== id)
        else if (selectedIds.length < 500) {
            selectedIds = selectedIds.concat([id])
            // The selection bar may consume the last visible row. Keep the
            // item that opened it visible in the resized list.
            selectedAnchor = id
            Qt.callLater(revealSelection)
        }
        else host.alert("一次最多勾选 500 项。")
    }
    // Item heights change at the compact and short breakpoints. Pixel
    // offsets from an earlier layout would cut the first and last rows.
    function resetPosition() {
        firstRow = 0
        firstId = ""
        files.positionViewAtBeginning()
    }
    function rememberPosition() {
        const step = rowSize + files.spacing
        firstRow = Math.max(0, Math.round((files.contentY - files.originY) / step))
        firstId = firstRow && firstRow < filtered.length ? filtered[firstRow].id : ""
    }
    function syncTransfers() {
        if (!visible) return
        if (marking) {
            const available = new Set(selectable)
            const remaining = selectedIds.filter(id => available.has(id))
            if (remaining.length !== selectedIds.length) selectedIds = remaining
        }
        restorePosition()
    }
    function restorePosition() {
        if (!visible || !files.count || files.moving || driveBar.pressed) return
        files.forceLayout()
        let row = firstRow
        if (firstId && filtered[row]?.id !== firstId) {
            const index = filtered.findIndex(item => item.id === firstId)
            if (index >= 0) row = index
        }
        row = Math.min(row, Math.max(0, files.count - Math.min(7, files.rowsFit)))
        const offset = files.contentY - files.originY
        if (Math.abs(offset - row * (rowSize + files.spacing)) > 0.5)
            files.positionViewAtIndex(row, ListView.Beginning)
        if (selectedAnchor) revealSelection()
        else rememberPosition()
    }
    function revealSelection() {
        if (!visible || !selectedAnchor || files.moving) return
        const index = filtered.findIndex(item => item.id === selectedAnchor)
        if (index < 0) return
        files.forceLayout()
        files.positionViewAtIndex(index, ListView.Contain)
        rememberPosition()
    }
    function preview(ids, name = "") {
        if (desk.cleanupBusy || !ids.length) return
        previewName = name
        desk.deleteHostedBatch(ids)
    }
    function previewScope(scope) {
        if (desk.cleanupBusy || marking) return
        previewName = ""
        clean.close()
        desk.previewCleanup(scope)
    }
    function showCleanup(count, bytesText, scope) {
        const labels = {
            all: "本账号的全部云盘文件，含独立上传、会话归档与未完成上传。" + (desk.historySync ? "聊天记录保留。" : ""),
            drive: "本账号的全部独立上传，含未完成上传",
            chat: "仅清理聊天附件，单独上传的文件保留。\n范围包含本账号所有会话及其中未完成的上传。",
            uploads: "本账号的全部未完成上传",
            selection: "指定的文件或文件夹"
        }
        if (!count || !Object.hasOwnProperty.call(labels, scope)) {
            desk.cancelCleanup()
            host.alert("没有可清理的项目。")
            return
        }
        // Always display the server snapshot. A local selection or the current
        // page cannot determine the impact of cleaning an entire scope.
        const item = scope === "selection" && count === 1 && previewName
                   ? "\n" + String(previewName).replace(/[\r\n]/g, " ").slice(0, 56) : ""
        const risk = scope === "uploads" ? "未完成的上传将无法继续。"
            : scope === "drive" || scope === "selection" ? "这些文件将无法从云盘再次下载。" : "受影响的聊天附件将无法再次下载。"
        const details = labels[scope] + item + "\n" + count + " 项 · " + bytesText
              + "\n\n永久删除，无法撤销。" + risk + "接收方和本机已保存的文件不受影响。"
        cleanupConfirm.ask(scope === "all" ? "永久清空云盘文件？" : "永久删除这些项目？", details,
                           scope === "all" ? "永久清空" : "永久删除", () => {
                               selectedIds = []
                               previewName = ""
                               desk.confirmCleanup()
                           }, true, () => { previewName = ""; desk.cancelCleanup() })
    }
    onAboutToShow: {
        selectedIds = []
        category = 0
        resetPosition()
        filter.clear()
        desk.refreshDrive()
    }
    onClosed: {
        storage.close()
        desk.closeDrive()
        selectedIds = []
        notification = ""
        filter.clear()
    }
    onCategoryChanged: { selectedIds = []; resetPosition() }
    property Connections bridgeSignals: Connections {
        target: desk
        function onCleanupReady(count, bytesText, scope) { drive.showCleanup(count, bytesText, scope) }
        function onTransfersChanged() {
            // One update per event-loop turn even when several transfers progress.
            if (drive.visible) Qt.callLater(drive.syncTransfers)
        }
        function onSessionChanged() {
            if (drive.visible && !desk.quotaExceeded && desk.availableBytes > 0) drive.notification = ""
        }
        ignoreUnknownSignals: true
    }
    // A separate modal prevents another open sheet from consuming the final
    // confirmation. Cancellation invalidates the one-time snapshot.
    property ConfirmSheet cleanup: ConfirmSheet {
        id: cleanupConfirm
        objectName: "cleanupConfirmation"
        z: 15000
    }
    property DropArea uploadTarget: DropArea {
        id: uploadZone
        objectName: "driveDropArea"
        parent: drive.contentItem
        anchors.fill: parent
        enabled: drive.visible && drive.uploadingAllowed
        z: 8
        property string owner: ""
        onEntered: drag => {
            drag.accepted = drag.hasUrls && Array.from(drag.urls).every(url => /^file:/i.test(String(url)))
            if (drag.accepted) owner = desk.accountId
        }
        onDropped: event => {
            const who = owner
            const paths = Array.from(event.urls).map(url => String(url))
            if (!who || who !== desk.accountId || !paths.length || !paths.every(url => /^file:/i.test(url))) {
                event.accepted = false
                return
            }
            event.accept(Qt.CopyAction)
            drive.host.confirm("单独上传至私人云盘？", desk.displayName + " · " + paths.length + " 项",
                               "上传", () => {
                if (desk.accountId === who && drive.visible && drive.uploadingAllowed) desk.uploadLibraryUrls(paths)
            })
        }
        Rectangle {
            anchors.fill: parent; anchors.margins: 9
            visible: uploadZone.containsDrag
            color: Qt.alpha(Theme.panel, 0.98); radius: 12
            border.color: Theme.accent; border.width: 2
            Ink {
                anchors.centerIn: parent; color: Theme.accent
                text: "松开后确认上传至私人云盘"
                font.pixelSize: 16; font.weight: Font.DemiBold
            }
        }
    }
    Column {
        id: usage
        width: parent.width
        spacing: drive.shortPanel ? 4 : 7
        RowLayout {
            width: parent.width
            spacing: drive.tiny ? 2 : 6
            Ink {
                Layout.fillWidth: true
                Layout.minimumWidth: 40
                text: "已用 " + desk.usedText + " / " + desk.quotaText
                font.weight: Font.DemiBold; font.pixelSize: drive.tiny ? 12 : 14
            }
            Ink {
                visible: !drive.compact && desk.reservedBytes > 0
                text: "预留 " + desk.reservedText; font.pixelSize: 12; color: Theme.warning
            }
            Ink {
                visible: !drive.tiny && (!drive.compact || (!drive.shortPanel && !desk.reservedBytes))
                text: "可用 " + desk.availableText; font.pixelSize: 12; color: Theme.muted
                Layout.leftMargin: 9
            }
            ActionButton {
                objectName: "quickCleanup"
                text: "一键清理"; glyph: drive.tiny ? "" : "trash"; kind: "soft"
                extent: 34; iconSize: 16; horizontalPadding: drive.tiny ? 7 : 10
                Layout.leftMargin: drive.compact ? 0 : 10
                tone: !drive.unassigned && (desk.quotaWarning || desk.quotaExceeded) ? Theme.bad : Theme.accent
                enabled: !drive.marking && !desk.cleanupBusy && desk.online
                onClicked: drive.previewScope("chat")
            }
            HelpButton {
                objectName: "quickCleanupHelp"
                subject: "一键清理"
                explanation: "仅清理聊天附件，单独上传的文件保留。确认前会先统计本账号所有聊天附件的数量和容量。"
            }
            ActionButton {
                objectName: "cleanupOptions"
                glyph: "more"; hint: "更多清理选项"; extent: 34
                enabled: !drive.marking && !desk.cleanupBusy && desk.online
                onClicked: drive.clean.open()
            }
        }
        Meter {
            id: used
            width: parent.width
            height: 6
            progress: desk.quotaBytes ? desk.usedBytes / desk.quotaBytes : 0
            ink: desk.quotaExceeded ? Theme.bad : desk.quotaWarning ? Theme.warning : Theme.accent
            Rectangle {
                visible: desk.historySync && desk.historyBytes > 0
                width: desk.quotaBytes ? Math.min(parent.width, desk.historyBytes * parent.width / desk.quotaBytes) : 0
                color: Theme.good; radius: 3; height: parent.height
            }
            Rectangle {
                x: Math.min(parent.width, used.progress * parent.width)
                width: Math.max(0, Math.min(parent.width - x, desk.quotaBytes ? desk.reservedBytes * parent.width / desk.quotaBytes : 0))
                color: Theme.warning; radius: 3; height: parent.height
            }
        }
        Loader {
            active: !drive.shortPanel && !!desk.historySync
            visible: active
            width: parent.width
            sourceComponent: drive.historySummary
        }
        Ink {
            visible: !drive.shortPanel && (drive.tiny || (drive.compact && desk.reservedBytes > 0))
            width: parent.width
            text: "可用 " + desk.availableText + (desk.reservedBytes ? "  ·  预留 " + desk.reservedText : "")
            font.pixelSize: 12; color: Theme.muted
        }
        Ink {
            visible: !!drive.warning || (drive.shortPanel && drive.compact)
            objectName: "quotaNotice"
            width: parent.width
            readonly property string balance: "可用 " + desk.availableText + (desk.reservedBytes ? "  ·  预留 " + desk.reservedText : "")
            text: !drive.unassigned && drive.shortPanel && drive.compact ? (drive.warning ? drive.warning + "  ·  " : "") + balance : drive.warning
            font.pixelSize: drive.shortPanel ? 12 : 13
            wrapMode: drive.shortPanel ? Text.NoWrap : Text.Wrap
            maximumLineCount: drive.shortPanel ? 1 : 3
            color: drive.unassigned ? Theme.muted : desk.quotaExceeded ? Theme.bad : drive.warning ? Theme.warning : Theme.muted
            Accessible.description: balance
            Accessible.role: Accessible.AlertMessage
        }
    }
    RowLayout {
        id: searchTools
        visible: !drive.low || !drive.marking
        width: parent.width
        spacing: 6
        Field {
            id: filter
            objectName: "findLibraryFile"
            enabled: !desk.cleanupBusy
            glyph: "search"
            placeholderText: drive.tiny ? "查找文件" : "搜索已加载的文件或设备"
            clearable: true
            Layout.fillWidth: true
            Layout.minimumWidth: 76
            Layout.preferredHeight: drive.low ? 34 : 38
            topPadding: drive.low ? 5 : 10
            bottomPadding: topPadding
            onTextChanged: { drive.selectedIds = []; drive.resetPosition() }
        }
        ActionButton {
            objectName: "uploadDrive"
            extent: drive.low ? 34 : 38
            text: drive.tiny ? "" : "上传文件"
            glyph: "upload"; hint: "单独上传文件到云盘"
            kind: "accent"; enabled: drive.uploadingAllowed
            onClicked: desk.uploadLibraryFiles()
        }
        ActionButton {
            objectName: "uploadDriveFolder"
            extent: drive.low ? 34 : 38
            text: drive.compact ? "" : "上传文件夹"
            glyph: "folder"; hint: "单独上传文件夹到云盘"
            kind: "soft"; enabled: drive.uploadingAllowed
            onClicked: desk.uploadLibraryFolder()
        }
        ActionButton {
            objectName: "refreshDrive"
            extent: drive.low ? 34 : 38
            glyph: "refresh"; hint: "刷新云盘"
            enabled: !desk.loadingLibrary && !desk.cleanupBusy
            onClicked: { drive.resetPosition(); drive.selectedIds = []; desk.refreshDrive() }
        }
    }
    RowLayout {
        id: filters
        width: parent.width
        spacing: drive.tiny ? 2 : 5
        Repeater {
            model: drive.tiny ? ["全部", "独立上传", "会话", "未完成"] : ["全部", "独立上传", "会话归档", "未完成"]
            delegate: ActionButton {
                required property int index
                required property string modelData
                objectName: "driveFilter_" + index
                text: modelData
                extent: 32; horizontalPadding: drive.tiny ? 7 : 11; font.pixelSize: 12
                enabled: !desk.cleanupBusy
                selected: index === drive.category
                onClicked: drive.category = index
            }
        }
        Item { Layout.fillWidth: true }
        ActionButton {
            objectName: "loadOlderDriveCompact"
            visible: drive.low && desk.hasMoreLibrary && !drive.marking
            glyph: "down"; hint: "加载下一页"; extent: 33
            enabled: !desk.loadingLibrary
            onClicked: desk.loadOlderLibrary()
        }
        ActionButton {
            objectName: "selectLoaded"
            selected: drive.allMarked
            glyph: "check"
            hint: drive.allMarked ? "取消勾选" : "勾选本页可清理的项目"
            text: drive.compact ? "" : drive.allMarked ? "取消全选" : "全选已加载"
            enabled: drive.selectable.length > 0 && !desk.cleanupBusy
            extent: 33; iconSize: 16
            onClicked: {
                if (drive.allMarked) drive.selectedIds = []
                else if (drive.selectable.length > 500) drive.host.alert("一次最多勾选 500 项，请缩小范围。")
                else drive.selectedIds = drive.selectable.slice()
            }
        }
    }
    Divider { id: rule; width: parent.width }
    ListView {
        id: files
        objectName: "driveList"
        width: parent.width
        // Compute the actual viewport from the surrounding controls. A fixed
        // minimum list height would push the whole list below a short sheet.
        readonly property real budget: drive.heightLimit - drive.headerHeight - drive.startGap - drive.endGap
            - usage.height - filters.height - rule.height - 3 * drive.bodyGap
            - (searchTools.visible ? searchTools.height + drive.bodyGap : 0)
            - (actions.visible ? actions.height + drive.bodyGap : 0)
        readonly property int rowsFit: Math.max(1, Math.floor((budget + spacing) / (drive.rowSize + spacing)))
        height: Math.min(7, rowsFit) * (drive.rowSize + spacing) - spacing
        snapMode: ListView.SnapToItem
        clip: true
        boundsBehavior: Flickable.StopAtBounds
        model: drive.filtered
        spacing: 3
        reuseItems: true
        onHeightChanged: if (drive.visible) Qt.callLater(drive.restorePosition)
        onMovementStarted: drive.selectedAnchor = ""
        ScrollBar.vertical: ScrollBar {
            id: driveBar
            objectName: "driveScrollBar"
            policy: ScrollBar.AsNeeded
            onPressedChanged: {
                if (pressed) drive.selectedAnchor = ""
                else if (files.count) {
                    const row = Math.round((files.contentY - files.originY) / (drive.rowSize + files.spacing))
                    files.positionViewAtIndex(Math.max(0, Math.min(files.count - 1, row)), ListView.Beginning)
                    drive.rememberPosition()
                    if (files.atYEnd && desk.hasMoreLibrary && !desk.loadingLibrary) desk.loadOlderLibrary()
                }
            }
        }
        onMovementEnded: {
            drive.rememberPosition()
            if (atYEnd && desk.hasMoreLibrary && !desk.loadingLibrary) desk.loadOlderLibrary()
        }
        delegate: DriveRow {
            required property var modelData
            entry: modelData
            owner: drive
            width: files.width - 7
        }
        Ink {
            visible: files.count === 0
            anchors.centerIn: parent
            width: parent.width - 12
            text: desk.loadingLibrary ? "正在加载…" : drive.category || filter.text ? "本页没有匹配文件" : "云盘暂无文件"
            horizontalAlignment: Text.AlignHCenter
            font.pixelSize: 14; color: Theme.muted
        }
    }
    RowLayout {
        id: actions
        visible: drive.marking || !drive.shortPanel || (desk.hasMoreLibrary && !drive.low)
        width: parent.width
        spacing: 5
        Ink {
            Layout.fillWidth: true
            Layout.minimumWidth: 30
            text: drive.selectedIds.length ? "已选 " + drive.selectedIds.length + " 项" : "已加载 " + desk.library.length + " 项"
            font.pixelSize: 12
            color: drive.selectedIds.length ? Theme.accent : Theme.muted
        }
        ActionButton {
            objectName: "loadOlderDrive"
            visible: desk.hasMoreLibrary && !drive.selectedIds.length
            text: desk.loadingLibrary ? "加载中…" : "加载更多"
            hint: "加载下一页"; glyph: "down"; enabled: !desk.loadingLibrary
            onClicked: desk.loadOlderLibrary()
        }
        ActionButton {
            visible: drive.selectedIds.length > 0
            enabled: !desk.cleanupBusy
            glyph: "x"; hint: "清空勾选"
            onClicked: drive.selectedIds = []
        }
        ActionButton {
            objectName: "sendSelectedCloud"
            visible: drive.sendable
            enabled: !desk.cleanupBusy
            text: drive.tiny ? "" : "发给设备"; kind: "soft"; glyph: "forward"; hint: "将本地副本发给设备"
            onClicked: drive.host.sendDriveTo(drive.selectedIds)
        }
        ActionButton {
            objectName: "deleteSelectedCloud"
            visible: drive.selectedIds.length > 0
            enabled: !desk.cleanupBusy && desk.online
            text: "删除所选"; kind: "destructive"; glyph: "trash"
            onClicked: drive.preview(drive.selectedIds.slice())
        }
    }
    property Sheet clean: Sheet {
        id: cleaning
        objectName: "cleanupOptionsSheet"
        title: "更多清理选项"
        helpText: "按范围清理将统计本账号的所有匹配项目，包括尚未加载的文件。确认前可查看实际数量和占用。"
        Column {
            width: parent.width
            spacing: 6
            OptionRow {
                objectName: "cleanupUploads"
                text: "清理未完成上传"; glyph: "clock"; navigate: true; width: parent.width
                onClicked: drive.previewScope("uploads")
            }
            OptionRow {
                objectName: "cleanupDrive"
                text: "清理全部独立上传"; glyph: "upload"; navigate: true; width: parent.width
                onClicked: drive.previewScope("drive")
            }
            Divider { width: parent.width }
            OptionRow {
                objectName: "cleanupEverything"
                text: "清空全部云盘文件"; glyph: "trash"; destructive: true; navigate: true
                width: parent.width
                onClicked: drive.previewScope("all")
            }
        }
    }
}





