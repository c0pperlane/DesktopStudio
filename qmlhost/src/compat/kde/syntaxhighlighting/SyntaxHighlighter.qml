// org.kde.syntaxhighlighting compat (Desktop Studio QmlHost): KSyntaxHighlighting is not
// shipped, so SyntaxHighlighter accepts the upstream properties and highlights nothing
// (code blocks render as plain text).
import QtQuick

QtObject {
    property Item textEdit
    property var repository
    property var definition
    property var theme
}
