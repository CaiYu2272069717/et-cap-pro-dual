import QtQuick

Rectangle {
    id: root

    width: 1280
    height: 720
    color: "#10151f"
    clip: true

    Rectangle {
        id: orb

        width: 120
        height: width
        radius: 0
        color: "#56c6ff"
        y: root.height / 2 - height / 2

        SequentialAnimation on x {
            loops: Animation.Infinite

            NumberAnimation {
                from: -orb.width
                to: root.width
                duration: 2200
                easing.type: Easing.InOutSine
            }
            NumberAnimation {
                from: root.width
                to: -orb.width
                duration: 2200
                easing.type: Easing.InOutSine
            }
        }

        SequentialAnimation on scale {
            loops: Animation.Infinite

            NumberAnimation {
                to: 1.25
                duration: 750
                easing.type: Easing.InOutQuad
            }
            NumberAnimation {
                to: 0.85
                duration: 750
                easing.type: Easing.OutQuad
            }
        }
    }

    Text {
        anchors.horizontalCenter: parent.horizontalCenter
        y: 48
        text: "QML Animation Preview"
        color: "white"
        font.pixelSize: 32
        font.weight: Font.DemiBold
    }
}
