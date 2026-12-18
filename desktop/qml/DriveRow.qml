import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Layouts
import "theme"

AbstractButton {
    id: row
    required property var entry
    required property var owner
    readonly property bool chosen: owner.selectedIds.includes(entry.id)
    readonly property bool incomplete: entry.state === "uploading"
    readonly property string label: entry.fileName || "归档 · " + String(entry.id).slice(-8)
    readonly property string origin: entry.scope === "drive" ? "独立上传" : "会话归档"
    readonly property string detail: origin + " · " + (entry.deviceName || "") + " · " + entry.time
    readonly property bool selectable: entry.canDelete && !desk.cleanupBusy
    objectName: "driveRow_" + entry.id
    implicitHeight: owner.rowSize
    hoverEnabled: true
    Accessible.name: label + " · " + detail
    Accessible.description: chosen ? "已选择" : "选择文件"
    onClicked: if (selectable) owner.toggle(entry.id)
    background: Rectangle {
        radius: Theme.radius
        color: row.chosen ? Theme.selected : row.hovered ? Theme.chip : "transparent"
        border.color: Theme.accent
        border.width: row.visualFocus ? 1 : 0
    }
    contentItem: RowLayout {
        spacing: row.owner.compact ? 6 : 11
        Item { Layout.preferredWidth: row.owner.compact ? 1 : 4 }
        Rectangle {
            implicitWidth: 18; implicitHeight: 18; radius: 5
            color: row.chosen ? Theme.accent : "transparent"
            border.color: row.chosen ? Theme.accent : Theme.muted
            opacity: row.selectable ? 1 : 0.4
            Glyph {
                visible: row.chosen; anchors.centerIn: parent
                name: "check"; ink: Theme.accentInk; size: 13
            }
        }
        FileGlyph {
            visible: !row.owner.tiny
            file: row.entry
            Layout.preferredWidth: 39; Layout.preferredHeight: 39
        }
        ColumnLayout {
            Layout.fillWidth: true; Layout.minimumWidth: 20
            spacing: 4
            Ink {
                Layout.fillWidth: true; Layout.minimumWidth: 10
                text: row.label
                elide: Text.ElideMiddle; font.weight: Font.Medium
                HoverHandler { id: hover }
                Hint { show: hover.hovered; text: row.label + "\n" + row.detail }
            }
            Ink {
                Layout.fillWidth: true; Layout.minimumWidth: 10
                text: (row.owner.compact ? row.entry.sizeText + " · " : "") +
                    (row.incomplete ? "未完成 · " : "") + (row.owner.tiny ? row.origin : row.detail)
                color: row.incomplete ? Theme.warning : Theme.muted
                font.pixelSize: 12
            }
            Meter {
                visible: row.incomplete && row.entry.progress > 0
                Layout.fillWidth: true; Layout.preferredHeight: 3
                progress: row.entry.progress
            }
        }
        Ink {
            visible: !row.owner.compact
            text: row.entry.sizeText
            Layout.preferredWidth: 105
            horizontalAlignment: Text.AlignRight
            color: Theme.muted; font.pixelSize: 13
        }
        ActionButton {
            objectName: "driveDownload_" + row.entry.id
            visible: !!row.entry.localPath || !!row.entry.canDownload
            enabled: !!row.entry.localPath || desk.online
            glyph: row.entry.localPath ? "folder" : "download"
            hint: row.entry.localPath ? "在文件夹中显示" : "下载到本机"
            extent: 34
            onClicked: {
                if (row.entry.localPath) desk.revealFile(row.entry.messageId)
                else desk.downloadLibrary(row.entry.id)
            }
        }
        ActionButton {
            objectName: "driveDelete_" + row.entry.id
            visible: !!row.entry.canDelete
            enabled: row.selectable && desk.online
            extent: 34
            glyph: "trash"; hint: "删除此项"
            tone: hovered ? Theme.bad : Theme.muted
            onClicked: row.owner.preview([row.entry.id], row.label)
        }
    }
    HoverHandler { cursorShape: row.selectable ? Qt.PointingHandCursor : Qt.ArrowCursor }
}

