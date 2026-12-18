import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Layouts
import "theme"

Sheet {
    id: styleSheet
    objectName: "appearanceSheet"
    title: "外观与布局"
    helpText: "布局和配色可分别选择，偏好仅保存在本机。窗口较小时会自动限制缩放比例。"
    preferredWidth: 456

    Ink { text: "布局"; font.weight: Font.DemiBold; font.pixelSize: 13 }
    Grid {
        width: parent.width
        columns: 2
        spacing: 8
        Repeater {
            model: 4
            delegate: AbstractButton {
                id: sample
                required property int index
                objectName: "layout_" + index
                width: (parent.width - 8) / 2
                height: 104
                hoverEnabled: true
                readonly property bool selected: Theme.layoutIndex === index
                Accessible.name: Theme.names[index] + "布局"
                Accessible.description: Theme.descriptions[index]
                onClicked: Theme.preferences.layoutIndex = index
                background: Rectangle {
                    radius: 10
                    color: sample.hovered || sample.selected ? Theme.chip : Theme.paper
                    border.color: sample.selected || sample.visualFocus ? Theme.accent : Theme.line
                    border.width: sample.selected || sample.visualFocus ? 2 : 1
                }
                contentItem: Item {
                    Rectangle {
                        width: 88
                        height: 52
                        color: Theme.bg
                        border.color: Theme.line
                        anchors.horizontalCenter: parent.horizontalCenter
                        radius: 5
                        y: 9
                        Rectangle {
                            x: 4; y: sample.index === 3 ? 39 : 4
                            width: [11, 22, 80, 80][sample.index]
                            height: sample.index < 2 ? 44 : 9
                            radius: 3
                            color: Theme.accent
                        }
                        Grid {
                            visible: sample.index === 2
                            x: 4; y: 16
                            columns: 2; spacing: 3
                            Repeater {
                                model: 4
                                Rectangle { width: 18; height: 14; radius: 3; color: Theme.selected }
                            }
                        }
                        Column {
                            x: [18, 29, 46, 6][sample.index]
                            y: sample.index === 2 ? 17 : 6
                            width: [46, 35, 36, 76][sample.index]
                            spacing: 4
                            Repeater {
                                model: 3
                                Rectangle {
                                    required property int index
                                    x: index % 2 ? 0.3 * parent.width : 0
                                    width: 0.7 * parent.width
                                    height: 7
                                    radius: 3
                                    color: index % 2 ? Theme.accent : Theme.hint
                                }
                            }
                        }
                        Rectangle { visible: sample.index < 2; x: 67; y: 4; width: 17; height: 44; radius: 3; color: Theme.hint }
                    }
                    Ink {
                        text: Theme.names[sample.index]
                        y: 62
                        anchors.horizontalCenter: parent.horizontalCenter
                        font.pixelSize: 13
                        font.weight: Font.DemiBold
                        color: sample.selected ? Theme.accent : Theme.fg
                    }
                    Ink {
                        text: Theme.descriptions[sample.index]
                        y: 81
                        anchors.horizontalCenter: parent.horizontalCenter
                        font.pixelSize: 11
                        color: Theme.muted
                    }
                    Glyph {
                        anchors.right: parent.right
                        anchors.top: parent.top
                        anchors.margins: 6
                        visible: sample.selected && parent.width > 130
                        name: "check"; ink: Theme.accent; size: 15
                    }
                }
                HoverHandler { cursorShape: Qt.PointingHandCursor }
            }
        }
    }
    Ink { text: "配色"; font.weight: Font.DemiBold; font.pixelSize: 13 }
    Row {
        width: parent.width
        spacing: 6
        Repeater {
            model: 4
            delegate: AbstractButton {
                id: swatch
                required property int index
                objectName: "palette_" + index
                width: (parent.width - 18) / 4
                height: 64
                hoverEnabled: true
                readonly property bool selected: Theme.paletteIndex === index
                Accessible.name: Theme.names[index] + "配色"
                onClicked: Theme.preferences.paletteIndex = index
                background: Rectangle {
                    color: swatch.hovered ? Theme.chip : Theme.paper
                    radius: 9
                    border.width: swatch.selected || swatch.visualFocus ? 2 : 1
                    border.color: swatch.selected || swatch.visualFocus ? Theme.accent : Theme.line
                }
                contentItem: Column {
                    topPadding: 11
                    spacing: 5
                    Row {
                        spacing: -2
                        anchors.horizontalCenter: parent.horizontalCenter
                        Repeater {
                            model: Theme.swatches[swatch.index]
                            Rectangle {
                                required property string modelData
                                width: 16; height: 18; rotation: 10; radius: 3
                                color: modelData
                                border.color: "#151a2a38"
                            }
                        }
                    }
                    Ink { anchors.horizontalCenter: parent.horizontalCenter; text: Theme.names[swatch.index]; font.pixelSize: 13 }
                }
                HoverHandler { cursorShape: Qt.PointingHandCursor }
            }
        }
    }
    Divider { width: parent.width }
    RowLayout {
        width: parent.width
        spacing: 5
        Ink { text: "界面缩放"; font.weight: Font.DemiBold; Layout.fillWidth: true; font.pixelSize: 13 }
        ActionButton {
            glyph: "min"; hint: "缩小  Ctrl+−"; kind: "soft"; enabled: Theme.zoom > 90
            onClicked: styleSheet.windowHost.changeZoom(-10)
        }
        ActionButton {
            text: Theme.zoom + "%"; hint: "恢复默认  Ctrl+0"
            Layout.preferredWidth: 66
            horizontalPadding: 5
            onClicked: Theme.preferences.zoomPercent = 100
        }
        ActionButton {
            glyph: "add"; hint: "放大  Ctrl++"; kind: "soft"; enabled: Theme.zoom < 150
            onClicked: styleSheet.windowHost.changeZoom(10)
        }
    }
    Ink {
        visible: styleSheet.zoom + 0.001 < Theme.zoom / 100
        text: "当前窗口较小，已临时减小缩放比例。"
        font.pixelSize: 12; color: Theme.muted; width: parent.width; wrapMode: Text.Wrap
    }
}
