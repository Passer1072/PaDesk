import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Layouts
import "theme"

Rectangle {
    id: card
    required property var host
    required property var message
    readonly property var task: host.byTransferId(message.transferId)
    readonly property string transferState: task.state || message.state || ""
    readonly property bool running: Theme.running(transferState)
    readonly property bool ongoing: running || transferState === "paused"
    readonly property bool voice: message.type === "voice" && !!message.localPath && desk.audioAvailable
    readonly property bool canDownload: Theme.canDownload(message, task)
    readonly property bool receive: canDownload || Theme.incomingOffer(message, task)
    readonly property bool photo: Theme.localPhoto(message)
    readonly property bool primary: receive || photo || voice
    readonly property bool saved: !!message.localPath && !running && !["direct","waiting","paused","failed"].includes(transferState)
    readonly property string offerText: Theme.offerText(task,message)
    readonly property bool narrow: width < 295 || host.low
    readonly property real done: Theme.percent(task.progress ?? message.progress)
    readonly property string thumb: String(message.thumbnailUrl || "")
    // Keep the small thumbnail in FileGlyph when a preview would push the
    // filename outside the visible chat area.
    readonly property bool hasImage: !host.low && Theme.isThumbnail(thumb) && Theme.fileIcon(message) === "image"
    height: lines.implicitHeight + (host.low ? 16 : narrow ? 20 : 25)
    color: trigger.down ? Theme.chip : Theme.panel
    radius: Theme.rail ? 10 : 14
    border.color: trigger.visualFocus ? Theme.accent : Theme.line
    // A press belongs to one message. Recycled delegates and a held press must
    // never send a second click to whichever transfer happens to be visible.
    AbstractButton {
        id: trigger
        objectName: "attachment_" + card.message.id
        anchors.fill: parent
        focusPolicy: Qt.StrongFocus
        property string heldId: ""
        property bool showedMenu: false
        Accessible.name: (card.receive ? "接收 " : card.photo ? "查看大图 " : card.voice ? "播放语音 " : "") + card.message.fileName
        Accessible.description: "长按或右键打开文件操作"
        onPressed: { heldId = card.message.id; showedMenu = false }
        onPressAndHold: {
            if (heldId !== card.message.id) return
            showedMenu = true
            card.host.messageMenu(card.message)
        }
        onClicked: if (!showedMenu && heldId === card.message.id && card.primary) card.host.primaryAttachment(card.message)
        Keys.onPressed: event => {
            if (event.key === Qt.Key_Menu || (event.key === Qt.Key_F10 && (event.modifiers & Qt.ShiftModifier))) {
                card.host.messageMenu(card.message)
                event.accepted = true
            }
        }
        HoverHandler { cursorShape: card.primary ? Qt.PointingHandCursor : Qt.ArrowCursor }
    }
    Rectangle {
        visible: Theme.study
        width: 3
        x: 1; y: 6; height: parent.height - 12
        radius: 2; color: Theme.accent
    }
    ColumnLayout {
        id: lines
        anchors.centerIn: parent
        width: parent.width - (card.narrow ? 20 : 27)
        spacing: card.host.low ? 5 : 10
        FileGlyph {
            objectName: "photo_" + card.message.id
            visible: card.hasImage
            Layout.fillWidth: true
            Layout.preferredHeight: Math.min(184, Math.round(parent.width * 0.59), Math.max(62, card.host.height - 338))
            file: card.message
            preview: true
        }
        RowLayout {
            spacing: card.narrow ? 6 : 10
            Layout.fillWidth: true
            FileGlyph {
                objectName: "attachmentIcon_" + card.message.id
                visible: !card.hasImage && card.width > 231
                file: card.message
                Layout.preferredHeight: card.narrow ? 33 : 41
                Layout.preferredWidth: card.narrow ? 33 : 41
            }
            ColumnLayout {
                Layout.fillWidth: true
                Layout.minimumWidth: 18
                spacing: 3
                Ink {
                    objectName: "attachmentTitle_" + card.message.id
                    Layout.fillWidth: true
                    Layout.minimumWidth: 12
                    text: card.message.fileName || "附件"
                    elide: Text.ElideMiddle
                    font.pixelSize: card.narrow ? 13 : 14
                    font.weight: Font.DemiBold
                    HoverHandler { id: fileHover }
                    Hint { show: fileHover.hovered; text: card.message.fileName || "" }
                }
                Ink {
                    Layout.fillWidth: true
                    Layout.minimumWidth: 15
                    font.pixelSize: 12; color: Theme.muted
                    text: (card.message.type === "voice" ? "语音" : Theme.fileKind(card.message)) + (card.message.sizeText ? " · " + card.message.sizeText : "")
                }
            }
            ActionButton {
                objectName: "download_" + card.message.id
                visible: card.canDownload
                glyph: "download"; kind: "soft"; hint: "下载并保存"
                extent: 35; iconSize: 17; roundness: 18
                onClicked: desk.download(card.message.id)
            }
            ActionButton {
                visible: card.saved && card.voice
                glyph: desk.playingId === card.message.id ? "pause" : "play"
                hint: desk.playingId === card.message.id ? "停止播放" : "播放语音"
                kind: "soft"; extent: 35; roundness: 18
                onClicked: desk.playVoice(card.message.id)
            }
            ActionButton {
                visible: card.saved && !card.voice && !card.photo
                glyph: "folder"; kind: "soft"; hint: "在文件夹中显示"
                extent: 35; iconSize: 17; roundness: 18
                onClicked: desk.revealFile(card.message.id)
            }
            TransferControls {
                visible: !!card.task.id && (active || canResume)
                host: card.host
                task: card.task
            }
        }
        Meter { visible: card.ongoing; Layout.fillWidth: true; progress: card.done }
        RowLayout {
            Layout.fillWidth: true
            Ink {
                Layout.fillWidth: true
                text: card.offerText || (card.transferState === "hosted" ? "已归档"
                      : card.transferState === "deleted" ? "核心副本已删除"
                      : card.canDownload ? "可下载至本机"
                      : card.running && card.task.smallFallback ? "备用通道 · " + Math.floor(card.done * 100) + "%"
                      : Theme.stateText(card.transferState) + (card.ongoing ? " · " + Math.floor(card.done * 100) + "%" : ""))
                Layout.minimumWidth: 1
                wrapMode: Text.Wrap
                color: card.transferState === "failed" ? Theme.bad : card.transferState === "deleted" ? Theme.muted : Theme.accent
                font.pixelSize: 12
                font.weight: Font.Medium
            }
            Ink {
                visible: card.running && !!card.task.speedText
                color: Theme.muted; font.pixelSize: 12
                text: card.task.speedText || ""
            }
            OfferActions { task: card.task; message: card.message }
        }
    }
    MouseArea {
        anchors.fill: parent
        acceptedButtons: Qt.RightButton
        property string heldId: ""
        onPressed: heldId = card.message.id
        onClicked: if (heldId === card.message.id) card.host.messageMenu(card.message)
    }
}
