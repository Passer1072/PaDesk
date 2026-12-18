import QtQuick
import "theme"

Rectangle {
    id: meter
    property double progress: 0
    property color ink: Theme.accent
    implicitHeight: 5
    radius: height / 2
    color: Theme.hint
    Accessible.role: Accessible.ProgressBar
    Accessible.name: Math.round(Theme.percent(progress) * 100) + "%"
    Rectangle {
        height: meter.height
        width: Math.max(0, Theme.percent(meter.progress) * meter.width)
        radius: height / 2
        color: meter.ink
    }
}
