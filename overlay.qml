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
// so a slider moves the head. The *camera* is a separate story: mouse-look
// turns it while the scene owns the pointer (SceneLookInput in C++), and the
// "Reset View" button restores both.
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
        property bool animate: false
        function resetView() {}
    }
    QtObject {
        id: inertFps
        property int appFps: 0
        property int overlayFps: 0
    }
    QtObject {
        id: inertLoop
        property bool fastTick: false
        property bool slowUi: false
    }
    QtObject {
        id: inertHeavy
        property bool enabled: false
    }
    QtObject {
        id: inertModes
        property bool sceneMouse: false
        property int scenePicks: 0
        property int shots: 0
        property int liveParticles: 0
        property int cameraPitch: 0
        function toggleSceneMouse() {}
    }
    readonly property var scene:
        typeof sceneControls === "object" && sceneControls !== null ? sceneControls : inertScene

    // The measurement side (FpsCounters in C++): render-loop frames and actual
    // overlay frames per measured second, independent of the pose bridge.
    readonly property var fps:
        typeof fpsControls === "object" && fpsControls !== null ? fpsControls : inertFps

    // The loop-rate toggles (LoopControls in C++): render-loop tick and the
    // overlay pump interval, whose effects the FPS counters show.
    readonly property var loop:
        typeof loopControls === "object" && loopControls !== null ? loopControls : inertLoop
    // The stress scene (HeavyScene in C++): built once, then shown or hidden.
    readonly property var heavy:
        typeof heavyScene === "object" && heavyScene !== null ? heavyScene : inertHeavy

    // Input ownership (InputModeControls in C++): who gets the mouse. Clicking
    // this button hands the mouse to the scene, and from then on the overlay
    // takes no clicks at all - the only way back is the scene-side F2.
    readonly property var modes:
        typeof inputModes === "object" && inputModes !== null ? inputModes : inertModes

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
                text: root.heavy.enabled ? "Light Scene" : "Heavy Scene"
                objectName: "heavyButton"
                checkable: true
                checked: root.heavy.enabled
                onToggled: root.heavy.enabled = checked
                font.pixelSize: 14 * root.uiScale
            }

            Button {
                text: root.scene.animate ? "Stop Spin" : "Spin Head"
                objectName: "animateButton"
                checkable: true
                checked: root.scene.animate
                onToggled: root.scene.animate = checked
                font.pixelSize: 14 * root.uiScale
            }

            Button {
                text: "Reset View"
                objectName: "resetButton"
                highlighted: true
                font.pixelSize: 14 * root.uiScale
                onClicked: root.scene.resetView()
            }

            Label {
                // Real counters from C++: render-loop frames and actual overlay
                // frames (render + readback + upload) per second. The overlay
                // number is the one the dirty flag gates, so it drops to ~0
                // when the UI is idle.
                text: "App " + root.fps.appFps + "  UI " + root.fps.overlayFps
                color: "#8f8"
                font.pixelSize: 14 * root.uiScale
                Layout.alignment: Qt.AlignVCenter
            }

            // Turns with the head spin: a scene-graph animation, so while it runs
            // the overlay (readback and upload included) produces a new frame
            // every frame. The C++ side knows nothing about it.
            Rectangle {
                objectName: "spinIndicator"
                Layout.preferredWidth: 18 * root.uiScale
                Layout.preferredHeight: 18 * root.uiScale
                Layout.alignment: Qt.AlignVCenter
                visible: root.scene.animate
                radius: 9 * root.uiScale
                color: "transparent"
                border.color: "#e0b040"
                border.width: 2 * root.uiScale

                Rectangle {
                    anchors.top: parent.top
                    anchors.topMargin: 2 * root.uiScale
                    anchors.horizontalCenter: parent.horizontalCenter
                    width: 4 * root.uiScale
                    height: 4 * root.uiScale
                    radius: 2 * root.uiScale
                    color: "#e04040"
                }

                RotationAnimation on rotation {
                    from: 0
                    to: 360
                    duration: 800
                    loops: Animation.Infinite
                    running: root.scene.animate
                }
            }

            Button {
                // 8 ms tick instead of 16: the 60 was only ever the timer. With
                // the fast rate the ceiling becomes the GPU/readback path.
                text: root.loop.fastTick ? "Tick 60" : "Tick 120"
                objectName: "fastTickButton"
                checkable: true
                checked: root.loop.fastTick
                onToggled: root.loop.fastTick = checked
                font.pixelSize: 14 * root.uiScale
            }

            Button {
                // The overlay pump on its own ~30 fps timer: the UI keeps
                // animating, but its render+readback cost comes off the scene's
                // frames. Watch the two counters separate.
                text: root.loop.slowUi ? "UI full" : "UI 30"
                objectName: "slowUiButton"
                checkable: true
                checked: root.loop.slowUi
                onToggled: root.loop.slowUi = checked
                font.pixelSize: 14 * root.uiScale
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
        // One row per control; the input-ownership checkbox is the fifth one.
        height: 156 * root.uiScale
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

            CheckBox {
                id: sceneMouseCheck
                objectName: "sceneMouseCheck"
                text: "Scene owns mouse"
                checked: root.modes.sceneMouse
                font.pixelSize: 12 * root.uiScale
                // Ticking this takes the overlay's mouse input away, so the box
                // can never untick itself: F2 is the scene-side way back, and the
                // disabled look says so before the user tries.
                enabled: !root.modes.sceneMouse
                onToggled: root.modes.toggleSceneMouse()
                contentItem: Text {
                    text: sceneMouseCheck.text
                    color: sceneMouseCheck.enabled ? "white" : "#888"
                    font: sceneMouseCheck.font
                    verticalAlignment: Text.AlignVCenter
                    leftPadding: sceneMouseCheck.indicator.width + sceneMouseCheck.spacing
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
        width: 196 * root.uiScale
        // Six lines: who owns the pointer, what that means right now, its
        // counters, the view angle, the shortcut legend, OS tag.
        height: 142 * root.uiScale
        color: Qt.rgba(0, 0, 0, 0.6)
        radius: 8 * root.uiScale

        ColumnLayout {
            anchors.centerIn: parent
            spacing: 4 * root.uiScale
            Text {
                objectName: "modeLine"
                // The ownership state is shown rather than inferred: which device
                // the overlay listens to is exactly what the mode switch says.
                text: root.modes.sceneMouse ? "Mouse: scene" : "Mouse: overlay"
                color: "#ccc"
                font.pixelSize: 12 * root.uiScale
                font.bold: true
            }
            Text {
                objectName: "behaviourLine"
                // What the pointer does in this mode, so the user never has to
                // guess whether a click picks or fires.
                text: root.modes.sceneMouse ? "move = look, click = fire" : "drag = panels, click head = wireframe"
                color: "#ccc"
                font.pixelSize: 11 * root.uiScale
            }
            Text {
                objectName: "counterLine"
                // Counted, not watched: the demo's proof that the mode is doing
                // something runs through these numbers (InputModeControls in C++).
                text: root.modes.sceneMouse
                      ? root.modes.shots + " shots, " + root.modes.liveParticles + " marks in the air"
                      : root.modes.scenePicks + " picks"
                color: "#aaa"
                font.pixelSize: 11 * root.uiScale
            }
            Text {
                objectName: "pitchLine"
                // Mouse-look turns the camera, which no counter otherwise shows.
                text: "View pitch " + root.modes.cameraPitch + "\u00b0"
                color: "#aaa"
                font.pixelSize: 11 * root.uiScale
            }
            Text {
                objectName: "shortcutLine"
                // The keys the demo listens for, always on show: the checkbox can
                // only hand the mouse away, and in that mode no click reaches QML,
                // so getting it back is a scene-side key.
                text: "F2 switches the mouse"
                color: "#888"
                font.pixelSize: 11 * root.uiScale
            }
            Text {
                objectName: "resetLine"
                // The corner button is still there, but the middle button is
                // the reset gesture while the pointer is hidden over the scene.
                text: "Middle click resets the view"
                color: "#888"
                font.pixelSize: 11 * root.uiScale
            }
            Text {
                text: "Qt " + Qt.platform.os
                color: "#888"
                font.pixelSize: 11 * root.uiScale
            }
        }
    }
}
