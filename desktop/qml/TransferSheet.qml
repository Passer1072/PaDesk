import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Layouts
import "theme"

Sheet {
    id: panel
    objectName: "transferSheet"
    required property var host
    property bool activeOnly: false
    title: "传输记录"
    helpText: "归档完成后可以关闭发送设备。对方下载并校验后，状态才会变为已保存。"
    preferredWidth: 536
    denseHeader: heightLimit < 480
    inset: width < 400 ? 12 : 20
    startGap: denseHeader ? 8 : 14
    endGap: denseHeader ? 8 : inset
    bodyGap: denseHeader ? 8 : 12
    Row {
        id: tabs
        spacing: 6
        ActionButton {
            text: "全部传输"; selected: !panel.activeOnly
            onClicked: panel.activeOnly = false
        }
        ActionButton {
            text: "未完成"; selected: panel.activeOnly
            onClicked: panel.activeOnly = true
        }
        ActionButton {
            objectName: "openLibrary"
            text: "云盘"; glyph: "cloud"
            onClicked: { panel.close(); panel.host.drivePanel() }
        }
    }
    ListView {
        id: list
        objectName: "transferList"
        width: parent.width
        readonly property real budget: panel.heightLimit - panel.headerHeight - tabs.height
              - panel.startGap - panel.endGap - panel.bodyGap
        readonly property int rowSize: width > 350 ? 101 : 96
        readonly property int rowsFit: Math.max(1, Math.floor((budget + spacing) / (rowSize + spacing)))
        height: Math.min(5, rowsFit) * (rowSize + spacing) - spacing
        clip: true
        spacing: 9
        snapMode: model.some(task => task.error) ? ListView.NoSnap : ListView.SnapToItem
        boundsBehavior: Flickable.StopAtBounds
        ScrollBar.vertical: ScrollBar { policy: ScrollBar.AsNeeded }
        // A single mouse notch can be shorter than half a card. Move one card
        // per detent, preserving pixel scrolling and long error messages.
        WheelHandler {
            target: null
            acceptedDevices: PointerDevice.Mouse
            onWheel: event => {
                const index = list.indexAt(1, list.contentY + list.spacing + 1)
                const row = list.itemAtIndex(index)
                if (!event.angleDelta.y || event.pixelDelta.y || !row) {
                    event.accepted = false
                    return
                }
                const end = row.y + row.height - list.height
                if (event.angleDelta.y < 0 && list.contentY + 1 < end)
                    list.contentY = Math.min(end, list.contentY + list.height * 0.8)
                else if (event.angleDelta.y > 0 && list.contentY > row.y + 1)
                    list.contentY = Math.max(row.y, list.contentY - list.height * 0.8)
                else {
                    const next = index - Math.sign(event.angleDelta.y) * Math.max(1, Math.round(Math.abs(event.angleDelta.y) / 120))
                    const target = Math.max(0, Math.min(list.count - 1, next))
                    if (target !== index) list.positionViewAtIndex(target, ListView.Beginning)
                }
                event.accepted = true
            }
        }
        model: !panel.visible ? [] : desk.transfers.filter(t => !panel.activeOnly || ["uploading", "downloading", "paused", "failed", "queued", "preparing", "waiting", "direct", "cloudWait"].includes(t.state))
        delegate: Rectangle {
            id: card
            required property var modelData
            readonly property var task: modelData
            readonly property bool showProgress: Theme.running(task.state) || task.state === "paused"
            width: list.width - 6
            height: Math.max(list.rowSize, lines.implicitHeight + (panel.denseHeader ? 16 : 21))
            visible: y + height > list.contentY && y < list.contentY + list.height
            radius: Theme.radius
            color: Theme.paper
            border.color: Theme.line
            ColumnLayout {
                id: lines
                x: 11; anchors.verticalCenter: parent.verticalCenter; width: parent.width - 22
                spacing: panel.denseHeader ? 4 : 7
                RowLayout {
                    Layout.fillWidth: true
                    spacing: 7
                    FileGlyph { file: card.task; visible: list.width > 350 }
                    ColumnLayout {
                        Layout.fillWidth: true
                        spacing: 3
                        Ink {
                            Layout.fillWidth: true; Layout.minimumWidth: 20
                            text: card.task.fileName || ""
                            elide: Text.ElideMiddle
                            font.weight: Font.DemiBold
                        }
                        Ink {
                            Layout.fillWidth: true; Layout.minimumWidth: 20
                            text: (card.task.direction === "upload" ? "发送到 " : "来自 ") + card.task.deviceName + "  ·  " + card.task.time
                            font.pixelSize: 12; color: Theme.muted
                        }
                    }
                    TransferControls { host: panel.host; task: card.task }
                    ActionButton {
                        visible: !!card.task.localPath && ["hosted","delivered","saved"].includes(card.task.state)
                        glyph: "folder"; hint: "在文件夹中显示"; extent: 33
                        onClicked: desk.revealFile(card.task.messageId)
                    }
                    ActionButton {
                        visible: card.task.state === "hosted" && card.task.direction === "upload"
                        glyph: "trash"; hint: "删除核心存储副本"; extent: 33
                        onClicked: panel.host.deleteArchive(card.task.id, card.task.fileName)
                    }
                }
                Meter { Layout.fillWidth: true; visible: card.showProgress; progress: card.task.progress }
                RowLayout {
                    Layout.fillWidth: true
                    Ink {
                        text: (card.task.smallFallback && Theme.running(card.task.state) ? "备用通道" : Theme.offerText(card.task) || Theme.stateText(card.task.state)) + (card.showProgress ? " " + Math.floor(100 * Theme.percent(card.task.progress)) + "%" : "")
                        Layout.minimumWidth: 1
                        wrapMode: Text.Wrap
                        color: card.task.state === "failed" ? Theme.bad : Theme.accent
                        font.pixelSize: 12
                    }
                    Ink {
                        Layout.fillWidth: true
                        Layout.minimumWidth: 1
                        horizontalAlignment: Text.AlignRight
                        elide: Text.ElideMiddle
                        text: (card.showProgress && card.task.doneText ? card.task.doneText + " / " : "") + (card.task.sizeText || "") + (card.task.speedText && Theme.running(card.task.state) ? " · " + card.task.speedText : "")
                        color: Theme.muted; font.pixelSize: 12
                    }
                    OfferActions { task: card.task }
                }
                Ink {
                    visible: !!card.task.error
                    Layout.fillWidth: true
                    text: card.task.error || ""
                    wrapMode: Text.Wrap
                    color: Theme.bad; font.pixelSize: 12
                }
            }
        }
        Ink {
            anchors.centerIn: parent
            visible: list.count === 0
            text: panel.activeOnly ? "所有传输已结束" : "还没有传输记录"
            color: Theme.muted
        }
    }
}
