import QtQuick
import QtQuick.Controls
import QtQuick.Layouts

// The overlay is always resized to the window from C++ (QmlOverlay::resize).
//
// How much the UI itself scales with the window is configuration:
// the "overlayConfig" context property (set in main.cpp) carries
// { uiScaleMode: "none" | "area" | "width" | "height" }.
// The layout below was designed for 1024x768.
//
// The controls write straight into the "sceneControls" context property
// (SceneControls in C++), which owns the head pose and the wireframe flag.
// Their `value`/`checked` are bound to it, and the changed handlers write back,
// so a mouse orbit moves the sliders and a slider moves the scene.
Rectangle {
    id: root
    objectName: "root"
    color: "transparent"

    // Lets the file also run without the C++ bridge (qmlscene overlay.qml).
    QtObject {
        id: inertScene
        property real rotationX: 0
        property real rotationY: 0
        property bool wireframe: false
        function resetView() {}
    }
    readonly property var scene:
        typeof sceneControls === "object" && sceneControls !== null ? sceneControls : inertScene

    readonly property var config:
        (typeof overlayConfig === "object" && overlayConfig !== null) ? overlayConfig : ({})
    readonly property string scaleMode:
        config.uiScaleMode !== undefined ? String(config.uiScaleMode) : "none"
    readonly property real designWidth:
        config.designWidth !== undefined ? Number(config.designWidth) : 1024
    readonly property real designHeight:
        config.designHeight !== undefined ? Number(config.designHeight) : 768

    readonly property real uiScale: {
        switch (scaleMode) {
        case "area":   return Math.max(0.6, Math.sqrt((width * height) / (designWidth * designHeight)))
        case "width":  return Math.max(0.6, width / designWidth)
        case "height": return Math.max(0.6, height / designHeight)
        default:       return 1.0
        }
    }

    Rectangle {
        id: hud
        objectName: "hud"
        anchors {
            top: parent.top
            left: parent.left
            right: parent.right
            margins: 10 * root.uiScale
        }
        height: 48 * root.uiScale
        color: Qt.rgba(0, 0, 0, 0.6)
        radius: 8 * root.uiScale

        RowLayout {
            anchors.fill: parent
            anchors.margins: 8 * root.uiScale
            spacing: 12 * root.uiScale

            Text {
                text: "Ogre3D + QML"
                color: "white"
                font.pixelSize: 16 * root.uiScale
                font.bold: true
                Layout.alignment: Qt.AlignVCenter
            }

            Item { Layout.fillWidth: true }

            Button {
                text: "Reset View"
                objectName: "resetButton"
                highlighted: true
                font.pixelSize: 14 * root.uiScale
                onClicked: root.scene.resetView()
            }

            Label {
                text: "FPS: 60"
                color: "#8f8"
                font.pixelSize: 14 * root.uiScale
                Layout.alignment: Qt.AlignVCenter
            }
        }
    }

    Rectangle {
        id: controls
        objectName: "controls"
        anchors {
            bottom: parent.bottom
            left: parent.left
            margins: 10 * root.uiScale
        }
        width: 260 * root.uiScale
        height: 130 * root.uiScale
        color: Qt.rgba(0, 0, 0, 0.6)
        radius: 8 * root.uiScale

        ColumnLayout {
            anchors.fill: parent
            anchors.margins: 12 * root.uiScale
            spacing: 8 * root.uiScale

            Text {
                text: "Controls"
                color: "white"
                font.pixelSize: 14 * root.uiScale
                font.bold: true
            }

            RowLayout {
                spacing: 8 * root.uiScale

                Text {
                    // Bidirectional: the value is signed and wraps with the scene.
                    text: "Pitch " + Math.round(root.scene.rotationX) + "\u00b0"
                    color: "#aaa"
                    font.pixelSize: 12 * root.uiScale
                    Layout.preferredWidth: 86 * root.uiScale
                }

                Slider {
                    id: rotXSlider
                    objectName: "rotXSlider"
                    from: -180; to: 180
                    value: root.scene.rotationX
                    Layout.fillWidth: true
                    // onMoved only fires for user interaction, which keeps the
                    // two-way binding from looping when C++ changes the angle.
                    onMoved: root.scene.rotationX = value
                }
            }

            RowLayout {
                spacing: 8 * root.uiScale

                Text {
                    text: "Yaw " + Math.round(root.scene.rotationY) + "\u00b0"
                    color: "#aaa"
                    font.pixelSize: 12 * root.uiScale
                    Layout.preferredWidth: 86 * root.uiScale
                }

                Slider {
                    id: rotYSlider
                    objectName: "rotYSlider"
                    from: -180; to: 180
                    value: root.scene.rotationY
                    Layout.fillWidth: true
                    onMoved: root.scene.rotationY = value
                }
            }

            CheckBox {
                id: wireframeCheck
                text: "Wireframe"
                objectName: "wireframeCheck"
                checked: root.scene.wireframe
                font.pixelSize: 12 * root.uiScale
                onToggled: root.scene.wireframe = checked
                // The style's default label colour is its palette's buttonText,
                // which is dark on this light desktop theme and therefore almost
                // invisible on our 60%-black panel. Unlike the Text items above,
                // a CheckBox label cannot just set `color`, so replace the
                // content item and keep the style's own indicator.
                contentItem: Text {
                    text: wireframeCheck.text
                    color: "white"
                    font: wireframeCheck.font
                    verticalAlignment: Text.AlignVCenter
                    leftPadding: wireframeCheck.indicator.width + wireframeCheck.spacing
                }
            }
        }
    }

    Rectangle {
        id: info
        objectName: "info"
        anchors {
            bottom: parent.bottom
            right: parent.right
            margins: 10 * root.uiScale
        }
        width: 160 * root.uiScale
        height: 60 * root.uiScale
        color: Qt.rgba(0, 0, 0, 0.6)
        radius: 8 * root.uiScale

        ColumnLayout {
            anchors.centerIn: parent
            spacing: 4 * root.uiScale
            Text {
                text: "Drag to orbit"
                color: "#ccc"
                font.pixelSize: 12 * root.uiScale
            }
            Text {
                text: "Qt " + Qt.platform.os
                color: "#888"
                font.pixelSize: 11 * root.uiScale
            }
        }
    }
}
