import QtQuick
import "theme"

Row {
    id: controls
    required property var host
    required property var task
    spacing: 2
    readonly property bool active: !!task.id && (Theme.running(task.state) || ["waiting","direct","cloudWait"].includes(task.state))
    readonly property bool canResume: !!task.id && (task.state === "paused" || task.state === "failed")
    ActionButton {
        visible: controls.active || controls.canResume
        objectName: "toggleTransfer_" + (controls.task.id || "")
        kind: "soft"; extent: 34; roundness: 17; iconSize: 16
        glyph: controls.active ? "pause" : controls.task.state === "failed" ? "refresh" : "play"
        hint: controls.active ? "暂停传输" : controls.task.state === "failed" ? "重试传输" : "继续传输"
        onClicked: {
            if (controls.active) desk.pauseTransfer(controls.task.id)
            else desk.resumeTransfer(controls.task.id)
        }
    }
    ActionButton {
        visible: controls.active || controls.canResume
        objectName: "cancelTransfer_" + (controls.task.id || "")
        glyph: "x"; hint: "取消传输"; extent: 34
        onClicked: {
            const t = controls.task
            controls.host.confirm("取消传输？", t.fileName + "\n未完成的传输将被终止。", "取消传输",
                                  () => desk.cancelTransfer(t.id), true)
        }
    }
}
