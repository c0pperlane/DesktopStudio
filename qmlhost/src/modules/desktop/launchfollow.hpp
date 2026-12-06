#pragma once
// LaunchFollow: Hyprland-like "the app opens where you are" for single-instance apps.
//
// Windows switches to another virtual desktop when an app activates a window that lives there
// (Spotify hidden in the tray on desktop 1, launched again from desktop 3). Hyprland instead shows
// the app on the current workspace. When the user launches an app (the shell's launcher /
// DesktopEntry.execute -> xdg-open shell:AppsFolder\..., Hyprland `exec`, a command through
// ds-shim, or a left click on its tray icon), a launch intent is recorded: the app (exe names /
// AUMID), the current workspace and the time. Then:
//   - before the app reacts, its hidden top-level windows on other desktops are moved to the
//     current one (no switch at all when that works);
//   - for 5 s, when a window of that app becomes the foreground window on another desktop (or
//     Windows switched desktops for it), the window is moved to the user's desktop, the desktop
//     is switched back and the window focused. One pull per intent.
// Never for other activations: Alt+Tab / Win+Tab / taskbar (Alt or Win held), notifications,
// apps that were not launched. A workspace switch by the shell (Hyprland dispatch) drops intents.
// Off with QMLHOST_LAUNCH_FOLLOW=0. Decisions: launchfollowlogic.hpp.

#include <qobject.h>
#include <qstring.h>
#include <qstringlist.h>
#include <qtimer.h>

#include "launchfollowlogic.hpp"

namespace qmlhost::desktop {

class DesktopModel;

class LaunchFollow: public QObject {
	Q_OBJECT;

public:
	static LaunchFollow* instance();

	// AppsFolder / entry id / exe name -> app (set by the app catalog).
	static void setCatalog(launchfollow::Catalog catalog);
	static launchfollow::AppId lookup(const QString& name);

	// Thread-safe. A command line that may be an app launch (Process / execDetached through the
	// command resolver, ds-shim handlers, Hyprland exec with plainIsLaunch).
	static void noteCommand(
	    const QString& program,
	    const QStringList& args,
	    const QString& source,
	    bool plainIsLaunch = false,
	    int explicitWorkspace = 0,
	    bool silent = false
	);
	// Thread-safe. A tray icon of `exePath` was clicked.
	static void noteTrayClick(const QString& exePath);
	// The shell switched workspaces itself: pending intents are not about it any more.
	static void cancel();

	// DesktopModel::initLive (run mode only).
	void attach(DesktopModel* model);

private:
	explicit LaunchFollow(QObject* parent = nullptr);
	void note(const launchfollow::AppId& app, const QString& source, int capturedWorkspace, bool silent);
	void prePull();
	void check();
	bool inspectWindow(quintptr hwndRaw, bool fromWindowAdded);
	void schedule();

	DesktopModel* model = nullptr;
	launchfollow::Intent intent;
	bool pending = false;
	QTimer poll;
	QTimer soon;
	bool enabled = true;
};

} // namespace qmlhost::desktop
