#pragma once
// Desktop Studio tray feed client for Quickshell.Services.SystemTray.
//
// DesktopStudioTray.dll (runtime\tray_hook.cpp, injected into Explorer by Desktop Studio's runtime)
// forwards every Shell_NotifyIcon change as WM_COPYDATA (dwData 0x31465344, TrayFeedRecord) to
// every message-only window of class "DesktopStudio.TrayFeed.1" (up to 8). We own one such window
// on a private thread (Explorer sends with a 150 ms timeout, so the GUI thread must not be the
// receiver), copy each record and its HICON there, and hand the result to the GUI thread.
// A replay of all known icons is requested by posting "DesktopStudio.TrayHook.Replay.1" to
// Shell_TrayWnd. Clicks are delivered like runtime\tray_feed.hpp trayDeliverClick: the app's own
// callback message is posted to its window (a right click first puts the app's window in front,
// as Explorer does, so its native menu opens and closes properly).
//
// Without the hook (Desktop Studio's runtime never ran this session) no records arrive and the
// item list stays empty; status() says "tray feed unavailable (Desktop Studio runtime not running)".

#include <qimage.h>
#include <qlist.h>
#include <qobject.h>
#include <qpoint.h>
#include <qstring.h>
#include <qstringlist.h>
#include <qtimer.h>

#include <functional>

#include "traymenu.hpp"

namespace qmlhost::desktop {

struct TrayIconData {
	QString key; // "{guid}" or "<hwnd>:<uid>"
	quint32 hwnd = 0;
	quint32 uid = 0;
	QString guid;
	bool hasGuid = false;
	quint32 callback = 0;
	quint32 version = 0;
	quint32 state = 0; // NIS_HIDDEN = 1
	QString tip;
	QString exePath;
	quint32 pid = 0; // owner process of hwnd when the record arrived (0 unknown)
	QImage icon;
	quint64 iconSerial = 0;
};

// szTip of an icon split the way SystemTrayItem shows it (pure; self-tested).
struct TrayTooltip {
	QString title;       // first tooltip line, else the exe base name
	QString tipTitle;    // first tooltip line ("" when the app set no tooltip)
	QString description; // remaining lines joined with '\n'
	QStringList lines;   // non-empty tooltip lines (at most 4), for the item's menu
};
TrayTooltip splitTrayTooltip(const QString& tip, const QString& exePath);

// SystemTrayItem.id base for an icon (pure; self-tested): the exe base name in lower case, else the
// GUID's first 8 hex digits. Desktop Studio's own icon is owned by Runtime.exe or, while the editor
// is open, Studio.exe (they hand it back and forth); both are "desktopstudio" when the exe sits in a
// Desktop Studio folder (Runtime.exe and Studio.exe side by side), so a shell's hidden-icon list and
// its per-item state follow the one app it is. `exists` checks a file path (QFileInfo::exists).
QString trayItemBaseId(const QString& exePath, const QString& guid, bool hasGuid, const std::function<bool(const QString&)>& exists);

// Identity and pruning of the feed's icon list (pure; self-tested). `alive` says whether a
// callback window still exists. Explorer drops the icon of an app that exited or crashed without
// NIM_DELETE silently, and the hook (runtime\tray_hook.cpp, older installs) kept replaying it, so
// every restart of such an app (Roblox, Spotify, Steam, Desktop Studio itself) added one more copy.
struct TrayFeedChange {
	QStringList removed;
	QString added;   // key of a new entry
	QString changed; // key of an entry updated in place
};
// Same icon: GUID when the record has one, else (hwnd, uID) — Shell_NotifyIcon's own rule.
bool trayFeedSameIcon(const TrayIconData& a, const TrayIconData& b);
// op 0 update / 1 delete. An update for a dead window removes the entry instead; an update for a
// GUID icon from a new window keeps its key (the app restarted); a non-GUID add from the same
// process, uID and callback as an entry on another window replaces that entry (re-added after
// TaskbarCreated or a restart). Dead entries are pruned along the way.
TrayFeedChange trayFeedApply(
    QList<TrayIconData>& items,
    quint32 op,
    TrayIconData data,
    const std::function<bool(quint32)>& alive
);
QStringList trayFeedPrune(QList<TrayIconData>& items, const std::function<bool(quint32)>& alive);

class TrayFeedBackend: public QObject {
	Q_OBJECT;

public:
	enum class Click : quint8 { Left, Right, Middle };

	// Starts the feed thread and window on first use (GUI thread). Not used under --fake-data.
	static TrayFeedBackend* instance();

	[[nodiscard]] bool windowCreated() const { return this->window != 0; }
	[[nodiscard]] bool hookActive() const;
	[[nodiscard]] bool available() const { return this->mAvailable; }
	[[nodiscard]] QString status() const { return this->mStatus; }
	[[nodiscard]] quint64 recordsReceived() const { return this->received; }
	[[nodiscard]] const QList<TrayIconData>& items() const { return this->mItems; }
	[[nodiscard]] const TrayIconData* item(const QString& key) const;

	// Asks the hook to resend every icon. False when the hook is not present.
	bool requestReplay();
	bool deliverClick(const QString& key, Click click, QPoint screenPos);
	// The icon's callback window/message/version for traymenu.hpp (false when unknown or gone).
	bool menuTarget(const QString& key, QPoint screenPos, TrayMenuTarget* out) const;

	// The feed window handle (self-test).
	[[nodiscard]] quintptr feedWindow() const { return this->window; }

signals:
	void itemAdded(const QString& key);
	void itemRemoved(const QString& key);
	void itemChanged(const QString& key);
	void statusChanged();

private:
	explicit TrayFeedBackend(QObject* parent = nullptr);
	void start();
	void setStatus(bool available, const QString& status);

public:
	// Called on the GUI thread with a copied record (op 0 update, 1 delete, 2 replay done).
	void apply(quint32 op, TrayIconData data);

private:
	quintptr window = 0;
	unsigned long threadId = 0;
	bool mAvailable = false;
	QString mStatus = "tray feed starting";
	quint64 received = 0;
	quint64 serials = 0;
	QList<TrayIconData> mItems;
	QTimer replayTimeout;
	QTimer pruneTimer;
	quintptr shellTray = 0;
	void prune();
};

} // namespace qmlhost::desktop
