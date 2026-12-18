import QtQuick
import QtQuick.Controls.Basic
import "theme"

TextField {
    id: input
    property string glyph: ""
    property string label: ""
    property bool invalid: false
    property bool secret: false
    property bool clearable: false
    implicitHeight: 42
    font.pixelSize: 14
    padding: 10
    leftPadding: glyph ? 40 : 12
    rightPadding: showAction.visible ? 42 : 12
    selectByMouse: true
    echoMode: secret && !showAction.checked ? TextInput.Password : TextInput.Normal
    inputMethodHints: secret ? Qt.ImhSensitiveData | Qt.ImhNoPredictiveText : Qt.ImhNone
    selectionColor: Theme.accent
    selectedTextColor: Theme.accentInk
    color: Theme.fg
    placeholderTextColor: Theme.muted
    Accessible.name: label || placeholderText
    background: Rectangle {
        radius: Math.min(10, Theme.radius)
        border.width: input.activeFocus || input.invalid ? 1.5 : 1
        border.color: input.invalid ? Theme.bad : input.activeFocus ? Theme.accent : Theme.line
        color: Theme.panel
    }
    Glyph {
        visible: !!input.glyph
        anchors.verticalCenter: parent.verticalCenter
        x: 12
        size: 17
        name: input.glyph
        ink: input.activeFocus ? Theme.accent : Theme.muted
    }
    ActionButton {
        id: showAction
        visible: input.secret || (input.clearable && input.text.length > 0)
        checkable: input.secret
        extent: Math.min(36, input.height)
        anchors.verticalCenter: parent.verticalCenter
        anchors.right: parent.right
        anchors.rightMargin: 3
        glyph: input.secret ? (checked ? "hide" : "eye") : "x"
        hint: input.secret ? (checked ? "隐藏密码" : "显示密码") : "清空"
        onClicked: {
            if (!input.secret) input.clear()
            input.forceActiveFocus()
        }
    }
    function conceal() { showAction.checked = false }
}
