import QtQuick
import "theme"

Rectangle {
    id: tile
    required property var file
    property bool preview: false
    readonly property string symbol: Theme.fileIcon(file)
    readonly property string url: String(file.thumbnailUrl || "")
    readonly property bool canPreview: Theme.isThumbnail(url)
    readonly property bool loaded: bitmap.status === Image.Ready
    readonly property color tone: symbol === "image" ? (Theme.dark ? "#6edbc0" : "#067360")
        : symbol === "film" || symbol === "sound" ? (Theme.dark ? "#c3afff" : "#6743b8")
        : symbol === "box" || (symbol === "folder" && Theme.album) ? (Theme.dark ? "#ffc17b" : "#9a4f20")
        : Theme.accent
    color: loaded ? Theme.chip : Qt.alpha(tone, Theme.dark ? 0.115 : 0.085)
    implicitWidth: 42
    implicitHeight: 42
    radius: Math.min(12, Math.min(height, width) * 0.25)
    clip: true
    Image {
        id: bitmap
        visible: tile.loaded
        anchors.fill: parent
        asynchronous: true
        cache: false
        fillMode: tile.preview ? Image.PreserveAspectFit : Image.PreserveAspectCrop
        sourceSize: Qt.size(tile.preview ? 720 : 108, tile.preview ? 540 : 108)
        source: tile.canPreview ? tile.url : ""
    }
    Glyph {
        visible: !tile.loaded
        anchors.centerIn: parent
        name: tile.symbol
        ink: tile.tone
        size: Math.min(44, Math.min(tile.width, tile.height) * 0.55)
    }
}
