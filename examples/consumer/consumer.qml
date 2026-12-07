import QtQuick

// The consumer's own QML (the package ships no QML): binds through the
// "bridge" context object registered by addContextObject().
Rectangle {
    id: root
    width: 1024
    height: 768
    color: "transparent"

    Text {
        anchors.centerIn: parent
        text: bridge.label
        color: "yellow"
        font.pixelSize: 28
    }
}
