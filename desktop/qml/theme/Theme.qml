pragma Singleton
import QtQuick
import QtCore

// Layout and palette are independent. Only these presentation preferences persist.
QtObject {
    id: design
    readonly property Settings preferences: Settings {
        category: "Appearance"
        property int paletteIndex: 0
        property int layoutIndex: 0
        property int zoomPercent: 100
        property bool showFiles: true
    }
    readonly property var names: ["夜航", "书房", "画册", "随行"]
    readonly property var descriptions: ["紧凑设备栏", "设备列表", "文件网格", "底部快切"]
    readonly property int paletteIndex: Math.max(0, Math.min(3, preferences.paletteIndex))
    readonly property int layoutIndex: Math.max(0, Math.min(3, preferences.layoutIndex))
    readonly property bool dark: paletteIndex === 0
    readonly property bool rail: layoutIndex === 0
    readonly property bool study: layoutIndex === 1
    readonly property bool album: layoutIndex === 2
    readonly property bool pocket: layoutIndex === 3
    readonly property var swatches: [
        ["#101723", "#49648a", "#8eccff"],
        ["#006b5b", "#80c2ac", "#dfefe7"],
        ["#604aa2", "#ee8e63", "#ffeacf"],
        ["#165bd7", "#9bbcfb", "#f1f4fb"]
    ]

    readonly property color bg:       ["#101723", "#fbfcfa", "#fcf8f2", "#ffffff"][paletteIndex]
    readonly property color panel:    ["#171f2e", "#ffffff", "#fffdfa", "#ffffff"][paletteIndex]
    readonly property color paper:    ["#121a28", "#f2f5f1", "#f7eee2", "#f5f7fc"][paletteIndex]
    readonly property color fg:       ["#eff4ff", "#172722", "#302b3d", "#132238"][paletteIndex]
    readonly property color muted:    ["#a0b4cc", "#546861", "#695f74", "#546781"][paletteIndex]
    readonly property color line:     ["#2c3b4f", "#dfe7e2", "#e8dfd6", "#e2e9f2"][paletteIndex]
    readonly property color accent:   ["#8eccff", "#006b5b", "#604aa2", "#215acc"][paletteIndex]
    readonly property color accentInk: dark ? "#0d1d32" : "#ffffff"
    readonly property color outgoing: ["#1b405e", "#ddf2eb", "#eee8fc", "#165bd7"][paletteIndex]
    readonly property color outgoingInk: paletteIndex === 3 ? "white" : fg
    readonly property color selected: ["#283d54", "#dfefe7", "#f3e7da", "#e4edfe"][paletteIndex]
    readonly property color hint:     ["#2a3a54", "#dfe6e0", "#e7dfd6", "#d5e3ff"][paletteIndex]
    readonly property color chip:     ["#223043", "#eef2ee", "#f0ebe5", "#edf3fa"][paletteIndex]
    readonly property color incoming: ["#222e42", "#edf1ee", "#f3ebe1", "#eef2f7"][paletteIndex]
    readonly property color good: dark ? "#65dba9" : "#08734c"
    readonly property color warning: dark ? "#f5c175" : "#934110"
    readonly property color bad: dark ? "#ff9a9d" : "#ad2538"
    readonly property color unread: "#df283b"
    readonly property color dangerButton: "#b22c3e"
    readonly property int bubble: [9, 13, 17, 21][layoutIndex]
    readonly property int radius: [9, 11, 14, 18][layoutIndex]
    readonly property int zoom: Math.max(90, Math.min(150, preferences.zoomPercent))
    readonly property bool filesVisible: preferences.showFiles
    function toggleFiles() { preferences.showFiles = !preferences.showFiles }

    // The C++ decoder re-encodes approved local bitmap formats to JPEG.
    // Never let an untrusted URL, SVG or remote location reach a preview.
    function isThumbnail(source) {
        return typeof source === "string" && source.startsWith("data:image/jpeg;base64,")
    }

    // Keep display labels independent of routing. Only the immutable full ID is used for delivery.
    function peerTag(device, devices) {
        if (!device?.id || !device.name) return ""
        const name = device.name.trim().toLowerCase()
        const matches = devices.filter(d => d.id !== device.id && d.name.trim().toLowerCase() === name)
        if (!matches.length) return ""
        const id = String(device.id)
        let count = 6
        while (count < id.length && matches.some(d => String(d.id).endsWith(id.slice(-count)))) count += 4
        return "#" + id.slice(-count)
    }
    function peerIdentity(device, tag) {
        const owner = device.owner ? "@" + device.owner : (device.mine ? "我的设备" : "好友")
        const display = !device.mine && device.alias ? device.alias + " · " + owner : owner
        return tag ? display + " · " + tag : display
    }

    // A friend's account is a navigation group, never an implicit send target.
    function destinations(devices, expandedFriend, allDevices = devices) {
        const own = []
        const friends = new Map()
        for (const d of devices) {
            if (!d?.id || d.pending) continue
            if (d.mine) {
                own.push({ kind: "device", device: d })
                continue
            }
            const key = d.ownerId || d.id
            if (!friends.has(key))
                friends.set(key, { kind: "friend", id: key, ownerId: d.ownerId || "",
                                   name: d.alias || d.owner || "好友", owner: d.owner || "",
                                   expanded: key === expandedFriend,
                                   ids: [], devices: [], total: 0, unread: 0, online: false })
            const f = friends.get(key)
            f.ids.push(d.id)
            f.devices.push(d)
        }
        if (!friends.size) return own
        // Searching filters the child rows, never the account's identity or unread total.
        for (const d of allDevices) {
            if (!d?.id || d.pending || d.mine) continue
            const f = friends.get(d.ownerId || d.id)
            if (!f) continue
            if (d.alias) f.name = d.alias
            f.total++
            f.unread += Math.max(0, Number(d.unread) || 0)
            f.online = f.online || d.online
        }
        const all = own.concat([{kind: "separator"}])
        friends.forEach(f => {
            all.push(f)
            if (f.expanded)
                for (const d of f.devices) all.push({kind: "device", device: d, nested: true})
        })
        return all
    }

    function deviceIcon(platform) {
        const p = String(platform || "").toLowerCase()
        if (/iphone|ipad|ios|android|phone/.test(p)) return "phone"
        if (/core|server|nas|linux|ubuntu/.test(p)) return "core"
        if (/laptop|book|notebook/.test(p)) return "pc"
        if (/pwa|web/.test(p)) return "globe"
        return "mac"
    }

    function fileIcon(message) {
        if (message.type === "folder") return "folder"
        const name = String(message.fileName || "").toLowerCase()
        if (/\.(png|jpg|jpeg|bmp|gif|webp|heic|heif|tiff|dng|avif|raw|svg)$/.test(name)) return "image"
        if (/\.(mov|mp4|mkv|m4v|avi|webm|wmv|flv|3gp)$/.test(name)) return "film"
        if (/\.(m4a|aac|mp3|flac|ogg|opus|wav|wma)$/.test(name)) return "sound"
        if (/\.(zip|tar|rar|gz|7z|bz2|xz|zst)$/.test(name)) return "box"
        return "doc"
    }

    function fileKind(message) {
        return ({ folder: "文件夹", image: "图片", film: "视频", sound: "音频", box: "压缩包", doc: "文件" })[fileIcon(message)]
    }

    function incomingOffer(message, task) {
        const stage = message.offerStage || ""
        return !!message.id && !message.mine && !message.localPath && !task.id && message.state !== "deleted"
            && (stage === "cloud" || (message.canAccept && ["waiting", "accepted", "cloud_requested", "uploading"].includes(stage)))
    }

    function canDownload(message, task) {
        const state = task.state || message.state || ""
        return !message.localPath && !message.retracted && (!message.offerStage || (message.mine && state === "hosted"))
            && (state === "received" || state === "hosted" || (task.direction === "download" && state === "canceled"))
    }

    function localPhoto(message) {
        return !!message.localPath && !message.retracted && message.type !== "folder"
            && /\.(png|jpg|jpeg|bmp|gif|webp|heic|avif)$/i.test(message.fileName || "")
    }

    function percent(value) {
        return Math.max(0, Math.min(1, Number(value || 0)))
    }

    function stateText(state) {
        return ({
            queued: "等待中", preparing: "正在准备", sending: "发送中", sent: "已发送",
            received: "已接收", failed: "失败", uploading: "正在归档", hosted: "已归档",
            downloading: "正在下载", paused: "已暂停", saved: "已保存", canceled: "已取消",
            waiting: "等待接收方同意", cloudWait: "等待云端归档", direct: "正在直传", declined: "对方已拒绝",
            delivered: "已送达", read: "已读", withdrawn: "已撤回", deleted: "已删除"
        })[state] || ""
    }

    function running(state) {
        return state === "uploading" || state === "downloading"
    }
    function offerText(task, message) {
        if (task.offer) {
            if (task.state === "waiting" && task.offerKnown && !task.canCloud)
                return task.peerOnline ? "等待接收方同意 · 仅直连" : "等待对方上线 · 仅直连"
            if (task.state === "hosted" && task.delivered) return "已送达 · 已归档"
            if (task.state === "uploading" && task.delivered) return "已送达 · 正在归档"
            if (task.state === "downloading" && task.direct) return "正在直传"
            if (task.state === "delivered") return "已送达 · 未归档"
            if (task.state === "direct" || task.state === "waiting" || task.state === "cloudWait")
                return stateText(task.state)
        }
        if (!task.id && message?.offerStage && !message.localPath && message.state !== "deleted") {
            const stage = message.offerStage
            if (stage === "declined") return message.mine ? "对方已拒绝" : "已拒绝"
            if (stage === "deleted") return "核心副本已删除"
            if (stage === "cancelled") return "已取消"
            if (stage === "cloud") return "已归档"
            if (stage === "received") return "已送达"
            if (stage === "uploading" || stage === "cloud_requested") return "正在归档"
            return message.canAccept ? "待接收" : "等待接收方同意"
        }
        return ""
    }
}
