import QtQuick
import QtQuick.Controls.Basic

ApplicationWindow {
    id: root
    visible: true
    width: 540
    height: 441
    property real zoomFactor: 1
    property int denials: 0
    property int grants: 0
    property bool asksControl: true
    property string keyId: "QA-56AB-6990-BECD-4503-A645-D725-025D-E177"
    function showRequest() { request.present() }
    RemoteConsent {
        id: request
        controller: QtObject {
            readonly property bool incoming: true
            readonly property string labelledName: "QA · 家中主机-Study-2026-日常视频会议-Office-1042"
            readonly property var host: ({app: root})
            readonly property QtObject bridge: QtObject {
                readonly property bool canHost: true
                readonly property string peerId: "test-only"
                readonly property string fingerprint: root.keyId
                readonly property bool control: root.asksControl
                readonly property int secondsLeft: 30
                function respond(accept, control) {
                    if (accept || control) root.grants++
                    else root.denials++
                }
            }
        }
    }
}
