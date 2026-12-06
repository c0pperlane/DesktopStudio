#pragma once
// Quickshell.Services.Notifications on Windows: a read-only mirror of Windows toasts
// (desktop/notifsource.hpp: UserNotificationListener when allowed, else wpndatabase.db).
//
// Windows has one notification server (the shell), so QmlHost cannot *be* the server:
//  - NotificationServer accepts every upstream property (capability hints are kept but have no
//    effect) and emits notification(n) for every toast that arrives while it runs;
//  - with keepOnReload (default true) the toasts already in Windows' notification center when the
//    server starts are emitted too, with lastGeneration = true (configs that persist their own
//    history set keepOnReload: false and only see new toasts);
//  - dismiss()/expire()/tracked = false only remove the notification from QmlHost's model; the
//    toast stays in Windows' notification center. A toast removed in Windows closes the mirror with
//    NotificationCloseReason.CloseRequested;
//  - actions are listed (text from the toast XML) but invoke() cannot run them (logged once);
//    inline replies are unsupported.
// Extra (not upstream): Notification.time, the arrival time.

#include <qdatetime.h>
#include <qlist.h>
#include <qobject.h>
#include <qpointer.h>
#include <qqmlintegration.h>
#include <qqmlparserstatus.h>
#include <qstring.h>
#include <qvariant.h>

#include "core/model.hpp"
#include "core/retainable.hpp"
#include "modules/desktop/notifsource.hpp"

namespace qmlhost::notifications {

class NotificationServer;
class Notification;

class NotificationUrgency: public QObject {
	Q_OBJECT;
	QML_ELEMENT;
	QML_SINGLETON;

public:
	enum Enum : quint8 { Low = 0, Normal = 1, Critical = 2 };
	Q_ENUM(Enum);
	Q_INVOKABLE static QString toString(qmlhost::notifications::NotificationUrgency::Enum value);
};

class NotificationCloseReason: public QObject {
	Q_OBJECT;
	QML_ELEMENT;
	QML_SINGLETON;

public:
	enum Enum : quint8 { Expired = 1, Dismissed = 2, CloseRequested = 3 };
	Q_ENUM(Enum);
	Q_INVOKABLE static QString toString(qmlhost::notifications::NotificationCloseReason::Enum value);
};

class NotificationAction: public QObject {
	Q_OBJECT;
	QML_ELEMENT;
	QML_UNCREATABLE("NotificationActions can only be acquired from Notifications");
	Q_PROPERTY(QString identifier READ identifier CONSTANT);
	Q_PROPERTY(QString text READ text NOTIFY textChanged);

public:
	NotificationAction(QString identifier, QString text, Notification* notification);
	[[nodiscard]] QString identifier() const { return this->mIdentifier; }
	[[nodiscard]] QString text() const { return this->mText; }
	Q_INVOKABLE void invoke();

signals:
	void textChanged();

private:
	QString mIdentifier;
	QString mText;
	QPointer<Notification> notification;
};

class Notification: public QObject, public Retainable {
	Q_OBJECT;
	QML_ELEMENT;
	QML_UNCREATABLE("Notifications must be acquired from a NotificationServer");
	Q_PROPERTY(quint32 id READ id CONSTANT);
	Q_PROPERTY(bool tracked READ isTracked WRITE setTracked NOTIFY trackedChanged);
	Q_PROPERTY(bool lastGeneration READ isLastGeneration CONSTANT);
	Q_PROPERTY(qreal expireTimeout READ expireTimeout NOTIFY expireTimeoutChanged);
	Q_PROPERTY(QString appName READ appName NOTIFY appNameChanged);
	Q_PROPERTY(QString appIcon READ appIcon NOTIFY appIconChanged);
	Q_PROPERTY(QString summary READ summary NOTIFY summaryChanged);
	Q_PROPERTY(QString body READ body NOTIFY bodyChanged);
	Q_PROPERTY(qmlhost::notifications::NotificationUrgency::Enum urgency READ urgency NOTIFY urgencyChanged);
	Q_PROPERTY(QList<qmlhost::notifications::NotificationAction*> actions READ actions NOTIFY actionsChanged);
	Q_PROPERTY(bool hasActionIcons READ hasActionIcons NOTIFY hasActionIconsChanged);
	Q_PROPERTY(bool resident READ resident NOTIFY residentChanged);
	Q_PROPERTY(bool transient READ isTransient NOTIFY transientChanged);
	Q_PROPERTY(QString desktopEntry READ desktopEntry NOTIFY desktopEntryChanged);
	Q_PROPERTY(QString image READ image NOTIFY imageChanged);
	Q_PROPERTY(bool hasInlineReply READ hasInlineReply NOTIFY hasInlineReplyChanged);
	Q_PROPERTY(QString inlineReplyPlaceholder READ inlineReplyPlaceholder NOTIFY inlineReplyPlaceholderChanged);
	Q_PROPERTY(QVariantMap hints READ hints NOTIFY hintsChanged);
	Q_PROPERTY(QDateTime time READ time CONSTANT);

public:
	Notification(const desktop::NotificationRecord& record, bool lastGeneration, NotificationServer* server);

	[[nodiscard]] quint32 id() const { return this->record.id; }
	[[nodiscard]] qint64 order() const { return this->record.order; }
	[[nodiscard]] bool isTracked() const { return this->mTracked; }
	void setTracked(bool tracked);
	[[nodiscard]] bool isLastGeneration() const { return this->mLastGeneration; }
	[[nodiscard]] qreal expireTimeout() const { return this->record.expireTimeout; }
	[[nodiscard]] QString appName() const { return this->record.appName; }
	[[nodiscard]] QString appIcon() const { return this->record.appIcon; }
	[[nodiscard]] QString summary() const { return this->record.summary; }
	[[nodiscard]] QString body() const { return this->record.body; }
	[[nodiscard]] NotificationUrgency::Enum urgency() const { return static_cast<NotificationUrgency::Enum>(this->record.urgency); }
	[[nodiscard]] QList<NotificationAction*> actions() const { return this->mActions; }
	[[nodiscard]] bool hasActionIcons() const { return false; }
	[[nodiscard]] bool resident() const { return false; }
	[[nodiscard]] bool isTransient() const { return false; }
	[[nodiscard]] QString desktopEntry() const { return {}; }
	[[nodiscard]] QString image() const { return this->record.image; }
	[[nodiscard]] bool hasInlineReply() const { return false; }
	[[nodiscard]] QString inlineReplyPlaceholder() const { return {}; }
	[[nodiscard]] QVariantMap hints() const { return this->record.hints; }
	[[nodiscard]] QDateTime time() const { return this->record.time; }

	Q_INVOKABLE void expire();
	Q_INVOKABLE void dismiss();
	Q_INVOKABLE void sendInlineReply(const QString& replyText);

	void close(NotificationCloseReason::Enum reason);

signals:
	void closed(qmlhost::notifications::NotificationCloseReason::Enum reason);
	void trackedChanged();
	void expireTimeoutChanged();
	void appNameChanged();
	void appIconChanged();
	void summaryChanged();
	void bodyChanged();
	void urgencyChanged();
	void actionsChanged();
	void hasActionIconsChanged();
	void residentChanged();
	void transientChanged();
	void desktopEntryChanged();
	void imageChanged();
	void hasInlineReplyChanged();
	void inlineReplyPlaceholderChanged();
	void hintsChanged();

private:
	desktop::NotificationRecord record;
	bool mLastGeneration = false;
	bool mTracked = false;
	bool mClosed = false;
	QList<NotificationAction*> mActions;
	QPointer<NotificationServer> server;
};

class NotificationServer: public QObject, public QQmlParserStatus {
	Q_OBJECT;
	Q_INTERFACES(QQmlParserStatus);
	QML_ELEMENT;
	Q_PROPERTY(bool keepOnReload MEMBER mKeepOnReload NOTIFY keepOnReloadChanged);
	Q_PROPERTY(bool persistenceSupported MEMBER mPersistenceSupported NOTIFY persistenceSupportedChanged);
	Q_PROPERTY(bool bodySupported MEMBER mBodySupported NOTIFY bodySupportedChanged);
	Q_PROPERTY(bool bodyMarkupSupported MEMBER mBodyMarkupSupported NOTIFY bodyMarkupSupportedChanged);
	Q_PROPERTY(bool bodyHyperlinksSupported MEMBER mBodyHyperlinksSupported NOTIFY bodyHyperlinksSupportedChanged);
	Q_PROPERTY(bool bodyImagesSupported MEMBER mBodyImagesSupported NOTIFY bodyImagesSupportedChanged);
	Q_PROPERTY(bool actionsSupported MEMBER mActionsSupported NOTIFY actionsSupportedChanged);
	Q_PROPERTY(bool actionIconsSupported MEMBER mActionIconsSupported NOTIFY actionIconsSupportedChanged);
	Q_PROPERTY(bool imageSupported MEMBER mImageSupported NOTIFY imageSupportedChanged);
	Q_PROPERTY(bool inlineReplySupported MEMBER mInlineReplySupported NOTIFY inlineReplySupportedChanged);
	Q_PROPERTY(UntypedObjectModel* trackedNotifications READ trackedNotifications NOTIFY trackedNotificationsChanged);
	Q_PROPERTY(QVector<QString> extraHints MEMBER mExtraHints NOTIFY extraHintsChanged);
	// Desktop Studio extras: where the mirror reads from ("listener", "database", "unavailable", "fake").
	Q_PROPERTY(QString source READ source NOTIFY sourceChanged);
	Q_PROPERTY(QString sourceStatus READ sourceStatus NOTIFY sourceChanged);

public:
	explicit NotificationServer(QObject* parent = nullptr): QObject(parent) {}

	void classBegin() override {}
	void componentComplete() override;

	[[nodiscard]] UntypedObjectModel* trackedNotifications() { return &this->mTracked; }
	[[nodiscard]] QString source() const;
	[[nodiscard]] QString sourceStatus() const;

	void track(Notification* n);
	void untrack(Notification* n);

signals:
	void notification(qmlhost::notifications::Notification* notification);
	void keepOnReloadChanged();
	void persistenceSupportedChanged();
	void bodySupportedChanged();
	void bodyMarkupSupportedChanged();
	void bodyHyperlinksSupportedChanged();
	void bodyImagesSupportedChanged();
	void actionsSupportedChanged();
	void actionIconsSupportedChanged();
	void imageSupportedChanged();
	void inlineReplySupportedChanged();
	void trackedNotificationsChanged();
	void extraHintsChanged();
	void sourceChanged();

private:
	void start();
	void deliver(const desktop::NotificationRecord& record, bool lastGeneration);
	void onRemoved(qint64 order);

	bool started = false;
	bool mKeepOnReload = true;
	bool mPersistenceSupported = false;
	bool mBodySupported = true;
	bool mBodyMarkupSupported = false;
	bool mBodyHyperlinksSupported = false;
	bool mBodyImagesSupported = false;
	bool mActionsSupported = false;
	bool mActionIconsSupported = false;
	bool mImageSupported = false;
	bool mInlineReplySupported = false;
	QVector<QString> mExtraHints;
	ObjectModel<Notification> mTracked {this};
};

} // namespace qmlhost::notifications
