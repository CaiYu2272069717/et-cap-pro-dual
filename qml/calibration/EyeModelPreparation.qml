import QtQuick

Item {
    id: root
    implicitWidth: 640
    implicitHeight: 360

    readonly property real designWidth: 1280
    readonly property real designHeight: 720
    readonly property real presentationScale: Math.min(
        width / designWidth, height / designHeight)

    Item {
        id: stage
        x: (root.width - width * scale) * 0.5
        y: (root.height - height * scale) * 0.5
        width: root.designWidth
        height: root.designHeight
        scale: root.presentationScale
        transformOrigin: Item.TopLeft

    // One shared controller keeps the small in-device eye and its enlarged
    // counterpart perfectly synchronized.
    QtObject {
        id: gaze
        property real x: 0.0
        property real y: 0.0
    }

    Eyeball {
        x: 875
        y: 390
        width: 84
        height: 84
        gazeX: gaze.x
        gazeY: gaze.y
        // Orientation fitted to the transparent wireframe PNG. The negative
        // yaw is important: with the enlarged eye centered, the in-device eye
        // looks toward the glasses' forward direction (lower-left on screen).
        // The enlarged eye remains front-facing.
        viewYawDegrees: -24.0
        viewPitchDegrees: 18.0
        viewRollDegrees: 15.0
        minimumForeshortening: 0.08
        animationRunning: false
        z: 1
    }

    Image {
        x: 520
        y: 175
        width: 700
        height: 394
        // Raster line art generated from the real-device photo/CAD-constrained
        // product PNG. This intentionally does not use the earlier SVG redraw.
        source: "assets/device_wireframe_photo_based_white_v2.png"
        fillMode: Image.Stretch
        smooth: true
        mipmap: true
        z: 2
    }

    Eyeball {
        x: 114
        y: 213
        width: 292
        height: 292
        gazeX: gaze.x
        gazeY: gaze.y
        animationRunning: false
        z: 3
    }

    SequentialAnimation {
        running: true
        loops: Animation.Infinite

        ParallelAnimation {
            NumberAnimation {
                target: gaze; property: "x"; to: 1.0
                duration: 800; easing.type: Easing.InOutSine
            }
            NumberAnimation {
                target: gaze; property: "y"; to: -1.0
                duration: 800; easing.type: Easing.InOutSine
            }
        }
        ParallelAnimation {
            NumberAnimation {
                target: gaze; property: "x"; to: -1.0
                duration: 800; easing.type: Easing.InOutSine
            }
            NumberAnimation {
                target: gaze; property: "y"; to: -1.0
                duration: 800; easing.type: Easing.InOutSine
            }
        }
        ParallelAnimation {
            NumberAnimation {
                target: gaze; property: "x"; to: -1.0
                duration: 800; easing.type: Easing.InOutSine
            }
            NumberAnimation {
                target: gaze; property: "y"; to: 1.0
                duration: 800; easing.type: Easing.InOutSine
            }
        }
        ParallelAnimation {
            NumberAnimation {
                target: gaze; property: "x"; to: 1.0
                duration: 800; easing.type: Easing.InOutSine
            }
            NumberAnimation {
                target: gaze; property: "y"; to: 1.0
                duration: 800; easing.type: Easing.InOutSine
            }
        }
        ParallelAnimation {
            NumberAnimation {
                target: gaze; property: "x"; to: 0.0
                duration: 800; easing.type: Easing.InOutSine
            }
            NumberAnimation {
                target: gaze; property: "y"; to: 0.0
                duration: 800; easing.type: Easing.InOutSine
            }
        }
    }
    }
}
