import QtQuick

// A Material Symbols glyph when the font is installed, else a short text fallback.
Text {
	property string icon: ""
	property string fallback: "?"

	text: Style.hasIconFont ? icon : fallback
	font.family: Style.hasIconFont ? Style.iconFont : Style.font
	font.pixelSize: Style.hasIconFont ? 20 : 11
	font.weight: Style.hasIconFont ? Font.Normal : Font.Bold
	color: Style.text
	horizontalAlignment: Text.AlignHCenter
	verticalAlignment: Text.AlignVCenter
	width: Style.pillWidth
	height: 22
}
