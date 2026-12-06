// Spike render sample: a caelestia-ish bar on a transparent background.
import QtQuick
import QtQuick.Effects
import QtQuick.Shapes
import QtQuick.Controls.Basic
import Qt5Compat.GraphicalEffects as GE

Item {
    id: root
    width: 800
    height: 120

    // Shadow source + MultiEffect shadow under the pill.
    Rectangle {
        id: pill
        x: 20; y: 20
        width: root.width - 40
        height: 56
        radius: 28
        color: Qt.rgba(0.08, 0.09, 0.14, 0.72)
        border.color: Qt.rgba(1, 1, 1, 0.18)
        border.width: 1
        visible: false
    }
    MultiEffect {
        source: pill
        anchors.fill: pill
        shadowEnabled: true
        shadowColor: "#000000"
        shadowOpacity: 0.8
        shadowBlur: 1.0
        shadowVerticalOffset: 6
        autoPaddingEnabled: true
    }

    Row {
        x: 40; y: 20
        height: 56
        spacing: 14

        Image {
            anchors.verticalCenter: parent.verticalCenter
            source: "icon.svg"
            sourceSize: Qt.size(32, 32)
            width: 32; height: 32
        }

        Text {
            anchors.verticalCenter: parent.verticalCenter
            text: "Desktop Studio QML spike"
            color: "white"
            font.pixelSize: 18
            font.bold: true
        }

        // A Shape: a small workspace-indicator blob.
        Shape {
            anchors.verticalCenter: parent.verticalCenter
            width: 90; height: 24
            preferredRendererType: Shape.CurveRenderer
            ShapePath {
                strokeColor: "#a78bfa"
                strokeWidth: 2
                fillGradient: LinearGradient {
                    x1: 0; y1: 0; x2: 90; y2: 0
                    GradientStop { position: 0; color: "#807dd3fc" }
                    GradientStop { position: 1; color: "#80a78bfa" }
                }
                startX: 12; startY: 0
                PathLine { x: 78; y: 0 }
                PathArc { x: 78; y: 24; radiusX: 12; radiusY: 12 }
                PathLine { x: 12; y: 24 }
                PathArc { x: 12; y: 0; radiusX: 12; radiusY: 12 }
            }
        }

        // Blurred chip (MultiEffect blur).
        Item {
            anchors.verticalCenter: parent.verticalCenter
            width: 70; height: 30
            Rectangle {
                id: chip
                anchors.fill: parent
                radius: 15
                color: "#f472b6"
                visible: false
            }
            MultiEffect {
                source: chip
                anchors.fill: chip
                blurEnabled: true
                blur: 0.6
                blurMax: 16
                autoPaddingEnabled: true
            }
        }

        Button {
            anchors.verticalCenter: parent.verticalCenter
            text: "Controls"
            height: 32
        }

        // Qt5Compat.GraphicalEffects (used by many Quickshell configs).
        Item {
            anchors.verticalCenter: parent.verticalCenter
            width: 40; height: 40
            Rectangle { id: dot; anchors.centerIn: parent; width: 22; height: 22; radius: 11; color: "#34d399" }
            GE.Glow { anchors.fill: dot; source: dot; radius: 10; color: "#34d399"; spread: 0.3 }
        }

        Text {
            anchors.verticalCenter: parent.verticalCenter
            text: "12:34"
            color: Qt.rgba(1, 1, 1, 0.85)
            font.pixelSize: 16
        }
    }
}
