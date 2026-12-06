#pragma once
// caelestia: colours that follow the wallpaper, by default (run mode only).
//
// At host start, for a caelestia config (shell.qml imports Caelestia.Config and services\Hypr.qml
// exists):
//  1. No wallpaper chosen yet (state\wallpaper\path.txt missing, empty, gone, or caelestia's own
//     bundled fallback inside the config folder): the current Windows desktop wallpaper is adopted
//     (path.txt + thumbnail), so caelestia shows it instead of its fallback.
//  2. Once per shell home (marker home\.local\state\qmlhost\auto-scheme.json), the scheme is
//     switched to "dynamic", keeping the user's light/dark mode and variant. Later choices made
//     in caelestia (`scheme set`, the launcher's >scheme) are respected: nothing switches back.
//  3. While the scheme is dynamic, its colours are regenerated whenever the wallpaper changes:
//     caelestia's own wallpaper picker (the `caelestia wallpaper` CLI port already regenerates),
//     and the Windows wallpaper changing outside caelestia (Settings, slideshow, Spotlight,
//     another app), watched through WM_SETTINGCHANGE(SPI_SETDESKWALLPAPER), a registry watch on
//     HKCU\Control Panel\Desktop, a folder watch on %APPDATA%\Microsoft\Windows\Themes
//     (TranscodedWallpaper) and a 60 s poll. Windows changes are adopted only while caelestia's
//     wallpaper follows Windows (the same switch as pushing caelestia's wallpaper to Windows:
//     wallpapers.json "setWindowsWallpaper", shell.json "syncWindowsWallpaper",
//     QMLHOST_SYNC_WALLPAPER); they are never pushed back.
// Precedence: shell.json "usePalette": true (Desktop Studio palette) wins. Steps 2 and 3 never
// touch the scheme then (the palette exporter owns scheme.json); step 1 still runs, since it
// only picks the picture. Opt out entirely: shell.json "autoScheme": false or QMLHOST_AUTO_SCHEME=0.
// Spotlight and slideshow images without a usable file (TranscodedWallpaper has no extension and
// is rewritten in place) are copied to home\.cache\qmlhost\windows-wallpaper\ (last 3 kept).
// A solid-colour desktop has no image: caelestia keeps what it has.

#include <functional>

#include <qstring.h>

namespace qmlhost::commands::caelestia_auto {

// ---- h_caelestia.cpp (state of the CLI port; paths from HOME / XDG_* like the CLI) ----------
QString wallpaperPath();
bool wallpaperChosen(const QString& shellConfigDir);
QString schemeName();
// path.txt + thumbnail + colours for the current scheme (no smart mode/variant, no push to
// Windows), then the CLI's postHook. False + error when the file is not a usable image.
bool adoptWallpaper(const QString& file, QString* error);
// Regenerates the dynamic colours when the scheme is dynamic; with switchName, switches a
// non-dynamic scheme to dynamic first (mode and variant kept).
bool makeDynamic(bool switchName, bool* switched, QString* error);
bool followsWindowsWallpaper();

// ---- caelestia_autoscheme.cpp ---------------------------------------------------------------
bool isCaelestiaConfig(const QString& configDir);

// Where the Windows wallpaper comes from, read only (nothing copied).
struct WindowsWallpaper {
	QString path;       // IDesktopWallpaper / SPI_GETDESKWALLPAPER ("" for a solid colour)
	QString transcoded; // %APPDATA%\Microsoft\Windows\Themes\TranscodedWallpaper when it exists
	QString signature;  // changes whenever the shown picture changes
};
WindowsWallpaper windowsWallpaper();

// A file caelestia can show for `w`: `path` when it is a decodable image with an image
// extension, else a copy of the transcoded image in `cacheDir` (name from its hash, older copies
// removed). "" when there is none.
QString usableWallpaperFile(const WindowsWallpaper& w, const QString& cacheDir);

struct Options {
	QString home;
	QString configDir;
	QString shellDir; // CONTRACT folder (shell.json), may be empty
	bool usePalette = false;
	bool watch = true;
	// Tests: replaces windowsWallpaper().
	std::function<WindowsWallpaper()> source;
};

// Steps 1-3 above. Returns false when not enabled for this config (not caelestia, opted out).
bool install(const Options& o);
// The running watcher (nullptr when not installed): checks now / reports for tests.
bool checkNowForTest();
// Sends WM_SETTINGCHANGE(SPI_SETDESKWALLPAPER) to the watcher's own hidden window (test).
bool pokeSettingChangeForTest();
int adoptedCountForTest();
void uninstallForTest();

} // namespace qmlhost::commands::caelestia_auto
