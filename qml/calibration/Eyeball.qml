import QtQuick

Item {
    id: root

    implicitWidth: 290
    implicitHeight: 290

    property real gazeX: 0.0
    property real gazeY: 0.0
    property real maxYawDegrees: 25.0
    property real maxPitchDegrees: 13.5
    property real surfaceOffset: 0.91
    // Orientation of this eye relative to the viewer. The enlarged eye uses
    // the defaults (front view); the eye inside the glasses supplies the
    // three-quarter camera angles measured from the reference animation.
    property real viewYawDegrees: 0.0
    property real viewPitchDegrees: 0.0
    property real viewRollDegrees: 0.0
    property real minimumForeshortening: 0.08

    // Dark-interface palette: the sclera becomes graphite instead of bright
    // white, while the cooler, lighter iris keeps all perspective changes
    // legible against a black application background.
    property color eyeballColor: "#343941"
    property color irisColor: "#8a95a3"
    property color pupilColor: "#101318"
    property color trackingColor: "#ff4055"

    property bool animationRunning: true

    function clamp(value, minimum, maximum) {
        return Math.max(minimum, Math.min(maximum, value))
    }

    Canvas {
        id: eyeCanvas
        anchors.fill: parent
        renderStrategy: Canvas.Cooperative

        function fillEllipse(context, centerX, centerY,
                             radiusAlongTilt, radiusAcrossTilt,
                             angle, color) {
            context.save()
            context.translate(centerX, centerY)
            context.rotate(angle)
            context.scale(radiusAlongTilt, radiusAcrossTilt)
            context.beginPath()
            context.arc(0, 0, 1, 0, Math.PI * 2, false)
            context.closePath()
            context.fillStyle = color
            context.fill()
            context.restore()
        }

        onPaint: {
            const context = getContext("2d")
            context.reset()
            context.clearRect(0, 0, width, height)

            const centerX = width * 0.5
            const centerY = height * 0.5
            const eyeRadius = Math.min(width, height) * 0.5
            fillEllipse(context, centerX, centerY,
                        eyeRadius, eyeRadius, 0, root.eyeballColor)

            const normalizedX = root.clamp(root.gazeX, -1, 1)
            const normalizedY = root.clamp(root.gazeY, -1, 1)
            const yaw = normalizedX * root.maxYawDegrees * Math.PI / 180
            const pitch = normalizedY * root.maxPitchDegrees * Math.PI / 180

            const directionX = Math.sin(yaw) * Math.cos(pitch)
            const directionY = Math.sin(pitch)
            const directionZ = Math.cos(yaw) * Math.cos(pitch)

            // Rotate the same physical gaze direction into this eye's camera
            // view. This makes the small eye a genuine side view instead of a
            // scaled copy of the front-view enlarged eye.
            const viewYaw = root.viewYawDegrees * Math.PI / 180
            const viewPitch = root.viewPitchDegrees * Math.PI / 180
            const viewRoll = root.viewRollDegrees * Math.PI / 180

            const yawX = Math.cos(viewYaw) * directionX
                       + Math.sin(viewYaw) * directionZ
            const yawY = directionY
            const yawZ = -Math.sin(viewYaw) * directionX
                       + Math.cos(viewYaw) * directionZ

            const pitchX = yawX
            const pitchY = Math.cos(viewPitch) * yawY
                         + Math.sin(viewPitch) * yawZ
            const pitchZ = -Math.sin(viewPitch) * yawY
                         + Math.cos(viewPitch) * yawZ

            const projectedX = Math.cos(viewRoll) * pitchX
                             - Math.sin(viewRoll) * pitchY
            const projectedY = Math.sin(viewRoll) * pitchX
                             + Math.cos(viewRoll) * pitchY
            const projectedZ = pitchZ

            const irisCenterX = centerX
                              + eyeRadius * root.surfaceOffset * projectedX
            const irisCenterY = centerY
                              + eyeRadius * root.surfaceOffset * projectedY
            const tiltAngle = Math.atan2(projectedY, projectedX)
            const foreshortening = Math.max(
                root.minimumForeshortening,
                Math.abs(projectedZ)
            )

            const irisRadius = eyeRadius * 0.405
            const pupilRadius = eyeRadius * 0.198
            const trackingOuterRadius = eyeRadius * 0.224
            const trackingDotRadius = eyeRadius * 0.060

            context.save()
            context.beginPath()
            context.arc(centerX, centerY, eyeRadius, 0, Math.PI * 2, false)
            context.clip()
            fillEllipse(context, irisCenterX, irisCenterY,
                        irisRadius * foreshortening, irisRadius,
                        tiltAngle, root.irisColor)
            fillEllipse(context, irisCenterX, irisCenterY,
                        trackingOuterRadius * foreshortening,
                        trackingOuterRadius, tiltAngle, root.trackingColor)
            fillEllipse(context, irisCenterX, irisCenterY,
                        pupilRadius * foreshortening, pupilRadius,
                        tiltAngle, root.pupilColor)
            fillEllipse(context, irisCenterX, irisCenterY,
                        trackingDotRadius * foreshortening,
                        trackingDotRadius, tiltAngle, root.trackingColor)
            context.restore()
        }
    }

    onGazeXChanged: eyeCanvas.requestPaint()
    onGazeYChanged: eyeCanvas.requestPaint()
    onWidthChanged: eyeCanvas.requestPaint()
    onHeightChanged: eyeCanvas.requestPaint()

    // Five equal 800 ms legs reproduce the four-corner reference trajectory.
    SequentialAnimation {
        running: root.animationRunning
        loops: Animation.Infinite

        ParallelAnimation {
            NumberAnimation {
                target: root; property: "gazeX"; to: 1.0
                duration: 800; easing.type: Easing.InOutSine
            }
            NumberAnimation {
                target: root; property: "gazeY"; to: -1.0
                duration: 800; easing.type: Easing.InOutSine
            }
        }
        ParallelAnimation {
            NumberAnimation {
                target: root; property: "gazeX"; to: -1.0
                duration: 800; easing.type: Easing.InOutSine
            }
            NumberAnimation {
                target: root; property: "gazeY"; to: -1.0
                duration: 800; easing.type: Easing.InOutSine
            }
        }
        ParallelAnimation {
            NumberAnimation {
                target: root; property: "gazeX"; to: -1.0
                duration: 800; easing.type: Easing.InOutSine
            }
            NumberAnimation {
                target: root; property: "gazeY"; to: 1.0
                duration: 800; easing.type: Easing.InOutSine
            }
        }
        ParallelAnimation {
            NumberAnimation {
                target: root; property: "gazeX"; to: 1.0
                duration: 800; easing.type: Easing.InOutSine
            }
            NumberAnimation {
                target: root; property: "gazeY"; to: 1.0
                duration: 800; easing.type: Easing.InOutSine
            }
        }
        ParallelAnimation {
            NumberAnimation {
                target: root; property: "gazeX"; to: 0.0
                duration: 800; easing.type: Easing.InOutSine
            }
            NumberAnimation {
                target: root; property: "gazeY"; to: 0.0
                duration: 800; easing.type: Easing.InOutSine
            }
        }
    }
}
