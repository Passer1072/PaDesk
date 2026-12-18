import QtQuick
import QtQuick.Controls.Basic
import "theme"

Item {
    id: row
    required property var host
    required property var message
    required property var timeline
    readonly property bool mine: !!message.mine
    readonly property bool recalled: !!message.retracted || message.state === "retracted"
    readonly property bool attachment: !recalled && message.type !== "text"
    readonly property bool compact: width < 520
    readonly property int padding: compact ? 12 : 24
    readonly property real usable: Math.max(128, width - padding * 2)
    readonly property real maxContent: Math.max(128, Math.min(630, compact ? usable - 16 : usable * 0.82))
    objectName: "message_" + message.id
    height: stack.implicitHeight + 15
    Rectangle {
        anchors.fill: parent
        color: Theme.selected
        visible: row.timeline.highlightMessage === row.message.id
        opacity: 0.52
    }
    Column {
        id: stack
        x: row.padding
        y: 5
        width: row.usable
        spacing: 3
        AbstractButton {
            visible: !row.recalled && !!row.message.replyText
            width: Math.min(row.maxContent, quote.implicitWidth + 30)
            height: 29
            x: row.mine ? parent.width - width : 0
            hoverEnabled: true
            Accessible.name: "定位引用的消息"
            background: Rectangle {
                radius: 6; color: Theme.chip
                Rectangle { x: 0; width: 3; height: parent.height; color: Theme.accent; radius: 2 }
            }
            contentItem: Ink {
                id: quote
                leftPadding: 10; rightPadding: 8
                text: (row.message.replyText || "").replace(/\s+/g, " ")
                font.pixelSize: 12; color: Theme.muted
            }
            onClicked: row.timeline.reveal(row.message.replyTo)
            HoverHandler { cursorShape: Qt.PointingHandCursor }
        }
        Loader {
            id: bubble
            sourceComponent: row.attachment ? fileContent : plainContent
            x: row.mine ? parent.width - width : 0
        }
        Row {
            x: row.mine ? parent.width - width : 0
            height: 24
            spacing: 6
            Ink {
                anchors.verticalCenter: parent.verticalCenter
                width: Math.min(implicitWidth, 120)
                text: row.message.time || ""; font.pixelSize: 11; color: Theme.muted
            }
            Ink {
                anchors.verticalCenter: parent.verticalCenter
                visible: row.mine && !row.recalled
                color: row.message.state === "failed" ? Theme.bad : Theme.muted
                text: row.message.read ? "已读" : row.attachment ? (row.message.seq>0 ? "已发送" : "") : Theme.stateText(row.message.state)
                font.pixelSize: 11
            }
            Ink {
                anchors.verticalCenter: parent.verticalCenter
                visible: desk.historySync && !row.recalled && row.message.seq > 0 && row.usable >= 252
                text: row.message.archived ? "云端已同步" : row.message.available === false ? "仅本机" : "云端待同步"
                color: Theme.muted; font.pixelSize: 11
            }
            Glyph {
                visible: row.mine && row.message.read && !row.recalled
                anchors.verticalCenter: parent.verticalCenter
                name: "read"; ink: Theme.accent; size: 15
            }
            ActionButton {
                visible: !row.attachment
                anchors.verticalCenter: parent.verticalCenter
                objectName: "textMenu_" + row.message.id
                glyph: "more"; hint: "消息操作"
                extent: 25; iconSize: 15; roundness: 7
                onClicked: row.host.messageMenu(row.message)
            }
        }
    }
    Component {
        id: plainContent
        Rectangle {
            width: Math.min(row.maxContent, Math.max(44, body.implicitWidth + 28))
            height: Math.max(40, body.contentHeight + 18)
            radius: Theme.bubble
            topLeftRadius: row.mine ? radius : 4
            bottomRightRadius: row.mine ? 4 : radius
            color: row.recalled ? Theme.chip : row.mine ? Theme.outgoing : Theme.incoming
            TextEdit {
                id: body
                anchors.centerIn: parent
                width: parent.width - 28
                text: String(row.message.text || (row.recalled ? "消息已撤回" : ""))
                wrapMode: TextEdit.Wrap
                textFormat: TextEdit.PlainText
                readOnly: true
                selectByMouse: true
                persistentSelection: false
                activeFocusOnTab: true
                font.pixelSize: row.recalled ? 13 : 14
                selectionColor: Theme.accent
                selectedTextColor: Theme.accentInk
                color: row.recalled ? Theme.muted : row.mine ? Theme.outgoingInk : Theme.fg
                TapHandler {
                    acceptedButtons: Qt.RightButton
                    onTapped: row.host.messageMenu(row.message)
                }
                TapHandler { onLongPressed: row.host.messageMenu(row.message) }
            }
        }
    }
    Component {
        id: fileContent
        AttachmentCard {
            width: Math.min(row.maxContent, Theme.rail ? 354 : 326)
            host: row.host
            message: row.message
        }
    }
}
