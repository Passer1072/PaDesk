import QtQuick
import "theme"

Sheet {
    id: menu
    objectName: "messageSheet"
    required property var host
    property string selectedId: ""
    property string recipientId: ""
    readonly property var message: visible && selectedId ? desk.messages.find(m => m.id === selectedId) || ({}) : ({})
    readonly property bool textOnly: message.type === "text"
    readonly property bool available: !!message.id && !message.retracted && message.state !== "deleted"
    readonly property bool complete: !!message.id && !["sending", "uploading", "preparing", "queued", "failed", "canceled"].includes(message.state)
    readonly property string link: textOnly && /^https?:\/\/[^\s@/]+(?:\/[^\s]*)?$/i.test(String(message.text || "").trim()) ? message.text.trim() : ""
    title: textOnly || !message.id ? "消息操作" : "文件操作"
    subtitle: String(message.fileName || message.text || "").slice(0, 84)
    preferredWidth: 402

    function showFor(m) {
        selectedId = m.id
        recipientId = host.peerId
        open()
    }
    function act(callback) {
        const m = message
        close()
        if (m.id && host.stillSelected(recipientId)) callback(m)
    }
    Ink {
        visible: !menu.message.id
        text: "当前消息已不可用。"
        color: Theme.muted
    }
    Column {
        width: parent.width
        spacing: 1
        OptionRow {
            text: "复制文字"
            visible: menu.available && menu.textOnly
            width: parent.width
            glyph: "copy"
            onClicked: menu.act(m => menu.host.copy(m.text))
        }
        OptionRow {
            text: "用浏览器打开链接"
            visible: menu.available && !!menu.link
            width: parent.width
            glyph: "link"
            onClicked: menu.act(m => menu.host.confirm("前往外部网站？", m.text.trim(), "打开",
                                                       () => Qt.openUrlExternally(m.text.trim())))
        }
        OptionRow {
            text: menu.message.offerStage ? "接收并保存到本机" : "下载到本机"
            visible: !menu.textOnly && menu.available && !menu.message.localPath && ["received", "hosted"].includes(menu.message.state)
                     && (!menu.message.offerStage || menu.message.offerStage === "cloud"
                         || (menu.message.canAccept && ["waiting","accepted","cloud_requested","uploading"].includes(menu.message.offerStage)))
            width: parent.width
            glyph: "download"
            onClicked: menu.act(m => desk.download(m.id))
        }
        OptionRow {
            text: "查看大图"
            visible: Theme.localPhoto(menu.message)
            width: parent.width
            glyph: "image"
            onClicked: menu.act(m => menu.host.primaryAttachment(m))
        }
        OptionRow {
            text: "打开本地文件"
            visible: !!menu.message.localPath && !menu.message.retracted
            width: parent.width
            glyph: "out"
            onClicked: menu.act(m => menu.host.confirm("使用系统应用打开文件？",
                m.fileName + "\n请确认来源可信，避免打开可疑程序。", "打开", () => desk.openFile(m.id)))
        }
        OptionRow {
            text: "在文件夹中显示"
            visible: !!menu.message.localPath && !menu.message.retracted
            width: parent.width
            glyph: "folder"
            onClicked: menu.act(m => desk.revealFile(m.id))
        }
        OptionRow {
            visible: menu.available && menu.complete
            objectName: "quoteMessage"
            text: "引用回复"; width: parent.width; glyph: "reply"
            onClicked: menu.act(m => menu.host.quote(m))
        }
        OptionRow {
            visible: menu.available && menu.complete && (menu.textOnly || !!menu.message.localPath)
            objectName: "forwardMessage"
            text: "转发到其他设备"; width: parent.width; glyph: "forward"
            onClicked: menu.act(m => menu.host.forward(m))
        }
        OptionRow {
            visible: menu.textOnly && menu.message.state === "failed"
            text: "重新发送"; width: parent.width; glyph: "refresh"
            onClicked: menu.act(m => desk.retryMessage(m.id))
        }
        OptionRow {
            visible: menu.message.mine === true && menu.available && menu.complete
            objectName: "retractMessage"
            text: "撤回消息"; width: parent.width; glyph: "undo"
            onClicked: menu.act(m => menu.host.confirm("撤回消息？",
                "对方之后将无法通过该消息下载附件。已保存或复制的内容无法一并撤回。", "撤回",
                () => desk.retract(m.id), true))
        }
        OptionRow {
            visible: menu.message.mine === true && !menu.textOnly && menu.message.state === "hosted" && !!menu.message.transferId
            objectName: "deleteHosted"
            text: "删除核心存储副本"; width: parent.width; glyph: "cloud"; destructive: true
            onClicked: menu.act(m => menu.host.deleteArchive(m.transferId, m.fileName))
        }
        OptionRow {
            visible: !!menu.message.id && !["uploading", "downloading", "paused", "sending"].includes(menu.message.state)
            objectName: "deleteLocal"
            text: "删除本机记录"; width: parent.width; glyph: "trash"; destructive: true
            onClicked: menu.act(m => menu.host.confirm("删除这条本机记录？",
                "只删除当前设备上的聊天记录，保留核心存储副本和已下载文件。", "删除记录",
                () => desk.deleteLocal(m.id), true))
        }
    }
}
