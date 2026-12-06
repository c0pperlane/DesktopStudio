// org.kde.syntaxhighlighting Repository compat: no syntax definitions or themes are bundled.
// Lookups return plain objects shaped like KSyntaxHighlighting::Definition/Theme (isValid false).
pragma Singleton
import QtQuick

QtObject {
    readonly property var definitions: []
    readonly property var themes: []
    readonly property var customSearchPaths: []

    function definitionForName(name) { return { name: name || "", translatedName: name || "", isValid: false }; }
    function definitionForFileName(fileName) { return definitionForName(""); }
    function definitionForMimeType(mimeType) { return definitionForName(""); }
    function definitionsForFileName(fileName) { return []; }
    function themeForName(name) { return { name: name || "", translatedName: name || "", isValid: false }; }
    function defaultTheme(type) { return themeForName("Default"); }
}
