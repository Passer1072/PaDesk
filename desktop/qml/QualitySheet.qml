import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Layouts
import "theme"

Sheet {
    id: quality
    required property var controller
    objectName: "remoteQualitySheet"
    title: "远程画质"
    helpText: "这些是画面上限。实际分辨率和帧率随主机及网络变化，右上角显示实测值。"
    preferredWidth: 426
    property int targetWidth: 1280
    property int targetRate: 12
    property int targetQuality: 62
    readonly property bool video: !!controller.videoActive
    readonly property var profiles: video ? [
        { title: "省流", width: 960, rate: 20, quality: 45 },
        { title: "均衡", width: 1920, rate: 30, quality: 68 },
        { title: "流畅", width: 1920, rate: 60, quality: 68 },
        { title: "2K 60", width: 2560, rate: 60, quality: 70 }
    ] : [
        { title: "省流", width: 800, rate: 8, quality: 45 },
        { title: "均衡", width: 1280, rate: 12, quality: 62 },
        { title: "清晰", width: 1920, rate: 15, quality: 82 },
        { title: "流畅", width: 1280, rate: 24, quality: 62 }
    ]
    onVideoChanged: if (visible) close()
    onAboutToShow: {
        controller.release()
        targetWidth = controller.desiredWidth
        targetRate = controller.desiredRate
        targetQuality = controller.desiredQuality
    }
    RowLayout {
        width: parent.width
        spacing: 5
        Repeater {
            model: quality.profiles
            delegate: ActionButton {
                required property var modelData
                required property int index
                objectName: "qualityProfile_" + index
                Layout.fillWidth: true
                text: modelData.title
                horizontalPadding: 5
                selected: modelData.width === quality.targetWidth && modelData.rate === quality.targetRate
                          && modelData.quality === quality.targetQuality
                onClicked: {
                    quality.targetWidth = modelData.width
                    quality.targetRate = modelData.rate
                    quality.targetQuality = modelData.quality
                }
            }
        }
    }
    component Setting: Column {
        required property string title
        required property string unit
        required property int current
        required property int low
        required property int high
        property int step: 1
        signal edited(int value)
        id: line
        width: parent.width
        RowLayout {
            width: parent.width
            Ink { text: line.title; Layout.fillWidth: true; font.pixelSize: 13 }
            Ink { text: line.current + line.unit; font.pixelSize: 13; color: Theme.accent }
        }
        Slider {
            id: slider
            Accessible.name: line.title
            width: parent.width
            from: line.low; to: line.high; stepSize: line.step
            value: line.current
            snapMode: Slider.SnapAlways
            onMoved: line.edited(Math.round(value))
            background: Rectangle {
                x: slider.leftPadding; y: slider.topPadding + (slider.availableHeight - height) / 2
                width: slider.availableWidth; height: 5; radius: 3
                color: Theme.hint
                Rectangle { width: slider.position * parent.width; height: parent.height; radius: 3; color: Theme.accent }
            }
            handle: Rectangle {
                width: 16; height: 16; radius: 8
                x: slider.leftPadding + slider.visualPosition * (slider.availableWidth - width)
                y: slider.topPadding + (slider.availableHeight - height) / 2
                color: Theme.accent
                border.width: slider.visualFocus ? 2 : 0
                border.color: Theme.fg
            }
        }
    }
    Setting {
        title: "最大宽度"; unit: " px"; low: 640; high: quality.video ? 2560 : 1920; step: 80
        current: quality.targetWidth
        onEdited: value => quality.targetWidth = value
    }
    Setting {
        title: "帧率上限"; unit: " fps"; low: quality.video ? 5 : 3; high: quality.video ? 60 : 24
        current: quality.targetRate
        onEdited: value => quality.targetRate = value
    }
    Setting {
        title: "图像质量"; unit: ""; low: 35; high: 85
        current: quality.targetQuality
        onEdited: value => quality.targetQuality = value
    }
    ActionButton {
        objectName: "applyQuality"
        text: "应用到本次会话"
        kind: "accent"
        width: parent.width
        enabled: quality.controller.viewer && quality.controller.active
        onClicked: {
            quality.controller.setProfile(quality.targetWidth, quality.targetRate, quality.targetQuality)
            quality.close()
        }
    }
}
