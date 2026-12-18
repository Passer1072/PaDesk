import QtQuick
import QtQuick.Window
import QtMultimedia

// The only input surface. No global capture. The first press claims local
// focus, subsequent events are accepted only inside the actually painted image.
Item {
    id: surface
    objectName: "remoteCanvas"
    required property var controller
    readonly property var remote: controller.bridge
    readonly property var ownerWindow: Window.window
    readonly property bool armed: controller.holder === surface
    readonly property bool usingVideo: !!remote?.videoActive && controller.viewer && controller.active
    readonly property real pictureWidth: usingVideo ? output.contentRect.width : image.paintedWidth
    readonly property real pictureHeight: usingVideo ? output.contentRect.height : image.paintedHeight
    readonly property bool ready: visible && controller.active && pictureWidth > 0 && pictureHeight > 0
                                   && (usingVideo ? remote.frameWidth > 0 : image.status === Image.Ready)
    readonly property bool canCapture: ready && controller.wantsInput && !!ownerWindow?.active
        && ownerWindow.visibility !== Window.Minimized && controller.gui.state === Qt.ApplicationActive
    readonly property string stats: {
        if (!ready || !remote) return ""
        const parts = []
        if (remote.frameWidth && remote.frameHeight) parts.push(remote.frameWidth + " × " + remote.frameHeight)
        if (remote.fps > 0) parts.push(remote.fps + " fps")
        if (usingVideo && surface.width >= 560) parts.push("H.264")
        if (usingVideo && surface.width >= 720 && remote.bitrateKbps > 0)
            parts.push((remote.bitrateKbps / 1000).toFixed(1) + " Mbps")
        if (remote.rttMs > 0) parts.push(remote.rttMs + " ms")
        return parts.join("   ·   ")
    }
    property int pressedButtons: 0
    property real wheelRemainder: 0
    property var heldKeys: ({})
    clip: true
    activeFocusOnTab: false
    Accessible.name: controller.labelledName + " 远程画面"
    Accessible.description: armed ? "按 Esc 释放键盘和指针" : "控制前需要显式聚焦画面"

    function release() { if (armed) controller.release(surface) }
    function resetButtons() {
        pressedButtons = 0
        wheelRemainder = 0
        heldKeys = ({})
    }
    function inside(p) {
        return p.x >= 0 && p.y >= 0 && p.x < mouse.width && p.y < mouse.height
    }
    function pointer(action, p, button = 0, steps = 0) {
        if (!armed || !canCapture || !inside(p)) return
        remote.pointer(action, p.x / mouse.width, p.y / mouse.height, button, steps)
    }
    function localShortcut(event) {
        return (event.modifiers & Qt.MetaModifier)
            || (event.modifiers & Qt.AltModifier && [Qt.Key_Tab, Qt.Key_F4].includes(event.key))
            || (event.key === Qt.Key_F9 && (event.modifiers & Qt.ControlModifier)
                && (event.modifiers & Qt.AltModifier) && (event.modifiers & Qt.ShiftModifier))
    }
    onActiveFocusChanged: if (!activeFocus) release()
    onCanCaptureChanged: if (!canCapture) release()
    onVisibleChanged: if (!visible) release()
    onWidthChanged: release()
    onHeightChanged: release()
    Component.onDestruction: release()

    Keys.onShortcutOverride: event => {
        if (surface.armed && surface.canCapture && !surface.localShortcut(event)) event.accepted = true
    }
    Keys.onPressed: event => {
        if (!surface.armed || !surface.canCapture) return
        if (surface.localShortcut(event)) { surface.release(); return }
        event.accepted = true
        if (event.key === Qt.Key_Escape) { surface.release(); return }
        surface.heldKeys[event.key] = true
        surface.remote.key(event.key, true, event.text, event.isAutoRepeat)
    }
    Keys.onReleased: event => {
        if (!surface.armed || !surface.canCapture || !surface.heldKeys[event.key]) return
        event.accepted = true
        if (!event.isAutoRepeat) delete surface.heldKeys[event.key]
        surface.remote.key(event.key, false, event.text, event.isAutoRepeat)
    }

    VideoOutput {
        id: output
        objectName: "remoteVideo"
        anchors.fill: parent
        anchors.margins: 2
        visible: surface.usingVideo
        fillMode: VideoOutput.PreserveAspectFit
        readonly property bool delivering: visible && surface.usingVideo
        function updateBinding() {
            if (surface.remote?.bindVideoSink)
                surface.remote.bindVideoSink(videoSink, delivering)
        }
        Component.onCompleted: updateBinding()
        onDeliveringChanged: updateBinding()
        Component.onDestruction: {
            if (surface.remote?.bindVideoSink)
                surface.remote.bindVideoSink(videoSink, false)
        }
    }
    Image {
        id: image
        visible: !surface.usingVideo
        objectName: "remoteFrame"
        anchors.fill: parent
        anchors.margins: 2
        source: {
            const url = surface.remote?.frameUrl || ""
            return surface.visible && surface.controller.viewer && surface.controller.active
                && url.startsWith("image://padesk-remote/") ? url : ""
        }
        fillMode: Image.PreserveAspectFit
        smooth: true
        cache: false
        asynchronous: false
        horizontalAlignment: Image.AlignHCenter
        verticalAlignment: Image.AlignVCenter
    }
    Column {
        anchors.centerIn: parent
        visible: !surface.ready
        width: Math.max(60, parent.width - 36)
        spacing: 9
        Glyph {
            visible: surface.height > 105
            anchors.horizontalCenter: parent.horizontalCenter
            name: "remote"
            size: 32; ink: "#8eccff"
        }
        Ink {
            width: parent.width
            horizontalAlignment: Text.AlignHCenter
            text: surface.controller.active ? "等待画面" : surface.controller.status
            color: "#eff4ff"; font.pixelSize: 15; font.weight: Font.DemiBold
        }
        Ink {
            visible: !surface.controller.active && surface.remote?.secondsLeft > 0
            width: parent.width
            horizontalAlignment: Text.AlignHCenter
            text: (surface.remote?.secondsLeft || 0) + " 秒"
            color: "#a0b4cc"; font.pixelSize: 12
        }
    }
    MouseArea {
        id: mouse
        objectName: "remoteInput"
        anchors.centerIn: parent
        width: surface.pictureWidth
        height: surface.pictureHeight
        enabled: surface.controller.wantsInput && surface.ready
        hoverEnabled: surface.armed
        acceptedButtons: Qt.LeftButton | Qt.RightButton | Qt.MiddleButton
        preventStealing: true
        cursorShape: surface.armed ? Qt.ArrowCursor : Qt.PointingHandCursor
        onPressed: event => {
            if (!surface.canCapture || !surface.inside(event)) return
            if (!surface.armed) {
                if (event.button === Qt.LeftButton) surface.controller.acquire(surface)
                return
            }
            surface.pressedButtons |= event.button
            surface.pointer("down", event, event.button)
        }
        onDoubleClicked: event => { event.accepted = false }
        onReleased: event => {
            if (!(surface.pressedButtons & event.button)) return
            if (!surface.inside(event)) { surface.release(); return }
            surface.pressedButtons &= ~event.button
            surface.pointer("up", event, event.button)
        }
        onPositionChanged: event => {
            if (surface.pressedButtons && !surface.inside(event)) { surface.release(); return }
            surface.pointer("move", event)
        }
        onCanceled: surface.release()
        onWheel: event => {
            if (!surface.armed || !surface.canCapture || !surface.inside(event)) return
            event.accepted = true
            surface.wheelRemainder += event.angleDelta.y ? event.angleDelta.y / 120 : event.pixelDelta.y / 60
            const whole = Math.trunc(surface.wheelRemainder)
            if (!whole) return
            surface.wheelRemainder -= whole
            surface.pointer("wheel", event, 0, Math.max(-12, Math.min(12, whole)))
        }
    }
    Rectangle {
        anchors.centerIn: parent
        visible: surface.armed
        width: surface.pictureWidth + 4
        height: surface.pictureHeight + 4
        color: "transparent"
        border.color: "#8eccff"
        border.width: 2
    }
}
