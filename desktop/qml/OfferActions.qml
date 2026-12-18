import QtQuick
import QtQuick.Layouts
import "theme"

// A click is scoped to this attachment. These controls never update a
// contact preference and are never shown on a paused or cancelled task.
RowLayout {
    id: actions
    required property var task
    property var message: ({})
    readonly property string stage: message.offerStage || ""
    readonly property bool incoming: !!message.id && !message.mine && !message.localPath && !task.id && message.state !== "deleted"
        && !!stage && (stage === "cloud" || (message.canAccept && ["waiting","accepted","cloud_requested","uploading"].includes(stage)))
    readonly property bool outgoing: !!task.offer && task.direction === "upload" && task.state === "waiting"
    readonly property bool canSend: outgoing && !!task.canCloud
    readonly property bool canDecline: incoming && stage === "waiting" && message.canAccept
    visible: incoming || canSend
    spacing: 5
    ActionButton {
        visible: actions.canDecline
        objectName: "decline_" + (actions.message.id || "")
        extent: 32
        text: "拒绝"
        horizontalPadding: 9
        onClicked: desk.declineAttachment(actions.message.id)
    }
    ActionButton {
        visible: actions.incoming
        objectName: "accept_" + (actions.message.id || "")
        extent: 32; kind: "accent"
        text: "接收"
        horizontalPadding: 11
        hint: actions.stage === "cloud" ? "从云端下载并校验文件"
            : "仅同意接收此文件。直连时双方会看到彼此的网络地址。"
        onClicked: desk.download(actions.message.id)
    }
    ActionButton {
        visible: actions.canSend
        objectName: "sendNow_" + (actions.task.id || "")
        extent: 32; kind: "soft"
        text: "立即发送"
        hint: "立即上传至私人云盘，对方点击接收后才下载。"
        onClicked: desk.sendImmediately(actions.task.id)
    }
}
