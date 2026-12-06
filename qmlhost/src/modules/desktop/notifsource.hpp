#pragma once
// Read-only mirror of Windows toast notifications for Quickshell.Services.Notifications.
//
// Sources, in order:
//  1. Windows.UI.Notifications.Management.UserNotificationListener, when GetAccessStatus() is
//     Allowed (needs package identity plus user consent; an unpackaged QmlHost normally fails
//     here, which is handled and logged once);
//  2. %LOCALAPPDATA%\Microsoft\Windows\Notifications\wpndatabase.db opened read-only
//     (file:...?mode=ro, SQLITE_OPEN_READONLY) through winsqlite3.dll loaded from System32 at
//     runtime, polled every 2 s on a worker thread; same query and payload parsing as
//     panels\NotificationHistory.cs.
// New rows emit arrived(); rows that disappear (dismissed in Windows) emit removed().
// Nothing is ever written: dismissing in QML only affects QmlHost's own model.

#include <qdatetime.h>
#include <qlist.h>
#include <qobject.h>
#include <qstring.h>
#include <qvariant.h>

class QThread;
class QTimer;

namespace qmlhost::desktop {

struct NotificationRecord {
	qint64 order = 0;     // source order (database "Order"; listener id)
	quint32 id = 0;
	QString aumid;
	QString appName;
	QString appIcon;      // file URL or ""
	QString summary;
	QString body;
	QString image;        // file URL or ""
	QDateTime time;
	int urgency = 1;      // NotificationUrgency: 0 low, 1 normal, 2 critical
	qreal expireTimeout = 5;
	QList<QPair<QString, QString>> actions; // identifier (arguments), text
	QVariantMap hints;
};

class NotificationSource: public QObject {
	Q_OBJECT;

public:
	static NotificationSource* instance();

	[[nodiscard]] QString mode() const { return this->mMode; }     // fake | listener | database | unavailable | starting
	[[nodiscard]] QString status() const { return this->mStatus; }
	[[nodiscard]] bool ready() const { return this->mReady; }      // the first read finished
	[[nodiscard]] const QList<NotificationRecord>& records() const { return this->mRecords; } // oldest first
	[[nodiscard]] qint64 latestOrder() const;

	// Synchronous one-shot read (self-test): fills `count` and returns the status line.
	static bool probeDatabase(int* count, QString* status);
	// Toast XML -> visible text lines (attribution text skipped), as NotificationHistory.cs.
	static QStringList payloadText(const QString& xml);

signals:
	void arrived(const qmlhost::desktop::NotificationRecord& record);
	void removed(qint64 order);
	void readyChanged();
	void statusChanged();

private:
	explicit NotificationSource(QObject* parent = nullptr);

public:
	// Worker results, applied on the GUI thread.
	void applyRead(const QList<NotificationRecord>& added, const QList<qint64>& present, const QString& mode, const QString& status);

private:
	QString mMode = "starting";
	QString mStatus = "notifications starting";
	bool mReady = false;
	QList<NotificationRecord> mRecords;
	QThread* thread = nullptr;
};

} // namespace qmlhost::desktop

Q_DECLARE_METATYPE(qmlhost::desktop::NotificationRecord);
