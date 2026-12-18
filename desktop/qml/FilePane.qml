import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Layouts
import "theme"

Rectangle {
    id: pane
    required property var host
    property bool grid: false
    property bool inSheet: false
    property bool searching: false
    property int category: 0
    readonly property var filtered: {
        if (!visible) return []
        const q = searching || inSheet ? query.text.trim().toLowerCase() : ""
        return host.files.filter(m => {
            const name = String(m.fileName || "").toLowerCase()
            if (q && !name.includes(q)) return false
            const symbol = Theme.fileIcon(m)
            return category === 0 || (category === 1 && symbol === "image")
                   || (category === 2 && symbol === "film")
                   || (category === 3 && !["image", "film"].includes(symbol))
        })
    }
    function focusSearch() {
        searching = true
        query.forceActiveFocus()
        query.selectAll()
    }
    Connections {
        target: pane.host
        function onPeerIdChanged() {
            query.clear()
            pane.searching = false
            pane.category = 0
        }
    }
    color: grid ? Theme.bg : Theme.panel
    clip: true
    Divider { visible: !pane.inSheet; x: pane.grid ? parent.width - 1 : 0; height: parent.height }
    ColumnLayout {
        anchors.fill: parent
        anchors.leftMargin: pane.grid ? 20 : 12
        anchors.rightMargin: pane.grid ? 20 : 10
        anchors.topMargin: pane.grid ? 15 : 9
        anchors.bottomMargin: 8
        spacing: 7
        RowLayout {
            visible: !pane.inSheet
            Layout.fillWidth: true
            Ink {
                Layout.fillWidth: true
                text: "会话文件"
                font.pixelSize: pane.grid ? 19 : 15
                font.weight: Font.DemiBold
                leftPadding: 4
            }
            ActionButton {
                hint: pane.searching ? "结束搜索" : "按文件名查找"
                glyph: pane.searching ? "x" : "search"
                extent: 34
                iconSize: 16
                onClicked: {
                    if (pane.searching) { query.clear(); pane.searching = false }
                    else pane.focusSearch()
                }
            }
        }
        Field {
            id: query
            Layout.fillWidth: true
            visible: pane.inSheet || pane.searching
            placeholderText: "查找文件"; glyph: "search"
            clearable: true
            Layout.preferredHeight: 36
            Keys.onEscapePressed: { clear(); pane.searching = false }
        }
        Row {
            spacing: pane.grid ? 8 : 2
            Layout.fillWidth: true
            Repeater {
                model: ["全部", "图片", "视频", "其他"]
                ActionButton {
                    required property int index
                    required property string modelData
                    text: modelData
                    font.pixelSize: 12
                    selected: pane.category === index
                    horizontalPadding: pane.grid ? 11 : 8
                    extent: 31; roundness: 7
                    onClicked: pane.category = index
                }
            }
        }
        Item {
            Layout.fillWidth: true
            Layout.fillHeight: true
            Layout.minimumHeight: 0
            clip: true
            GridView {
                id: list
                width: parent.width
                height: pane.inSheet && parent.height >= 61 ? Math.floor(parent.height / 61) * 61 : parent.height
                snapMode: pane.inSheet ? GridView.SnapToRow : GridView.NoSnap
                clip: true
                cellWidth: Math.max(1, width / (pane.grid ? Math.max(2, Math.floor(width / 192)) : 1))
                cellHeight: pane.grid ? Math.max(136, Math.round(cellWidth * 0.59) + 61) : 61
                boundsBehavior: Flickable.StopAtBounds
                model: pane.filtered.length
                ScrollBar.vertical: ScrollBar { policy: ScrollBar.AsNeeded }
                delegate: AbstractButton {
                    id: entry
                    required property int index
                    readonly property var modelData: pane.filtered[index] || ({ id: "", fileName: "" })
                    objectName: "locate_" + modelData.id
                    hoverEnabled: true
                    width: list.cellWidth - (pane.grid ? 8 : 3)
                    height: list.cellHeight - 3
                    property string pressedId: ""
                    property bool held: false
                    readonly property var task: pane.host.byTransferId(modelData.transferId)
                    readonly property string operation: Theme.localPhoto(modelData) ? "查看大图"
                        : Theme.incomingOffer(modelData,task) || Theme.canDownload(modelData,task) ? "接收" : "查看原消息"
                    Accessible.name: operation + " " + modelData.fileName
                    Accessible.description: "长按或右键打开文件操作"
                    onPressed: { pressedId = modelData.id; held = false }
                    onClicked: if (!held && pressedId === modelData.id) pane.host.primaryAttachment(modelData, true)
                    onPressAndHold: {
                        if (pressedId !== modelData.id) return
                        held = true
                        pane.host.messageMenu(modelData)
                    }
                    Keys.onPressed: event => {
                        if (event.key === Qt.Key_Menu || (event.key === Qt.Key_F10 && (event.modifiers & Qt.ShiftModifier))) {
                            pane.host.messageMenu(modelData)
                            event.accepted = true
                        }
                    }
                    background: Rectangle {
                        radius: Theme.radius
                        color: entry.down ? Theme.selected : entry.hovered ? Theme.chip : "transparent"
                        border.width: entry.visualFocus ? 1 : 0
                        border.color: Theme.accent
                    }
                    contentItem: Item {
                        FileGlyph {
                            id: pict
                            file: entry.modelData; preview: pane.grid
                            x: 4; y: pane.grid ? 4 : 9
                            width: pane.grid ? parent.width - 8 : 39
                            height: pane.grid ? parent.height - 54 : 39
                        }
                        Column {
                            x: pane.grid ? 7 : 52
                            y: pane.grid ? pict.height + 8 : 9
                            width: parent.width - x - 4
                            spacing: 3
                            Ink {
                                text: entry.modelData.fileName
                                width: parent.width; elide: Text.ElideMiddle
                                font.pixelSize: pane.grid ? 13 : 12
                                font.weight: Font.Medium
                            }
                            Ink {
                                text: Theme.fileKind(entry.modelData) + (entry.modelData.sizeText ? " · " + entry.modelData.sizeText : "")
                                width: parent.width
                                font.pixelSize: 11; color: Theme.muted
                            }
                        }
                    }
                    TapHandler { acceptedButtons: Qt.RightButton; onTapped: pane.host.messageMenu(entry.modelData) }
                    HoverHandler { cursorShape: Qt.PointingHandCursor }
                    Hint { text: entry.modelData.fileName + " · " + entry.operation; show: entry.hovered }
                }
            }
            Column {
                visible: list.count === 0
                width: parent.width
                anchors.centerIn: parent
                spacing: 9
                Glyph {
                    visible: parent.parent.height >= 106
                    anchors.horizontalCenter: parent.horizontalCenter
                    name: pane.category === 1 ? "image" : "folder"; size: 31
                }
                Ink {
                    width: parent.width; color: Theme.muted; font.pixelSize: 13
                    horizontalAlignment: Text.AlignHCenter
                    text: pane.category || pane.searching || query.text ? "没有匹配文件" : "暂时没有会话文件"
                }
                ActionButton {
                    anchors.horizontalCenter: parent.horizontalCenter
                    visible: !pane.category && !pane.searching && !query.text && parent.parent.height >= 68
                    text: "发送文件"; glyph: "attach"; kind: "soft"
                    onClicked: desk.chooseFiles()
                }
            }
        }
        OptionRow {
            visible: desk.hasMoreMessages
            Layout.fillWidth: true
            text: "加载更早记录"
            glyph: "clock"
            onClicked: desk.loadOlderMessages()
        }
    }
}
