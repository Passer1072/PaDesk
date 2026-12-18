import QtQuick
import QtQuick.Shapes
import "Icons.js" as Icons
import "theme"

Item {
    id: glyph
    property string name: ""
    property color ink: Theme.muted
    property real size: 20
    implicitHeight: size
    implicitWidth: size
    Accessible.ignored: true

    // The Qt software scene graph can draw Shape geometry over an ancestor's
    // clip while a list scrolls. For this backend only, use a cached SVG image
    // with local clipping. Avoid texture layers at fractional and 2x DPI.
    readonly property bool software: GraphicsInfo.api === GraphicsInfo.Software
    readonly property real weight: name === "more" ? 3.6 : name === "pause" ? 2.8 : 1.8
    Image {
        id: vector
        anchors.fill: parent
        visible: glyph.software && status === Image.Ready
        clip: true
        smooth: true
        opacity: glyph.ink.a
        sourceSize: Qt.size(48, 48)
        source: {
            const d = Icons.paths[glyph.name]
            if (!glyph.software || !d) return ""
            const clr = Qt.rgba(glyph.ink.r, glyph.ink.g, glyph.ink.b, 1)
            const doc = '<svg xmlns="http://www.w3.org/2000/svg" width="24" height="24" viewBox="0 0 24 24">'
                + '<path fill="none" stroke="' + clr + '" stroke-width="' + glyph.weight
                + '" stroke-linecap="round" stroke-linejoin="round" d="' + d + '"/></svg>'
            return "data:image/svg+xml," + encodeURIComponent(doc)
        }
    }

    Shape {
        visible: !vector.visible
        anchors.centerIn: parent
        width: 24
        height: 24
        scale: Math.min(glyph.width, glyph.height) / 24
        // Keep clipping local. Software texture layers crop paths at fractional DPI
        // and can render a completely blank icon at a 2x device pixel ratio.
        clip: GraphicsInfo.api === GraphicsInfo.Software
        ShapePath {
            strokeWidth: glyph.weight
            strokeColor: glyph.ink
            fillColor: "transparent"
            capStyle: ShapePath.RoundCap
            joinStyle: ShapePath.RoundJoin
            PathSvg { path: Icons.paths[glyph.name] || "" }
        }
    }
}
