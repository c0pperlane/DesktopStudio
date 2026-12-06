pragma Singleton

// org.kde.kirigami.Theme compatibility singleton.
import QtQuick

QtObject {
	enum ColorSet {
		View = 0,
		Window = 1,
		Button = 2,
		Selection = 3,
		Tooltip = 4,
		Complementary = 5,
		Header = 6
	}

	property int colorSet: Theme.Window
	property bool inherit: true
	property bool useAlternateBackgroundColor: false

	property color textColor: "#eff0f1"
	property color disabledTextColor: "#7f8c8d"
	property color highlightedTextColor: "#fcfcfc"
	property color activeTextColor: "#3daee9"
	property color linkColor: "#2980b9"
	property color visitedLinkColor: "#9b59b6"
	property color negativeTextColor: "#da4453"
	property color neutralTextColor: "#f67400"
	property color positiveTextColor: "#27ae60"

	property color backgroundColor: "#232629"
	property color alternateBackgroundColor: "#1b1e20"
	property color highlightColor: "#3daee9"
	property color activeBackgroundColor: "#2980b9"
	property color linkBackgroundColor: "#232629"
	property color visitedLinkBackgroundColor: "#232629"
	property color negativeBackgroundColor: "#4d1f24"
	property color neutralBackgroundColor: "#4d381f"
	property color positiveBackgroundColor: "#1f4d2e"
	property color focusColor: "#3daee9"
	property color hoverColor: "#3daee9"

	property font defaultFont: Qt.font({ pointSize: 10 })
	property font smallFont: Qt.font({ pointSize: 8 })
}
