// Polyfill of Qt 6.11's DoubleSpinBox (QtQuick.Templates / Controls / Basic / Fusion / Material / FluentWinUI3)
// for Qt 6.10 deploys, with functional default visuals that custom styles can override cleanly.
import QtQuick
import QtQuick.Templates as T

T.Control {
    id: control

    property real from: 0
    property real to: 99.99
    property real value: 0
    property real stepSize: 1
    property int decimals: 2
    property bool editable: false
    property bool wrap: false
    property bool live: false
    property int inputMethodHints: Qt.ImhFormattedNumbersOnly
    readonly property bool inputMethodComposing: false

    implicitWidth: Math.max(implicitBackgroundWidth + leftInset + rightInset,
                            Math.max(implicitContentWidth, 48) + leftPadding + rightPadding)
    implicitHeight: Math.max(implicitBackgroundHeight + topInset + bottomInset,
                             implicitContentHeight + topPadding + bottomPadding,
                             up.implicitIndicatorHeight, down.implicitIndicatorHeight, 28)

    padding: 4
    leftPadding: padding + (control.mirrored ? (up.indicator ? up.indicator.width : 0) : (down.indicator ? down.indicator.width : 0))
    rightPadding: padding + (control.mirrored ? (down.indicator ? down.indicator.width : 0) : (up.indicator ? up.indicator.width : 0))

    property QtObject validator: DoubleValidator {
        bottom: Math.min(control.from, control.to)
        top: Math.max(control.from, control.to)
        decimals: control.decimals
        notation: DoubleValidator.StandardNotation
    }

    property var textFromValue: function (value, locale) {
        return Number(value).toLocaleString(locale, 'f', control.decimals);
    }
    property var valueFromText: function (text, locale) {
        return Number.fromLocaleString(locale, text);
    }
    readonly property string displayText: textFromValue(value, locale)

    readonly property DoubleSpinBoxButton up: DoubleSpinBoxButton {
        indicator: Rectangle {
            x: control.mirrored ? 0 : control.width - width
            width: 24
            height: control.height
            implicitWidth: 24
            implicitHeight: 28
            color: control.up.pressed ? "#44ffffff" : control.up.hovered ? "#22ffffff" : "transparent"
            Text {
                anchors.centerIn: parent
                text: "+"
                color: control.palette.buttonText
                font.pixelSize: Math.max(10, control.font.pixelSize)
            }
            MouseArea {
                anchors.fill: parent
                hoverEnabled: true
                onEntered: control.up.hovered = true
                onExited: control.up.hovered = false
                onPressed: control.up.pressed = true
                onReleased: control.up.pressed = false
                onClicked: {
                    control.increase();
                    control.valueModified();
                }
            }
        }
    }

    readonly property DoubleSpinBoxButton down: DoubleSpinBoxButton {
        indicator: Rectangle {
            x: control.mirrored ? control.width - width : 0
            width: 24
            height: control.height
            implicitWidth: 24
            implicitHeight: 28
            color: control.down.pressed ? "#44ffffff" : control.down.hovered ? "#22ffffff" : "transparent"
            Text {
                anchors.centerIn: parent
                text: "-"
                color: control.palette.buttonText
                font.pixelSize: Math.max(10, control.font.pixelSize)
            }
            MouseArea {
                anchors.fill: parent
                hoverEnabled: true
                onEntered: control.down.hovered = true
                onExited: control.down.hovered = false
                onPressed: control.down.pressed = true
                onReleased: control.down.pressed = false
                onClicked: {
                    control.decrease();
                    control.valueModified();
                }
            }
        }
    }

    contentItem: TextInput {
        text: control.displayText
        font: control.font
        color: control.palette.text
        selectionColor: control.palette.highlight
        selectedTextColor: control.palette.highlightedText
        horizontalAlignment: Qt.AlignHCenter
        verticalAlignment: Qt.AlignVCenter
        readOnly: !control.editable
        validator: control.validator
        inputMethodHints: control.inputMethodHints
        onEditingFinished: {
            if (!control.editable) return;
            const parsed = control.valueFromText(text, control.locale);
            if (!isNaN(parsed)) {
                const next = control.clamp(parsed);
                if (next !== control.value) {
                    control.value = next;
                    control.valueModified();
                }
            }
        }
    }

    background: Rectangle {
        implicitWidth: 110
        implicitHeight: 28
        radius: 4
        color: control.palette.base
        border.color: control.activeFocus ? control.palette.highlight : control.palette.mid
        border.width: 1
    }

    signal valueModified

    function clamp(v: real): real {
        const lo = Math.min(from, to);
        const hi = Math.max(from, to);
        return Math.max(lo, Math.min(hi, v));
    }

    function increase(): void {
        let v = value + stepSize;
        if (wrap && v > Math.max(from, to))
            v = Math.min(from, to);
        value = clamp(v);
    }

    function decrease(): void {
        let v = value - stepSize;
        if (wrap && v < Math.min(from, to))
            v = Math.max(from, to);
        value = clamp(v);
    }

    function _adopt(button: DoubleSpinBoxButton): void {
        if (button.indicator && button.indicator.parent !== control)
            button.indicator.parent = control;
    }

    Keys.onUpPressed: { increase(); valueModified(); }
    Keys.onDownPressed: { decrease(); valueModified(); }

    Component.onCompleted: {
        _adopt(up);
        _adopt(down);
    }

    Connections {
        target: control.up
        function onIndicatorChanged() {
            control._adopt(control.up);
        }
    }

    Connections {
        target: control.down
        function onIndicatorChanged() {
            control._adopt(control.down);
        }
    }
}
