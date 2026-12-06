// Window-test probe: four quarters with known alpha so a screen capture
// can verify per-pixel composition.
//   Q1: fully transparent   Q2: opaque red   Q3: 50% blue   Q4: rounded translucent pill + text
import QtQuick

Item {
    id: root
    anchors.fill: parent

    Rectangle { x: root.width * 0.25; width: root.width * 0.25; height: root.height; color: "#ff0000" }
    Rectangle { x: root.width * 0.50; width: root.width * 0.25; height: root.height; color: Qt.rgba(0, 0, 1, 0.5) }
    Rectangle {
        x: root.width * 0.75 + 4; y: 4
        width: root.width * 0.25 - 8; height: root.height - 8
        radius: height / 2
        color: Qt.rgba(0.1, 0.1, 0.15, 0.7)
        Text { anchors.centerIn: parent; text: "spike"; color: "white"; font.pixelSize: 14 }
    }
}
