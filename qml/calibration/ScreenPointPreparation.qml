import QtQuick

Item {
    id: root
    implicitWidth: 640
    implicitHeight: 360

    readonly property real designWidth: 1280
    readonly property real designHeight: 720
    readonly property real presentationScale: Math.min(
        width / designWidth, height / designHeight)

    readonly property real durationMs: 6006.0
    readonly property real calibrationStartMs: 1200.0
    readonly property bool loopsContinuously:
        timelineAnimation.loops < 0
    property bool animationRunning: false
    property alias timelineMs: controller.timelineMs

    // Device placement is not mirrored. The photo-derived PNG determines the
    // eye position and the lower-left forward direction used by the screen.
    readonly property real deviceX: 590.0
    readonly property real deviceY: 25.0
    readonly property real deviceWidth: 660.0
    readonly property real deviceHeight: 371.0
    readonly property real smallEyeCenterX: 964.32
    readonly property real smallEyeCenterY: 267.00
    readonly property real smallEyeRadius: 39.60
    // The round scene camera above the nose bridge, measured in the source
    // PNG at (604, 526) of 1672 x 941 and mapped into this design canvas.
    readonly property real forwardCameraX: deviceX + deviceWidth * (604.0 / 1672.0)
    readonly property real forwardCameraY: deviceY + deviceHeight * (526.0 / 941.0)

    // The screen plane is placed in the real forward direction of the current
    // transparent glasses PNG. Its mirrored slant follows the glasses rather
    // than the reference video's original device.
    readonly property point screenA: Qt.point(70.0, 280.0)
    readonly property point screenB: Qt.point(490.0, 410.0)
    readonly property point screenD: Qt.point(70.0, 520.0)

    function clamp(value, minimum, maximum) {
        return Math.max(minimum, Math.min(maximum, value))
    }

    function smoothStep(value) {
        const amount = clamp(value, 0.0, 1.0)
        return amount * amount * (3.0 - 2.0 * amount)
    }

    function easeInOutSine(value) {
        const amount = clamp(value, 0.0, 1.0)
        return -(Math.cos(Math.PI * amount) - 1.0) * 0.5
    }

    function calibrationSequence() {
        // Nine unique grid points, with the center revisited to close the loop:
        // center -> top-right -> top-center -> top-left -> middle-left ->
        // bottom-left -> bottom-center -> bottom-right -> middle-right -> center.
        return [
            [0.50, 0.50],
            [0.90, 0.10],
            [0.50, 0.10],
            [0.10, 0.10],
            [0.10, 0.50],
            [0.10, 0.90],
            [0.50, 0.90],
            [0.90, 0.90],
            [0.90, 0.50],
            [0.50, 0.50]
        ]
    }

    function targetAt(timeMs) {
        if (timeMs < calibrationStartMs)
            return [0.50, 0.50]

        const sequence = calibrationSequence()
        const segmentDuration =
                (durationMs - calibrationStartMs) / sequence.length
        const elapsed = clamp(timeMs - calibrationStartMs,
                              0.0, durationMs - calibrationStartMs - 0.001)
        const segment = Math.min(sequence.length - 1,
                                 Math.floor(elapsed / segmentDuration))
        const local = (elapsed - segment * segmentDuration) / segmentDuration
        const transition = easeInOutSine(local / 0.36)
        const current = sequence[segment]
        const previous = segment === 0 ? sequence[0] : sequence[segment - 1]
        return [
            previous[0] + (current[0] - previous[0]) * transition,
            previous[1] + (current[1] - previous[1]) * transition
        ]
    }

    function activeTargetAt(timeMs) {
        if (timeMs < calibrationStartMs)
            return [-1.0, -1.0]
        const sequence = calibrationSequence()
        const segmentDuration =
                (durationMs - calibrationStartMs) / sequence.length
        const elapsed = clamp(timeMs - calibrationStartMs,
                              0.0, durationMs - calibrationStartMs - 0.001)
        const segment = Math.min(sequence.length - 1,
                                 Math.floor(elapsed / segmentDuration))
        return sequence[segment]
    }

    function screenPoint(u, v) {
        return Qt.point(
            screenA.x + (screenB.x - screenA.x) * u
                      + (screenD.x - screenA.x) * v,
            screenA.y + (screenB.y - screenA.y) * u
                      + (screenD.y - screenA.y) * v
        )
    }

    function smallEyePupil(gazeX, gazeY) {
        const yaw = gazeX * 25.0 * Math.PI / 180.0
        const pitch = gazeY * 13.5 * Math.PI / 180.0
        const directionX = Math.sin(yaw) * Math.cos(pitch)
        const directionY = Math.sin(pitch)
        const directionZ = Math.cos(yaw) * Math.cos(pitch)

        const viewYaw = -24.0 * Math.PI / 180.0
        const viewPitch = 18.0 * Math.PI / 180.0
        const viewRoll = 15.0 * Math.PI / 180.0

        const yawX = Math.cos(viewYaw) * directionX
                   + Math.sin(viewYaw) * directionZ
        const yawY = directionY
        const yawZ = -Math.sin(viewYaw) * directionX
                   + Math.cos(viewYaw) * directionZ

        const pitchX = yawX
        const pitchY = Math.cos(viewPitch) * yawY
                     + Math.sin(viewPitch) * yawZ

        const projectedX = Math.cos(viewRoll) * pitchX
                         - Math.sin(viewRoll) * pitchY
        const projectedY = Math.sin(viewRoll) * pitchX
                         + Math.cos(viewRoll) * pitchY
        return Qt.point(
            smallEyeCenterX + smallEyeRadius * 0.91 * projectedX,
            smallEyeCenterY + smallEyeRadius * 0.91 * projectedY
        )
    }

    Item {
        id: stage
        x: (root.width - width * scale) * 0.5
        y: (root.height - height * scale) * 0.5
        width: root.designWidth
        height: root.designHeight
        scale: root.presentationScale
        transformOrigin: Item.TopLeft

    QtObject {
        id: controller
        property real timelineMs: 0.0
        property var target: root.targetAt(timelineMs)
        property var activeTarget: root.activeTargetAt(timelineMs)
        property real gazeX: (target[0] - 0.50) * 1.75
        property real gazeY: (target[1] - 0.50) * 1.45
    }

    Canvas {
        id: screenCanvas
        anchors.fill: parent
        z: 0
        renderStrategy: Canvas.Cooperative

        function projectedRing(context, u, v, radius,
                               strokeColor, lineWidth, fillColor) {
            const uVectorX = root.screenB.x - root.screenA.x
            const uVectorY = root.screenB.y - root.screenA.y
            const vVectorX = root.screenD.x - root.screenA.x
            const vVectorY = root.screenD.y - root.screenA.y
            const uLength = Math.sqrt(uVectorX * uVectorX
                                    + uVectorY * uVectorY)
            const vLength = Math.sqrt(vVectorX * vVectorX
                                    + vVectorY * vVectorY)
            const radiusU = radius / uLength
            const radiusV = radius / vLength

            context.beginPath()
            for (let index = 0; index <= 48; ++index) {
                const angle = index * Math.PI * 2.0 / 48.0
                const point = root.screenPoint(
                    u + Math.cos(angle) * radiusU,
                    v + Math.sin(angle) * radiusV
                )
                if (index === 0)
                    context.moveTo(point.x, point.y)
                else
                    context.lineTo(point.x, point.y)
            }
            context.closePath()
            if (fillColor !== "") {
                context.fillStyle = fillColor
                context.fill()
            }
            context.strokeStyle = strokeColor
            context.lineWidth = lineWidth
            context.stroke()
        }

        function dottedLine(context, start, end, dash, gap) {
            const deltaX = end.x - start.x
            const deltaY = end.y - start.y
            const length = Math.sqrt(deltaX * deltaX + deltaY * deltaY)
            if (length <= 0.001)
                return
            const directionX = deltaX / length
            const directionY = deltaY / length
            for (let offset = 0.0; offset < length; offset += dash + gap) {
                const endOffset = Math.min(length, offset + dash)
                context.beginPath()
                context.moveTo(start.x + directionX * offset,
                               start.y + directionY * offset)
                context.lineTo(start.x + directionX * endOffset,
                               start.y + directionY * endOffset)
                context.stroke()
            }
        }

        onPaint: {
            const context = getContext("2d")
            context.reset()
            context.clearRect(0, 0, width, height)

            const timeSeconds = controller.timelineMs / 1000.0
            const endFade = controller.timelineMs < 5750.0
                    ? 1.0
                    : root.smoothStep((root.durationMs
                                       - controller.timelineMs) / 256.0)
            const pointsAlpha = root.smoothStep(
                (controller.timelineMs - 900.0) / 250.0) * endFade
            const calibrationAlpha = root.smoothStep(
                (controller.timelineMs - 1050.0) / 220.0) * endFade
            const frustumAlpha = timeSeconds <= 1.0
                    ? Math.sin(Math.PI * timeSeconds)
                    : 0.0

            const cornerC = root.screenPoint(1.0, 1.0)
            const forwardCamera = Qt.point(root.forwardCameraX,
                                           root.forwardCameraY)

            // Intro: the scene camera establishes the screen plane using its
            // four corners. The later moving dotted ray is the only gaze line,
            // so it continues to originate at the pupil.
            if (frustumAlpha > 0.001) {
                context.save()
                context.strokeStyle = Qt.rgba(0.82, 0.87, 0.92,
                                              frustumAlpha * 0.46)
                context.lineWidth = 1.0
                const screenCorners = [
                    root.screenA, root.screenB, cornerC, root.screenD
                ]
                for (let index = 0; index < screenCorners.length; ++index) {
                    context.beginPath()
                    context.moveTo(forwardCamera.x, forwardCamera.y)
                    context.lineTo(screenCorners[index].x,
                                   screenCorners[index].y)
                    context.stroke()
                }
                context.restore()
            }

            // Screen plane.
            context.save()
            context.globalAlpha = 0.88
            context.strokeStyle = "#d9e2ec"
            context.lineWidth = 1.35
            context.beginPath()
            context.moveTo(root.screenA.x, root.screenA.y)
            context.lineTo(root.screenB.x, root.screenB.y)
            context.lineTo(cornerC.x, cornerC.y)
            context.lineTo(root.screenD.x, root.screenD.y)
            context.closePath()
            context.stroke()
            context.restore()

            if (pointsAlpha > 0.001) {
                context.save()
                context.globalAlpha = pointsAlpha
                const coordinates = [0.10, 0.50, 0.90]
                for (let row = 0; row < 3; ++row) {
                    for (let column = 0; column < 3; ++column) {
                        projectedRing(context,
                                      coordinates[column],
                                      coordinates[row],
                                      5.8,
                                      "#66717f",
                                      1.35,
                                      "")
                    }
                }
                context.restore()
            }

            if (calibrationAlpha > 0.001) {
                const target = root.screenPoint(
                    controller.target[0], controller.target[1])
                const pupil = root.smallEyePupil(
                    controller.gazeX, controller.gazeY)

                context.save()
                context.globalAlpha = calibrationAlpha * 0.76
                context.strokeStyle = "#dce5ee"
                context.lineWidth = 1.15
                dottedLine(context, pupil, target, 4.0, 5.0)
                context.restore()

                const active = controller.activeTarget
                if (active[0] >= 0.0) {
                    context.save()
                    context.globalAlpha = calibrationAlpha
                    projectedRing(context,
                                  controller.target[0],
                                  controller.target[1],
                                  7.2,
                                  "#f0f0f0",
                                  2.0,
                                  Qt.rgba(0.06, 0.075, 0.094, 0.92))
                    projectedRing(context,
                                  controller.target[0],
                                  controller.target[1],
                                  2.35,
                                  "#ff4055",
                                  1.0,
                                  "#ff4055")
                    context.restore()
                }
            }
        }
    }

    // The eye remains behind the PNG so the real frame produces the occlusion.
    Eyeball {
        x: root.smallEyeCenterX - root.smallEyeRadius
        y: root.smallEyeCenterY - root.smallEyeRadius
        width: root.smallEyeRadius * 2.0
        height: root.smallEyeRadius * 2.0
        gazeX: controller.gazeX
        gazeY: controller.gazeY
        viewYawDegrees: -24.0
        viewPitchDegrees: 18.0
        viewRollDegrees: 15.0
        minimumForeshortening: 0.08
        animationRunning: false
        z: 1
    }

    Image {
        x: root.deviceX
        y: root.deviceY
        width: root.deviceWidth
        height: root.deviceHeight
        source: "assets/device_wireframe_photo_based_white_v2.png"
        fillMode: Image.Stretch
        smooth: true
        mipmap: true
        z: 2
    }

    NumberAnimation {
        id: timelineAnimation
        running: root.animationRunning
        loops: Animation.Infinite
        target: controller
        property: "timelineMs"
        from: 0.0
        to: root.durationMs
        duration: Math.round(root.durationMs)
        easing.type: Easing.Linear
    }

    Connections {
        target: controller
        function onTimelineMsChanged() {
            screenCanvas.requestPaint()
        }
    }
    }
}
