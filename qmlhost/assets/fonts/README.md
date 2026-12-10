# Bundled shell fonts

QmlHost loads these files for every shell (see `src/host/fonts.cpp`), so imported
Quickshell dotfiles render their icon ligatures and UI text without the user having to
copy fonts into `home\.local\share\fonts` first.

| File | Used by | Licence |
|---|---|---|
| `MaterialSymbolsRounded.ttf` | caelestia (bar, sidebar, session menu, …), end-4 | Apache-2.0, `MaterialSymbols-LICENSE.txt` |
| `Rubik.ttf` | caelestia clock / workspace labels | SIL OFL 1.1, `Rubik-OFL.txt` |
| `CaskaydiaCoveNerdFont-*.ttf` | caelestia terminal-ish labels, Nerd Font glyphs | SIL OFL 1.1, `CaskaydiaCove-LICENSE.txt` |

Google Sans Flex is shipped by caelestia itself under `assets/google-sans-flex/` and is
loaded by its own `FontLoader`. Shells may still add their own fonts under
`home\.local\share\fonts` or `home\.fonts`; those take precedence by family name and a
user-provided file with the same content is de-duplicated by SHA-1.
