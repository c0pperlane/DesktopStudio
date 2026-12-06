#include "notifications.hpp"

#include <algorithm>

#include "modules/desktop/common.hpp"

namespace qmlhost::notifications {

using desktop::NotificationRecord;
using desktop::NotificationSource;

QString NotificationUrgency::toString(NotificationUrgency::Enum value) {
	switch (value) {
	case Low: return "Low";
	case Critical: return "Critical";
	case Normal:
	default: return "Normal";
	}
}

QString NotificationCloseReason::toString(NotificationCloseReason::Enum value) {
	switch (value) {
	case Expired: return "Expired";
	case Dismissed: return "Dismissed";
	case CloseRequested: return "CloseRequested";
	default: return "Unknown";
	}
}

// ---- action -------------------------------------------------------------------------------
NotificationAction::NotificationAction(QString identifier, QString text, Notification* notification)
    : QObject(notification), mIdentifier(std::move(identifier)), mText(std::move(text)), notification(notification) {}

void NotificationAction::invoke() {
	desktop::logOnce(
	    "notif-action",
	    "NotificationAction.invoke: Windows toast actions cannot be invoked from a mirror (use the toast in Windows' notification center)"
	);
	if (this->notification && !this->notification->resident()) this->notification->dismiss();
}

// ---- notification -------------------------------------------------------------------------
Notification::Notification(const NotificationRecord& record, bool lastGeneration, NotificationServer* server)
    : QObject(server), record(record), mLastGeneration(lastGeneration), server(server) {
	for (const auto& [id, text]: record.actions) this->mActions.append(new NotificationAction(id, text, this));
}

void Notification::setTracked(bool tracked) {
	if (tracked == this->mTracked || this->mClosed) return;
	if (tracked) {
		this->mTracked = true;
		if (this->server) this->server->track(this);
		emit this->trackedChanged();
	} else {
		this->close(NotificationCloseReason::Dismissed);
	}
}

void Notification::expire() { this->close(NotificationCloseReason::Expired); }
void Notification::dismiss() { this->close(NotificationCloseReason::Dismissed); }

void Notification::sendInlineReply(const QString& /*replyText*/) {
	desktop::logOnce("notif-reply", "Notification.sendInlineReply is not supported on Windows (ignored)");
}

void Notification::close(NotificationCloseReason::Enum reason) {
	if (this->mClosed) return;
	this->mClosed = true;
	bool wasTracked = this->mTracked;
	this->mTracked = false;
	if (this->server) this->server->untrack(this);
	if (wasTracked) emit this->trackedChanged();
	emit this->closed(reason);
	this->retainedDestroy();
}

// ---- server -------------------------------------------------------------------------------
void NotificationServer::componentComplete() {
	auto* src = NotificationSource::instance();
	QObject::connect(src, &NotificationSource::arrived, this, [this](const NotificationRecord& r) {
		if (this->started) this->deliver(r, false);
	});
	QObject::connect(src, &NotificationSource::removed, this, &NotificationServer::onRemoved);
	QObject::connect(src, &NotificationSource::statusChanged, this, &NotificationServer::sourceChanged);
	if (src->ready()) {
		// Deliver after the surrounding component tree finished loading (handlers are connected).
		QMetaObject::invokeMethod(this, &NotificationServer::start, Qt::QueuedConnection);
	} else {
		QObject::connect(src, &NotificationSource::readyChanged, this, &NotificationServer::start, Qt::SingleShotConnection);
	}
	desktop::logOnce("notif-server", "NotificationServer: read-only mirror of Windows notifications (" + src->status() + ")");
}

QString NotificationServer::source() const { return NotificationSource::instance()->mode(); }
QString NotificationServer::sourceStatus() const { return NotificationSource::instance()->status(); }

void NotificationServer::start() {
	if (this->started) return;
	this->started = true;
	auto* src = NotificationSource::instance();
	emit this->sourceChanged();
	if (src->mode() == "fake") {
		for (const auto& r: src->records()) this->deliver(r, false);
		return;
	}
	if (!this->mKeepOnReload) return;
	// Toasts already in Windows' notification center (newest 20), oldest first.
	const auto& all = src->records();
	auto from = std::max<qsizetype>(0, all.size() - 20);
	for (auto i = from; i < all.size(); i++) this->deliver(all[i], true);
}

void NotificationServer::deliver(const NotificationRecord& record, bool lastGeneration) {
	auto* n = new Notification(record, lastGeneration, this);
	emit this->notification(n);
	if (!n->isTracked()) n->close(NotificationCloseReason::Dismissed);
}

void NotificationServer::track(Notification* n) {
	if (this->mTracked.valueList().contains(n)) return;
	this->mTracked.insertObject(n);
	emit this->trackedNotificationsChanged();
}

void NotificationServer::untrack(Notification* n) {
	if (this->mTracked.removeObject(n)) emit this->trackedNotificationsChanged();
}

void NotificationServer::onRemoved(qint64 order) {
	for (auto* n: QList<Notification*>(this->mTracked.valueList()))
		if (n->order() == order) n->close(NotificationCloseReason::CloseRequested);
}

} // namespace qmlhost::notifications
