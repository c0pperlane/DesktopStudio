#pragma once
// `QmlHostCore --notify-send [options] <summary> [body]`: a notify-send(1) equivalent that shows a
// Windows toast through ToastNotificationManager. Toasts need an AppUserModelID that Windows knows:
// QMLHOST_TOAST_AUMID when set, else "DesktopStudio.QmlHost" when registered under
// HKCU\Software\Classes\AppUserModelId\DesktopStudio.QmlHost. Without one the notification is only
// logged (stderr) and the exit code is still 0, so scripts calling notify-send keep working.
//
// Options (libnotify spelling): -u/--urgency low|normal|critical, -t/--expire-time <ms>,
// -a/--app-name <name>, -i/--icon <path>, -c/--category <c>, -h/--hint <type:name:value>,
// -p/--print-id, -r/--replace-id <id>, -A/--action [name=]text, -e/--transient, -w/--wait (ignored),
// --help. `--opt=value` forms are accepted.

#include <qstring.h>
#include <qstringlist.h>

namespace qmlhost::desktop {

struct NotifySendArgs {
	QString summary;
	QString body;
	QString urgency = "normal";
	int expireMs = -1;
	QString appName;
	QString icon;
	QString category;
	QStringList hints;
	QStringList actions;
	bool printId = false;
	quint32 replaceId = 0;
	bool transient = false;
	bool help = false;
};

bool parseNotifySend(const QStringList& args, NotifySendArgs& out, QString* error);
// Toast XML for the parsed arguments (escaped).
QString notifySendToastXml(const NotifySendArgs& args);
// Registered toast AUMID, or "" when none is available.
QString toastAumid();
int notifySendMain(const QStringList& args);

} // namespace qmlhost::desktop
