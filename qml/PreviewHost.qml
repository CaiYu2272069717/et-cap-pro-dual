import QtQuick
import QtQuick.Controls

ApplicationWindow {
    id: window

    width: 1280
    height: 720
    visible: true
    title: "XDCLAB QML Animation Preview"
    color: "#16171b"

    property url animationUrl: previewAnimationUrl
    property int reloadSerial: 0

    function reloadAnimation() {
        animationLoader.active = false
        animationLoader.source = ""
        animationLoader.active = true
        animationLoader.source = animationUrl.toString() + "?reload=" + (++reloadSerial)
    }

    Loader {
        id: animationLoader

        anchors.fill: parent
        source: window.animationUrl

        onStatusChanged: {
            if (status === Loader.Error) {
                errorLabel.text = "QML load failed. Check the launch terminal for the file and line number."
                errorLabel.visible = true
            } else if (status === Loader.Ready) {
                errorLabel.visible = false
            }
        }
    }

    Label {
        id: errorLabel

        anchors.centerIn: parent
        width: parent.width * 0.7
        horizontalAlignment: Text.AlignHCenter
        wrapMode: Text.Wrap
        color: "#ff8d8d"
        visible: false
    }

    Shortcut {
        sequence: "Ctrl+R"
        onActivated: window.reloadAnimation()
    }
}
