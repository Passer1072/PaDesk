import QtQuick
import QtQuick.Layouts
import "theme"

Rectangle {
    id: panel
    required property var controller
    property bool detached: false
    readonly property var host: controller.host
    readonly property var remote: controller.bridge
    readonly property bool tiny: width < 490 || height < 205
    readonly property bool wide: width >= 750
    readonly property bool shortView: height < 245
    readonly property bool activeHere: controller.viewer && (detached ? controller.detached : controller.inlineView)
    readonly property bool showDetails: detached || height >= 220
    objectName: detached ? "detachedRemote" : "inlineRemote"
    color: "#080e18"
    clip: true
    onActiveHereChanged: if (!activeHere) { canvas.release(); quality.close() }
    function filePicker() {
        const peerId = controller.targetId
        controller.conversation()
        if (host.stillSelected(peerId)) desk.chooseFiles()
    }
    function showChat() {
        controller.release()
        if (controller.split) controller.showChat = false
        else controller.conversation()
    }

    Rectangle {
        id: head
        width: parent.width
        visible: panel.showDetails
        height: visible ? (panel.tiny ? 34 : 42) : 0
        color: "#141f2f"
        RowLayout {
            anchors.fill: parent
            anchors.leftMargin: 11; anchors.rightMargin: 11
            spacing: 8
            Glyph { name: "mac"; size: 17; ink: "#92aeca" }
            Ink {
                Layout.fillWidth: true; Layout.minimumWidth: 14
                text: panel.controller.labelledName
                color: "#eff4ff"
                font.weight: Font.Medium
                font.pixelSize: 13
                elide: Text.ElideMiddle
            }
            Rectangle {
                implicitWidth: mode.implicitWidth + 15
                implicitHeight: 23
                radius: 7
                color: canvas.armed ? "#164336" : "#23374d"
                Ink {
                    id: mode
                    anchors.centerIn: parent
                    text: (!panel.tiny && panel.controller.active ? "P2P · " : "") + panel.controller.status
                    font.pixelSize: 12
                    color: canvas.armed ? "#83edbd" : "#b4d8ff"
                }
            }
            Ink {
                visible: !panel.tiny && !!canvas.stats
                text: canvas.stats; color: "#a6bad4"; font.pixelSize: 12
            }
            HelpButton {
                subject: "远程桌面"
                objectName: "remoteHelp"
                ink: "#b4c7df"; activeInk: "#8eccff"
                explanation: panel.controller.wantsInput
                    ? "首次点击画面只聚焦。按 Esc 或切换到聊天会释放按键和鼠标。拖入文件会在会话里确认发送。"
                    : "仅查看时不会发送键盘和鼠标操作。拖入文件会在会话里确认发送。"
            }
        }
    }
    RemoteCanvas {
        id: canvas
        controller: panel.controller
        anchors.left: parent.left; anchors.right: parent.right
        anchors.top: head.bottom; anchors.bottom: dock.top
        anchors.bottomMargin: 3
        visible: panel.activeHere
    }
    // Reserve space for the floating toolbar so no part of the remote desktop,
    // including the taskbar, is covered or receives a click intended for PaDesk.
    Rectangle {
        id: dock
        objectName: "remoteToolbar"
        anchors.horizontalCenter: parent.horizontalCenter
        anchors.bottom: parent.bottom
        anchors.bottomMargin: panel.shortView ? 3 : 9
        width: Math.min(panel.width - 8, controls.implicitWidth + 12)
        height: panel.shortView ? 40 : 46
        radius: 14
        color: "#192535"
        border.color: "#32455e"
        RowLayout {
            id: controls
            anchors.centerIn: parent
            spacing: panel.tiny ? 2 : 4
            component Tool: ActionButton {
                extent: panel.tiny ? 35 : 37
                horizontalPadding: text ? 9 : 0
                iconSize: 17
                font.pixelSize: 12
                tone: kind === "destructive" ? "white" : hovered || down ? Theme.fg : "#e6effd"
            }
            Tool {
                objectName: "remoteFocus"
                visible: panel.controller.wantsInput
                enabled: canvas.ready
                glyph: "cursor"
                text: panel.tiny ? "" : canvas.armed ? "释放  Esc" : "取得焦点"
                hint: canvas.armed ? "释放键盘和鼠标  Esc" : "取得键盘和鼠标焦点"
                focusPolicy: Qt.TabFocus
                onClicked: {
                    if (canvas.armed) panel.controller.release()
                    else panel.controller.acquire(canvas)
                }
            }
            Tool {
                objectName: "remoteChat"
                glyph: "chats"
                text: panel.wide ? (panel.controller.split ? "收起会话" : "会话") : ""
                hint: panel.controller.split ? "收起会话" : "打开该设备会话"
                onClicked: panel.showChat()
            }
            Tool {
                objectName: "remoteFile"
                glyph: "folder"
                text: panel.wide ? "传文件" : ""
                hint: "发送文件到设备会话"
                enabled: !!panel.controller.target.id
                onClicked: panel.filePicker()
            }
            Tool {
                objectName: "remoteQuality"
                glyph: "settings"; hint: "远程画质"
                visible: panel.controller.active
                onClicked: { panel.controller.release(); quality.open() }
            }
            Tool {
                objectName: panel.detached ? "dockRemote" : "popRemote"
                glyph: panel.detached ? "panel" : "out"
                hint: panel.detached ? "收回主窗口" : "弹出独立窗口"
                onClicked: panel.detached ? panel.controller.dock() : panel.controller.popOut()
            }
            Tool {
                objectName: "remoteFullScreen"
                glyph: panel.controller.fullScreen ? "collapse" : "expand"
                hint: panel.controller.fullScreen ? "退出全屏" : "全屏显示"
                onClicked: panel.controller.fullScreen ? panel.controller.exitFullScreen() : panel.controller.popOut(true)
            }
            Tool {
                objectName: "stopRemote"
                text: panel.tiny ? "" : "结束"
                glyph: "x"
                hint: "结束整个远程会话"
                kind: "destructive"
                onClicked: panel.controller.stop()
            }
        }
    }
    QualitySheet { id: quality; controller: panel.controller }
    ConversationDrop {
        objectName: "remoteFileDropArea"
        anchors.fill: parent
        host: panel.host
        device: panel.controller.target
        session: panel.controller
    }
}
