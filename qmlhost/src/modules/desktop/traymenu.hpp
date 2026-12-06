#pragma once
// Native tray menus for Quickshell.Services.SystemTray (systemtray.cpp).
//
// Windows tray icons have no menu model: each app builds its menu when the icon is right-clicked
// and shows it itself. To show the real entries in the shell's own (themed) menu, the engine
// right-clicks the icon itself (the app's callback message, encoded for its NOTIFYICON_VERSION)
// with WinEvent hooks on the app's processes installed BEFORE the click, and makes every window
// the click opens invisible the moment it appears:
//   - a #32768 menu (TrackPopupMenu) is moved off-screen and set to layered alpha 0, read through
//     MN_GETHMENU + GetMenuItemInfoW and cancelled (Escape, WM_CANCELMODE, MN_CANCELMENUS);
//   - any other new top-level popup of the app (custom-drawn menus: Chromium/Electron views,
//     WinForms ToolStrip, WPF, Qt) is moved off-screen (SWP_NOACTIVATE|SWP_NOREDRAW|
//     SWP_NOSENDCHANGING) and set to alpha 0 where the window allows it, then read through UI
//     Automation (Menu/MenuItem elements: name, enabled, toggle/selection state, submenus expanded
//     while invisible; traymenu_uia.*) and dismissed (Escape, WM_CANCELMODE, WM_ACTIVATE inactive,
//     SW_HIDE as the last resort). Its position and style are put back once it is closed.
// Activating an entry opens the menu invisibly again and runs the item inside it: #32768 by
// position + text (MN_SELECTITEM / arrow keys, then Enter; WM_COMMAND as the fallback), custom
// menus by path + name through UIA (Invoke, Toggle, SelectionItem, LegacyIAccessible).
// The app's own menu is never shown visibly unless QMLHOST_TRAY_NATIVE_FALLBACK=1 (Show jobs).
//
// One engine thread runs one session at a time; every wait is bounded, a session never ends
// with a hidden menu or popup open, the user's foreground window is put back, and a watchdog
// thread force-closes hidden windows if a session ever runs past 5 s.

#include <functional>

#include <qlist.h>
#include <qpoint.h>
#include <qstring.h>
#include <qstringlist.h>

namespace qmlhost::desktop {

enum class TrayButton : quint8 { Left, Right, Middle };

// One callback message as Explorer posts it to the icon's window.
struct TrayCallbackMessage {
	quint64 wParam = 0;
	qint64 lParam = 0;
	bool operator==(const TrayCallbackMessage&) const = default;
};

// Explorer's sequence for a click (pure; self-tested):
//   version 0-3: wParam = uID, lParam = mouse message;
//   version 4:   wParam = MAKEWPARAM(x, y) (anchor), lParam = MAKELPARAM(message, uID).
// WM_MOUSEMOVE, the button down/up, then WM_CONTEXTMENU (right) or NIN_SELECT (left) for
// version >= 3.
QList<TrayCallbackMessage> trayCallbackMessages(quint32 version, quint32 uid, TrayButton button, QPoint at);

// Menu item text for display: mnemonics stripped ("&Open" -> "Open", "&&" -> "&"), the
// accelerator column after '\t' dropped, trimmed (pure; self-tested).
QString trayMenuText(const QString& raw);

struct TrayMenuNode {
	QString text;
	quint32 id = 0;
	bool separator = false;
	bool enabled = true;
	bool checked = false;
	bool radio = false;     // MFT_RADIOCHECK
	bool ownerDraw = false; // MFT_OWNERDRAW / MFT_BITMAP: no readable text
	bool submenu = false;
	QList<TrayMenuNode> children;
	bool operator==(const TrayMenuNode&) const = default;
};

// Re-finds an item in a freshly read level: `index` when its text still matches, else the first
// item with `text` (an entry added above it), else -1 (pure; self-tested).
int trayMenuLocate(const QList<TrayMenuNode>& level, int index, const QString& text);

struct TrayMenuTarget {
	quintptr hwnd = 0; // the icon's callback window
	quint32 uid = 0;
	quint32 callback = 0;
	quint32 version = 0;
	QPoint at; // anchor (physical screen pixels)
};

struct TrayMenuJob {
	enum Mode : quint8 {
		Parse,    // open invisibly, read the tree, cancel
		Activate, // open invisibly, select `path`, press Enter
		Show,     // the app's own menu, visible (foreground first)
	};
	Mode mode = Parse;
	TrayMenuTarget target;
	QList<int> path;      // Activate: item index per level
	QStringList texts;    // Activate: item text per level (re-located when positions moved)
	quint32 commandId = 0; // Activate: WM_COMMAND fallback
	bool foreground = true; // Activate/Show: put the app's window in front first
	// Parse: let the app take the foreground while it opens its menu. Electron / Chromium tray
	// icons (Electron_NotifyIconHostWindow, Chrome_StatusTrayWindow) always get it: they call
	// SetForegroundWindow(their hidden window) first and open no menu at all when Windows refuses
	// it. Other apps get it on the second try after "no menu opened".
	bool grantForeground = false;
	// To find the menu window. Generous: some apps post themselves a message first or build the
	// menu on a busy thread, and a menu that misses this is only cancelled, never read.
	int timeoutMs = 900;
	int delayMs = 0;        // before the click (lets the shell's own popup close and release capture)
	int uiaBudgetMs = 1800; // custom-drawn menus: time to read (or run) the items through UI Automation
	bool testForceCommand = false; // self-test: skip navigation, use the WM_COMMAND fallback
};

struct TrayMenuResult {
	bool ok = false;
	bool nativeMenu = false;   // a #32768 menu window appeared
	bool customWindow = false; // another window of the app appeared instead (custom-drawn menu)
	bool viaCommand = false;   // Activate used the WM_COMMAND fallback
	bool late = false;         // the menu appeared after the timeout (caught and cancelled)
	bool viaUia = false;       // read / run through UI Automation (custom-drawn menu)
	bool foregroundGranted = false; // Parse: the app was allowed to take the foreground
	QString detail;
	QList<TrayMenuNode> items;
	int elapsedMs = 0;
};

class TrayMenuEngine {
public:
	static TrayMenuEngine& instance();

	// Queued on the engine thread; `done` runs on the engine thread (marshal to the GUI yourself).
	void submit(TrayMenuJob job, std::function<void(TrayMenuResult)> done);
	// Blocks the caller until the job ran (self-test). Never call it from the thread that owns
	// the target window.
	TrayMenuResult run(const TrayMenuJob& job, int waitMs = 6000);
	// Menus and popups currently hidden by a session (0 between sessions).
	[[nodiscard]] int hiddenMenus() const;
	// Watchdog activations so far (self-test).
	[[nodiscard]] int watchdogFires() const;
	void shutdown();

private:
	TrayMenuEngine();
	void start();
	unsigned long threadId = 0;
	void* readyEvent = nullptr;
};

// QMLHOST_TRAY_NATIVE_FALLBACK=1: the shell may show an app's own menu visibly (right click,
// display(), an "App menu" entry). Off by default: the menu only ever appears in the shell.
bool trayNativeFallback();

// Tray icon windows whose app opens its menu only after its own SetForegroundWindow succeeded
// (Electron's NotifyIconHost, Chromium's status tray): pure on the class name (self-tested).
bool trayIconNeedsForeground(const QString& windowClass);

// --self-test checks: message encoding, text, locate, and parse/activate against an in-process
// test window that runs TrackPopupMenu (no other app is touched).
void runTrayMenuSelfTests(const std::function<void(const QString&, bool, const QString&)>& check);

} // namespace qmlhost::desktop
