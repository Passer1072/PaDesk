import QtQuick
import QtQuick.Shapes
import "theme"

Item {
    id: mark
    property color ink: Theme.accent
    property real size: 30
    implicitWidth: size
    implicitHeight: size
    Accessible.ignored: true

    Shape {
        width: 40
        height: 40
        anchors.centerIn: parent
        scale: Math.min(mark.width, mark.height) / 40
        ShapePath {
            strokeWidth: -1
            fillColor: mark.ink
            PathSvg { path: "M4 12A8 8 0 0 1 12 4h17L18 15H15v10L4 36Z" }
        }
        ShapePath {
            strokeWidth: -1
            fillColor: Qt.alpha(mark.ink, 0.65)
            PathSvg { path: "M36 28a8 8 0 0 1-8 8H11l11-11h3V15L36 4Z" }
        }
    }
}
