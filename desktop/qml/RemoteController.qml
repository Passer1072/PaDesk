import QtQuick
import QtQuick.Window
import QtQuick.Controls.Basic
import "theme"

// One connection for the entire workspace. A second window only changes where
// the picture is rendered. It never creates or reauthorizes a session.
Item {
    id: session
    objectName: "remoteController"
    required property var host
    readonly property var gui: Qt.application
    readonly property var bridge: desk.remote || null
    readonly property string phase: bridge?.state || "idle"
    readonly property bool idle: phase === "idle"
    readonly property bool viewer: !idle && bridge?.role === "viewer"
    readonly property bool hosting: !idle && bridge?.role === "host"
    readonly property bool incoming: hosting && phase === "incoming"
    readonly property bool active: phase === "active"
    readonly property string targetId: bridge?.peerId || ""
    readonly property var target: desk.devices.find(d => d.id === targetId) || ({})
    readonly property string name: bridge?.peerName || target.name || ""
    readonly property string labelledName: {
        const tag = Theme.peerTag(target, desk.devices)
        return name + (tag ? " · " + tag : "")
    }
    readonly property bool samePeer: !!targetId && host.activePeer && host.peerId === targetId
    readonly property bool canStart: idle && eligible(host.current)
    readonly property bool inlineView: viewer && samePeer && !detached && !chatOnly
    readonly property bool showBanner: hosting && !incoming || viewer && !inlineView
    readonly property bool split: inlineView && host.width >= 894 && host.height >= 400 && showChat
    readonly property bool wantsInput: viewer && active && !!bridge?.control
    readonly property string status: {
        if (phase === "requesting") return "等待对方确认"
        if (phase === "connecting") return bridge?.homeRelay ? "正在连接 PaCore" : "正在直连"
        if (phase === "paused") return "会话已暂停"
        if (phase === "incoming") return "请求共享"
        if (!active) return ""
        if (hosting) return (bridge.homeRelay ? "PaCore 交互" : "P2P 直连") + (bridge.control ? " · 可操作" : " · 仅查看")
        return !bridge.control ? "仅查看" : captured ? "正在控制" : "输入已释放"
    }
    readonly property bool captured: holder !== null
    property var holder: null
    property bool showChat: true
    property bool chatOnly: false
    property bool detached: false
    property bool returnOnEscape: false
    readonly property bool videoActive: !!bridge?.videoActive
    onVideoActiveChanged: {
        desiredWidth = videoActive ? 1920 : 1280
        desiredRate = videoActive ? 60 : 12
        desiredQuality = videoActive ? 68 : 62
        release()
    }
    property int desiredWidth: 1280
    property int desiredRate: 12
    property int desiredQuality: 62
    readonly property bool fullScreen: floating.visibility === Window.FullScreen

    function eligible(device) {
        if (!bridge?.available || !desk.authenticated || !desk.online || !device?.id) return false
        return device.id !== desk.deviceId && device.mine === true && device.online === true
            && !device.pending && !!device.capabilities?.includes("remote-host-v1")
    }
    function ask() {
        if (!canStart) return
        outgoing.peerId = host.peerId
        outgoing.fingerprint = host.current.fingerprint || ""
        outgoing.open()
    }
    function begin(control) {
        const d = host.current
        const valid = canStart && outgoing.peerId === d.id && outgoing.fingerprint === (d.fingerprint || "")
        outgoing.close()
        if (!valid) {
            host.alert("设备状态已变化，请重新选择。")
            return
        }
        chatOnly = false
        showChat = true
        bridge.request(d.id, control)
    }
    function acquire(surface) {
        if (!wantsInput || !surface.canCapture || !surface.visible) return
        if (holder && holder !== surface) release()
        surface.forceActiveFocus(Qt.MouseFocusReason)
        if (!surface.activeFocus || !surface.canCapture) return
        if (holder === surface) return
        holder = surface
        bridge.focus(true)
    }
    function release(surface = null) {
        if (!holder || (surface && holder !== surface)) return
        const old = holder
        holder = null
        if (bridge) bridge.focus(false)
        old.resetButtons()
    }
    function stop() {
        release()
        if (!idle) bridge.stop()
    }
    function conversation() {
        release()
        if (!target.id) return
        if (!samePeer) host.switchTo(targetId)
        if (viewer && !detached) {
            showChat = true
            chatOnly = host.width < 894 || host.height < 400
        }
        if (host.app.visibility === Window.Minimized) host.app.showNormal()
        host.app.raise()
        host.app.requestActivate()
    }
    function bringBack() {
        release()
        if (detached) {
            if (floating.visibility === Window.Minimized) floating.showNormal()
            floating.raise()
            floating.requestActivate()
        } else {
            if (target.id && !samePeer) host.switchTo(targetId)
            chatOnly = false
        }
    }
    function popOut(full = false) {
        if (!viewer) return
        release()
        returnOnEscape = full && !detached
        detached = true
        if (full) floating.showFullScreen()
        else floating.showNormal()
        floating.raise()
        floating.requestActivate()
    }
    function dock() {
        release()
        if (floating.visibility === Window.FullScreen) floating.showNormal()
        returnOnEscape = false
        detached = false
        chatOnly = false
        if (target.id && !samePeer) host.switchTo(targetId)
        if (host.app.visibility === Window.Minimized) host.app.showNormal()
        host.app.raise()
        host.app.requestActivate()
    }
    function exitFullScreen() {
        release()
        if (returnOnEscape) dock()
        else floating.showNormal()
    }
    function syncConsent() {
        if (incoming) {
            if (!consent.visible) consent.present()
        } else if (consent.visible) consent.close()
    }
    function setProfile(w, fps, quality) {
        if (!viewer || !active) return
        desiredWidth = w; desiredRate = fps; desiredQuality = quality
        bridge.setQuality(w, fps, quality)
    }
    onIncomingChanged: Qt.callLater(syncConsent)
    onWantsInputChanged: if (!wantsInput) release()
    onPhaseChanged: {
        if (!idle && outgoing.visible) outgoing.close()
        if (idle) {
            release()
            detached = false
            chatOnly = false
            showChat = true
            returnOnEscape = false
            desiredWidth = 1280
            desiredRate = 12
            desiredQuality = 62
            if (bridge?.reason) host.alert(bridge.reason)
        }
    }
    Component.onCompleted: syncConsent()
    Component.onDestruction: release()
    Connections {
        target: session.host
        function onPeerIdChanged() {
            session.release()
            if (outgoing.visible) outgoing.close()
        }
    }
    Connections {
        target: session.gui
        function onStateChanged() { if (session.gui.state !== Qt.ApplicationActive) session.release() }
    }

    Sheet {
        id: outgoing
        objectName: "remoteRequest"
        property string peerId: ""
        property string fingerprint: ""
        title: "请求远程桌面"
        subtitle: (session.host.current.name || "") + (session.host.currentTag ? " · " + session.host.currentTag : "")
        helpText: "每次连接都由对方确认。授权仅对本次会话生效，文件仍通过原设备会话传输。"
        preferredWidth: 415
        Column {
            width: parent.width
            spacing: 5
            OptionRow {
                objectName: "requestView"
                text: "仅查看主屏幕"; glyph: "eye"
                width: parent.width; navigate: true
                enabled: session.canStart
                onClicked: session.begin(false)
            }
            OptionRow {
                objectName: "requestControl"
                text: "申请键盘和鼠标操作"; glyph: "cursor"
                width: parent.width; navigate: true
                enabled: session.canStart
                onClicked: session.begin(true)
            }
        }
    }
    RemoteConsent { id: consent; controller: session }
    ApplicationWindow {
        id: floating
        objectName: "remoteWindow"
        transientParent: null
        visible: session.detached && session.viewer
        minimumWidth: 360
        minimumHeight: 254
        width: Math.max(minimumWidth, Math.min(1180, Screen.desktopAvailableWidth - 80))
        height: Math.max(minimumHeight, Math.min(756, Screen.desktopAvailableHeight - 98))
        title: session.labelledName + "  ·  PaDesk 远程桌面"
        color: "#080e18"
        font: session.host.app.font
        readonly property real zoomFactor: Math.min(Theme.zoom / 100, width / 360, height / 254)
        onActiveChanged: if (!active && session.detached) session.release()
        onVisibilityChanged: if (session.detached && visibility === Window.Minimized) session.release()
        onClosing: event => {
            // Closing a remote window ends sharing. Docking is a distinct, visible action.
            if (session.detached && session.viewer) session.stop()
        }
        RemotePanel {
            id: outside
            controller: session
            detached: true
            width: floating.width / floating.zoomFactor
            height: floating.height / floating.zoomFactor
            scale: floating.zoomFactor
            transformOrigin: Item.TopLeft
            visible: session.detached && session.viewer
        }
        Shortcut {
            enabled: floating.active && session.fullScreen && !session.captured
            sequence: "Esc"
            onActivated: session.exitFullScreen()
        }
    }
}
