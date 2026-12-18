import QtQuick
import "theme"

Text {
    // Untrusted peer strings must never be interpreted as rich text or image URLs.
    textFormat: Text.PlainText
    font.pixelSize: 14
    color: Theme.fg
    elide: Text.ElideRight
    verticalAlignment: Text.AlignVCenter
}
