// The `up` / `down` groups of DoubleSpinBox (Qt 6.11 T.SpinButton surface).
import QtQml
import QtQuick

QtObject {
    property Item indicator
    property bool pressed: false
    property bool hovered: false
    readonly property real implicitIndicatorWidth: indicator ? indicator.implicitWidth : 0
    readonly property real implicitIndicatorHeight: indicator ? indicator.implicitHeight : 0
}
