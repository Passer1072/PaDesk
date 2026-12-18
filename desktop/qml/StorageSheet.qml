import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Layouts
import "theme"

Sheet {
    id: storage
    objectName: "storageSheet"
    preferredWidth: 570
    denseHeader: heightLimit < 480
    inset: width < 440 ? 12 : 20
    bodyGap: denseHeader ? 8 : 12
    title: "存储管理"
    property bool cloud: true
    onCloudChanged: {
        if (typeof windowHost?.dismissTransient === "function") windowHost.dismissTransient()
    }
    readonly property var stats: desk.storage
    readonly property real cap: Math.min(desk.quotaBytes,500000000)
    readonly property var parts: cloud ? [
        ["聊天记录",desk.historyBytes,Theme.good],
        ["聊天附件",stats.chat_attachment_bytes,Theme.accent],
        ["独立上传",stats.standalone_bytes,"#9989dd"],
        ["未完成上传",desk.reservedBytes,Theme.warning]
    ] : [
        ["聊天记录",stats.localChat,Theme.good], ["图片与影音",stats.media,Theme.accent],
        ["其他文件",stats.files,"#9989dd"], ["预览缓存",stats.previews,Theme.warning],
        ["传输任务",stats.work,"#4196bb"], ["上次导出备份",stats.backup,"#c486a8"]
    ]
    readonly property real used: parts.reduce((n,p) => n + (Number(p[1]) || 0), 0)
    readonly property real total: cloud ? Math.max(1,used,desk.quotaBytes) : Math.max(1,used)
    helpText: cloud ? "聊天记录独立预留容量，默认占总额的三分之一，最多 500 MB。容量不足时滚动移除最早的云端记录。清理不会移除本机记录、附件或好友的副本。"
                    : "本机聊天记录加密长期保留。统计为已跟踪的本机记录、下载、预览内存、任务数据和最近导出的备份，不含数据库开销。导出不含附件原件、草稿和待发内容。"
    function bytes(n) {
        if (n === undefined || n < 0) return "—"
        if (n < 1000) return n + " B"
        const d = n < 1000000 ? 1000 : n < 1000000000 ? 1000000 : 1000000000
        return Number((n/d).toFixed(2)) + (d === 1000 ? " KB" : d === 1000000 ? " MB" : " GB")
    }
    function resetLimit() {
        limit.text = String((Number(stats.chat_quota_bytes) || 0)/1000000)
    }
    onAboutToShow: {
        cloud = desk.historySync
        desk.refreshStorage()
        resetLimit()
    }
    onClosed: { records.close(); prompt.close(); desk.cancelStorage() }
    property ConfirmSheet prompt: ConfirmSheet {}
    property Connections changes: Connections {
        target: desk
        enabled: storage.visible
        function onSessionChanged() { if (!desk.authenticated) storage.close() }
        function onStorageConfirmation(title,description,label) {
            storage.prompt.ask(title,description,label,() => {
                storage.records.checkedIds = []
                desk.confirmStorage()
            },true,() => desk.cancelStorage())
        }
        function onStorageChanged() {
            if (!limit.activeFocus && !limit.edited) storage.resetLimit()
        }
    }
    RowLayout {
        width: parent.width
        spacing: 5
        ActionButton {
            objectName: "localStorage"
            selected: !storage.cloud
            Layout.fillWidth: true; Layout.preferredWidth: 1
            text: "本机存储"
            onClicked: { storage.cloud = false; desk.refreshStorage() }
        }
        ActionButton {
            objectName: "cloudStorage"
            selected: storage.cloud
            Layout.fillWidth: true; Layout.preferredWidth: 1
            text: "云端存储"; enabled: desk.historySync
            onClicked: { storage.cloud = true; desk.refreshStorage() }
        }
    }
    Ink {
        width: parent.width; font.pixelSize: 16; font.weight: Font.DemiBold
        text: storage.cloud ? "已用 " + desk.usedText + " / " + desk.quotaText : "本机合计 " + storage.bytes(storage.used)
    }
    Rectangle {
        width: parent.width; height: 8; radius: 4; color: Theme.line; clip: true
        Row {
            anchors.fill: parent
            Repeater {
                model: storage.parts
                Rectangle {
                    required property var modelData
                    width: (modelData[1]||0) * parent.width / storage.total
                    height: parent.height; radius: 3; color: modelData[2]
                }
            }
        }
    }
    Grid {
        width: parent.width
        columns: width < 370 ? 1 : 2
        columnSpacing: 20
        rowSpacing: 9
        Repeater {
            model: storage.parts
            RowLayout {
                required property var modelData
                width: (parent.width-(parent.columns-1)*parent.columnSpacing)/parent.columns
                spacing: 7
                Rectangle { implicitWidth: 8; implicitHeight: 8; radius: 4; color: modelData[2] }
                Ink { text: modelData[0]; color: Theme.muted; font.pixelSize: 13; Layout.fillWidth: true }
                Ink { text: storage.bytes(modelData[1]); font.pixelSize: 13 }
            }
        }
    }
    Divider { width: parent.width }
    RowLayout {
        width: parent.width
        Ink {
            text: "聊天记录"; font.weight: Font.DemiBold; Layout.fillWidth: true
        }
        ActionButton {
            objectName: "manageHistory"
            text: "管理记录"; kind: "soft"
            enabled: !desk.storageBusy && (!storage.cloud || desk.driveReady)
            onClicked: storage.records.open()
        }
        ActionButton {
            visible: storage.cloud; enabled: desk.online
            glyph: "refresh"; hint: "重试同步"; objectName: "retryHistory"
            onClicked: desk.retryHistory()
        }
    }
    Column {
        visible: storage.cloud
        width: parent.width
        spacing: 9
        Ink {
            width: parent.width
            text: "已同步 " + (storage.stats.chat_count || 0) + " 条   ·   " + desk.historyText + " / " +
                storage.bytes(storage.stats.chat_quota_bytes) + (storage.stats.chat_custom ? "   自定义" : "   默认")
            font.pixelSize: 13; color: Theme.muted; wrapMode: Text.Wrap
        }
        Ink {
            width: parent.width
            visible: !!storage.stats.chat_paused || !desk.online || !desk.driveReady
            text: !desk.online ? "离线中，可查看本机记录" : !desk.driveReady ? (desk.driveStatus || "正在解锁云盘")
                  : "云端同步已暂停，仍可收发聊天。请调整容量或清理云盘。"
            color: Theme.warning; font.pixelSize: 13; wrapMode: Text.Wrap
        }
        Ink {
            width: parent.width; visible: !!text; wrapMode: Text.Wrap
            color: Theme.warning; font.pixelSize: 13
            text: storage.stats.migration_problem || ""
        }
        RowLayout {
            width: parent.width; spacing: 5
            Field {
                id: limit
                property bool edited: false
                objectName: "chatLimit"
                label: "聊天预留容量，单位 MB"; placeholderText: "0–500"
                Layout.fillWidth: true; Layout.minimumWidth: 68
                validator: DoubleValidator { bottom: 0; top: storage.cap/1000000; decimals: 6; notation: DoubleValidator.StandardNotation; locale: "C" }
                inputMethodHints: Qt.ImhFormattedNumbersOnly
                onTextEdited: edited = true
            }
            Ink { text: "MB"; color: Theme.muted; font.pixelSize: 12 }
            ActionButton {
                objectName: "applyChatLimit"; text: "调整"; kind: "soft"; horizontalPadding: 9
                enabled: !desk.storageBusy && desk.driveReady && desk.online && limit.acceptableInput
                onClicked: {
                    limit.edited = false
                    desk.previewStorage("quota",[],Math.round(Number(limit.text)*1000000),false)
                }
            }
            ActionButton {
                objectName: "resetChatLimit"
                text: "恢复默认"; horizontalPadding: 5
                enabled: !desk.storageBusy && desk.driveReady && desk.online
                onClicked: { limit.edited = false; desk.previewStorage("quota",[],0,true) }
            }
        }
        ActionButton {
            width: parent.width
            objectName: "clearCloudHistory"; text: "清空云端聊天记录"; tone: Theme.bad
            enabled: !desk.storageBusy && desk.driveReady && desk.online && desk.historyBytes > 0
            onClicked: desk.previewStorage("cleanup",[],0,false)
        }
    }
    Column {
        width: parent.width
        visible: !storage.cloud
        spacing: 4
        OptionRow {
            width: parent.width; text: "清理预览缓存"; glyph: "trash"
            enabled: !!storage.stats.previews
            onClicked: desk.clearPreviews()
        }
        OptionRow {
            width: parent.width; text: "导出加密备份"; glyph: "download"; objectName: "exportBackup"
            enabled: desk.driveReady && !desk.storageBusy
            onClicked: desk.exportBackup("")
        }
        OptionRow {
            width: parent.width; text: "导入本机记录"; glyph: "upload"; objectName: "importBackup"
            enabled: desk.driveReady && !desk.storageBusy
            onClicked: desk.importBackup("")
        }
    }
    property Sheet records: Sheet {
        id: records
        objectName: "storedHistory"
        title: storage.cloud ? "云端聊天记录" : "本机聊天记录"
        helpText: "按设备、好友名、日期、类型、内容或显示的大小筛选已加载记录。每次最多选择 40 条。未在本机保存的内容只显示设备与日期。"
        preferredWidth: 570
        inset: width < 440 ? 12 : 20
        denseHeader: heightLimit < 480
        bodyGap: 8
        property var checkedIds: []
        property bool selectedPeer: false
        readonly property string peer: selectedPeer ? desk.selectedDeviceId : ""
        function load() {
            checkedIds = []
            term.clear()
            desk.loadStored(storage.cloud,false,peer)
        }
        function titleFor(row) {
            const d = desk.devices.find(item => item.id === row.peer)
            return d ? [d.alias || d.owner, d.name].filter(Boolean).join(" · ") : "历史设备"
        }
        function detailFor(row) {
            const type = ({text:"文字",folder:"文件夹",image:"图片",voice:"语音",video:"视频",file:"附件"})[row.type] || "附件"
            return Qt.formatDateTime(new Date(row.created*1000),"yyyy-MM-dd hh:mm") + " · " + type +
                    (row.size > 0 ? " · "+storage.bytes(row.size) : "")
        }
        onAboutToShow: { selectedPeer = false; load() }
        onClosed: { desk.cancelStorage(); checkedIds = [] }
        RowLayout {
            width: parent.width
            Field {
                objectName: "storedSearch"
                id: term; glyph: "search"; placeholderText: "筛选已加载记录"; clearable: true
                Layout.fillWidth: true; Layout.minimumWidth: 64
                onTextEdited: records.checkedIds = []
            }
            ActionButton {
                objectName: "storedCurrent"
                visible: !!desk.selectedDeviceId
                text: "当前会话"; selected: records.selectedPeer
                onClicked: { records.selectedPeer = !records.selectedPeer; records.load() }
            }
        }
        ListView {
            objectName: "storedRows"
            width: parent.width; height: Math.max(144, Math.min(420,records.heightLimit - 213))
            clip: true; spacing: 4; boundsBehavior: Flickable.StopAtBounds
            ScrollBar.vertical: ScrollBar {}
            model: records.visible ? desk.storedMessages.filter(row =>
                [records.titleFor(row),records.detailFor(row),row.summary].join(" ").toLowerCase().includes(term.text.trim().toLowerCase())) : []
            delegate: AbstractButton {
                required property var modelData
                objectName: "storedRow_" + modelData.id
                width: ListView.view.width; height: 65
                checked: records.checkedIds.includes(modelData.id)
                enabled: checked || records.checkedIds.length<40
                Accessible.name: records.titleFor(modelData) + " " + records.detailFor(modelData)
                background: Rectangle { radius: 9; color: parent.checked ? Theme.selected : parent.hovered ? Theme.chip : Theme.panel }
                contentItem: RowLayout {
                    spacing: 8
                    Rectangle {
                        implicitWidth: 19; implicitHeight: 19; radius: 5
                        border.color: parent.parent.checked ? Theme.accent : Theme.muted
                        color: parent.parent.checked ? Theme.accent : "transparent"
                        Glyph { anchors.centerIn: parent; name: "check"; ink: Theme.accentInk; size: 14; visible: parent.parent.parent.checked }
                    }
                    Column {
                        Layout.fillWidth: true; spacing: 3
                        Ink { width: parent.width; text: records.titleFor(modelData) + (modelData.summary ? "  "+modelData.summary : ""); font.pixelSize: 13 }
                        Ink { width: parent.width; text: records.detailFor(modelData); font.pixelSize: 11; color: Theme.muted }
                    }
                }
                onClicked: records.checkedIds = checked ? records.checkedIds.filter(id => id!==modelData.id)
                                                        : records.checkedIds.concat([modelData.id])
            }
            Ink { anchors.centerIn: parent; visible: !parent.count; text: desk.storageBusy ? "正在读取…" : "暂无匹配记录"; color: Theme.muted }
        }
        RowLayout {
            width: parent.width
            ActionButton {
                text: "加载更多"; enabled: desk.moreStored && !desk.storageBusy
                onClicked: desk.loadStored(storage.cloud,true,records.peer)
            }
            Item { Layout.fillWidth: true }
            ActionButton {
                objectName: "clearSelectedHistory"
                text: "移除选中 " + records.checkedIds.length; kind: "outline"; tone: Theme.bad
                enabled: records.checkedIds.length > 0 && !desk.storageBusy
                onClicked: desk.previewStorage(storage.cloud ? "cleanup" : "local",records.checkedIds,0,false)
            }
        }
    }
}
