#include "pam.hpp"

#include <thread>
#include <utility>
#include <vector>

#include <windows.h>

#include <qcoreapplication.h>
#include <qdir.h>
#include <qfile.h>
#include <qfileinfo.h>
#include <qguiapplication.h>
#include <qloggingcategory.h>
#include <qqmlcontext.h>
#include <qqmlengine.h>
#include <qregularexpression.h>
#include <qurl.h>
#include <qwindow.h>

#include "modules/support/sessionlock.hpp"
#include "pamauth.hpp"

Q_LOGGING_CATEGORY(logPam, "qmlhost.pam.context", QtInfoMsg);

namespace qmlhost::pam {

// ---- enums -----------------------------------------------------------------------------------
QString PamError::toString(PamError::Enum value) {
	switch (value) {
	case StartFailed: return QStringLiteral("Failed to start the PAM session");
	case TryAuthFailed: return QStringLiteral("Failed to try authenticating");
	case InternalError: return QStringLiteral("Internal error occurred");
	default: return QStringLiteral("Invalid error");
	}
}

QString PamResult::toString(PamResult::Enum value) {
	switch (value) {
	case Success: return QStringLiteral("Success");
	case Failed: return QStringLiteral("Failed");
	case Error: return QStringLiteral("Error occurred while authenticating");
	case MaxTries: return QStringLiteral("The authentication method has no more attempts available");
	default: return QStringLiteral("Invalid result");
	}
}

namespace {

enum Outcome : int { OSuccess, OFailed, OLocked, ODisabled, OError, OHelloUnavailable, OHelloCanceled, OHelloRetries };

std::atomic<int> gHelloKnown {-1}; // -1 unknown, 0 no, 1 yes (refreshed at every start)

// Runs `work` on a fresh worker thread, then `done(result)` on the GUI thread if `guard` lives.
template <typename Work, typename Done>
void runAsync(QPointer<QObject> guard, std::shared_ptr<std::atomic<bool>> cancelled, Work work, Done done) {
	std::thread([guard = std::move(guard), cancelled = std::move(cancelled), work = std::move(work),
	             done = std::move(done)]() mutable {
		auto result = work();
		auto* app = QCoreApplication::instance();
		if (app == nullptr) return;
		QMetaObject::invokeMethod(app, [guard, cancelled, done, result]() {
			if (guard && !cancelled->load()) done(result);
		}, Qt::QueuedConnection);
	}).detach();
}

void refreshHelloAvailability() {
	auto b = backend();
	std::thread([b] { gHelloKnown = b->helloAvailable() ? 1 : 0; }).detach();
}

quintptr ownerWindow() {
	if (auto h = sessionLockOwnerWindow()) return h;
	if (auto* w = QGuiApplication::focusWindow()) return static_cast<quintptr>(w->winId());
	return 0;
}

QString effectiveUser(const QString& user) { return user.isEmpty() ? currentUserName() : user; }

} // namespace

// ---- conversation ------------------------------------------------------------------------------
PamConversation::Method PamConversation::methodFor(const QString& configDirectory, const QString& config) {
	static const QRegularExpression bio(R"(pam_(fprintd|howdy|visage|face)[\w-]*\.so)");
	static const QRegularExpression bioName(R"(fprint|howdy|visage|face|hello|biometric)", QRegularExpression::CaseInsensitiveOption);
	QFile f(QDir(configDirectory).filePath(config));
	if (!configDirectory.isEmpty() && f.open(QFile::ReadOnly)) {
		auto text = QString::fromUtf8(f.read(64 * 1024));
		bool hasBio = false;
		bool hasPassword = false;
		for (const auto& line: text.split('\n')) {
			auto l = line.trimmed();
			if (l.startsWith('#') || !l.startsWith("auth")) continue;
			if (bio.match(l).hasMatch()) hasBio = true;
			if (l.contains("pam_unix") || l.contains("pam_systemd_home") || l.contains("pam_sss") || l.contains("include")
			    || l.contains("substack"))
			{
				hasPassword = true;
			}
		}
		if (hasBio && !hasPassword) return Method::Hello;
		if (hasPassword) return Method::Password;
	}
	return bioName.match(config).hasMatch() ? Method::Hello : Method::Password;
}

PamConversation::PamConversation(Method method, QString user, QObject* parent)
    : QObject(parent)
    , method(method)
    , user(std::move(user)) {}

PamConversation::~PamConversation() {
	this->cancelled->store(true);
	if (this->busy && this->method == Method::Hello) backend()->cancelHello();
	this->setPaused(false);
}

void PamConversation::setPaused(bool p) {
	if (p == this->paused) return;
	this->paused = p;
	sessionLockPauseGuard(p);
}

void PamConversation::start() {
	refreshHelloAvailability();
	QPointer<PamConversation> self(this);
	QMetaObject::invokeMethod(this, [self] {
		if (!self) return;
		if (self->method == Method::Hello) {
			self->runHello(false);
			return;
		}
		auto left = lockoutRemainingMs(effectiveUser(self->user));
		if (left > 0) {
			// pam_faillock preauth: refuse without asking.
			emit self->message(QString("Too many failed attempts. Try again in %1 s.").arg((left + 999) / 1000), true, false, false);
			if (self) emit self->completed(PamResult::Failed);
			return;
		}
		self->awaiting = true;
		emit self->message(QStringLiteral("Password: "), false, true, false);
	}, Qt::QueuedConnection);
}

void PamConversation::respond(const QString& response) {
	if (!this->awaiting || this->busy) return;
	this->awaiting = false;
	this->busy = true;

	if (response.isEmpty()) {
		// Empty password: Windows Hello when it is set up (PIN-only accounts), else a normal
		// check of the empty password.
		auto b = backend();
		runAsync(this, this->cancelled, [b] { return b->helloAvailable(); }, [this](bool available) {
			gHelloKnown = available ? 1 : 0;
			if (available) this->runHello(true);
			else {
				auto user = this->user;
				auto b = backend();
				runAsync(this, this->cancelled, [b, user] {
					wchar_t empty[1] = {0};
					return static_cast<int>(b->checkPassword(user, empty).outcome);
				}, [this](int o) { this->finishPassword(o, false); });
			}
		});
		return;
	}

	// The password only lives in this buffer (zeroed after the check). The QML string itself
	// belongs to the JS engine.
	auto buffer = std::make_shared<std::vector<wchar_t>>(static_cast<size_t>(response.size()) + 1, L'\0');
	response.toWCharArray(buffer->data());
	auto user = this->user;
	auto b = backend();
	auto delay = policy().failDelayMs;
	runAsync(this, this->cancelled, [b, user, buffer, delay] {
		auto r = b->checkPassword(user, buffer->data());
		SecureZeroMemory(buffer->data(), buffer->size() * sizeof(wchar_t));
		if (!r.note.isEmpty()) qCInfo(logPam).noquote() << "password check" << r.note; // no secrets
		if (r.outcome == PwOutcome::Failed && delay > 0) std::this_thread::sleep_for(std::chrono::milliseconds(delay));
		switch (r.outcome) {
		case PwOutcome::Success: return static_cast<int>(OSuccess);
		case PwOutcome::Failed: return static_cast<int>(OFailed);
		case PwOutcome::LockedOut: return static_cast<int>(OLocked);
		case PwOutcome::Disabled: return static_cast<int>(ODisabled);
		case PwOutcome::Error:
		default: return static_cast<int>(OError);
		}
	}, [this](int o) { this->finishPassword(o, true); });
}

void PamConversation::finishPassword(int outcome, bool helloHint) {
	this->busy = false;
	auto user = effectiveUser(this->user);
	QPointer<PamConversation> self(this);
	switch (outcome) {
	case OSuccess:
		recordSuccess(user);
		emit this->completed(PamResult::Success);
		return;
	case OFailed: {
		recordFailure(user);
		auto left = lockoutRemainingMs(user);
		if (left > 0) {
			emit this->message(QString("Too many failed attempts. Try again in %1 s.").arg((left + 999) / 1000), true, false, false);
		} else if (helloHint && gHelloKnown.load() == 1) {
			emit this->message(QStringLiteral("Incorrect password. Press Enter on an empty field to use Windows Hello (PIN, face or fingerprint)."), true, false, false);
		}
		if (self) emit self->completed(PamResult::Failed);
		return;
	}
	case OLocked:
		emit this->message(QStringLiteral("This Windows account is locked out. Wait and try again, or use Windows Hello."), true, false, false);
		if (self) emit self->completed(PamResult::Failed);
		return;
	case ODisabled:
		emit this->message(QStringLiteral("This Windows account is disabled or expired."), true, false, false);
		if (self) emit self->completed(PamResult::Failed);
		return;
	case OError:
	default: emit this->error(PamError::TryAuthFailed); return;
	}
}

void PamConversation::runHello(bool fromPassword) {
	this->busy = true;
	QPointer<PamConversation> self(this);
	emit this->message(QStringLiteral("Verify your identity with Windows Hello"), false, false, false);
	if (!self) return;
	this->setPaused(true);
	auto b = backend();
	auto owner = ownerWindow();
	runAsync(this, this->cancelled, [b, owner] {
		if (!b->helloAvailable()) return HelloOutcome::Unavailable;
		return b->hello(owner, QStringLiteral("Unlock the QML shell"));
	}, [this, fromPassword](HelloOutcome o) {
		this->busy = false;
		this->setPaused(false);
		QPointer<PamConversation> self(this);
		switch (o) {
		case HelloOutcome::Success: emit this->completed(PamResult::Success); return;
		case HelloOutcome::Canceled:
		case HelloOutcome::Failed: emit this->completed(PamResult::Failed); return;
		case HelloOutcome::RetriesExhausted: emit this->completed(PamResult::MaxTries); return;
		case HelloOutcome::Unavailable:
			if (fromPassword) {
				emit this->message(QStringLiteral("Windows Hello is not set up. Enter your password."), true, false, false);
				if (self) emit self->completed(PamResult::Failed);
			} else {
				emit this->error(PamError::StartFailed);
			}
			return;
		case HelloOutcome::Error:
		default: emit this->error(PamError::TryAuthFailed); return;
		}
	});
}

// ---- context (upstream qml.cpp, Windows paths) ---------------------------------------------------
void PamContext::componentComplete() {
	this->postInit = true;
	if (this->mTargetActive) this->startConversation();
}

void PamContext::startConversation() {
	if (!this->postInit || this->conversation != nullptr) return;

	auto method = PamConversation::methodFor(this->mConfigDirectory, this->mConfig);
	this->conversation = new PamConversation(method, this->mUser, this);
	QObject::connect(this->conversation, &PamConversation::completed, this, &PamContext::onCompleted);
	QObject::connect(this->conversation, &PamConversation::error, this, &PamContext::onError);
	QObject::connect(this->conversation, &PamConversation::message, this, &PamContext::onMessage);
	emit this->activeChanged();
	this->conversation->start();
}

void PamContext::abortConversation() {
	if (this->conversation == nullptr) return;
	this->mTargetActive = false;

	QObject::disconnect(this->conversation, nullptr, this, nullptr);
	this->conversation->deleteLater();
	this->conversation = nullptr;
	emit this->activeChanged();

	if (!this->mMessage.isEmpty()) {
		this->mMessage.clear();
		emit this->messageChanged();
	}
	if (this->mMessageIsError) {
		this->mMessageIsError = false;
		emit this->messageIsErrorChanged();
	}
	if (this->mIsResponseRequired) {
		this->mIsResponseRequired = false;
		emit this->responseRequiredChanged();
	}
}

void PamContext::respond(const QString& response) {
	if (this->isActive() && this->mIsResponseRequired) {
		this->conversation->respond(response);
	} else {
		qWarning() << "PamContext response was ignored as this context does not require one.";
	}
}

bool PamContext::start() {
	this->setActive(true);
	return this->isActive();
}

void PamContext::abort() { this->setActive(false); }

bool PamContext::isActive() const { return this->conversation != nullptr; }

void PamContext::setActive(bool active) {
	if (active == this->mTargetActive) return;
	this->mTargetActive = active;
	if (active) this->startConversation();
	else this->abortConversation();
}

void PamContext::setConfig(QString config) {
	if (config == this->mConfig) return;
	if (this->isActive()) {
		qCritical() << "Cannot set config on PamContext while it is active.";
		return;
	}
	this->mConfig = std::move(config);
	emit this->configChanged();
}

void PamContext::setConfigDirectory(QString configDirectory) {
	if (configDirectory == this->mConfigDirectory) return;
	if (this->isActive()) {
		qCritical() << "Cannot set configDirectory on PamContext while it is active.";
		return;
	}
	// Upstream resolves relative paths against the declaring file. "D:/x" is absolute here (a
	// QUrl would read "D:" as a scheme); "/etc/pam.d" stays as written.
	if (!QDir::isAbsolutePath(configDirectory) && !configDirectory.startsWith('/')) {
		if (auto* context = QQmlEngine::contextForObject(this)) {
			auto url = context->resolvedUrl(QUrl(configDirectory));
			if (url.isLocalFile()) configDirectory = url.toLocalFile();
		}
	} else if (configDirectory.startsWith("file:")) {
		configDirectory = QUrl(configDirectory).toLocalFile();
	}
	this->mConfigDirectory = std::move(configDirectory);
	emit this->configDirectoryChanged();
}

void PamContext::setUser(QString user) {
	if (user == this->mUser) return;
	if (this->isActive()) {
		qCritical() << "Cannot set user on PamContext while it is active.";
		return;
	}
	this->mUser = std::move(user);
	emit this->userChanged();
}

void PamContext::onCompleted(PamResult::Enum result) {
	this->abortConversation();
	emit this->completed(result);
}

void PamContext::onError(PamError::Enum error) {
	this->abortConversation();
	emit this->error(error);
	emit this->completed(PamResult::Error);
}

void PamContext::onMessage(QString message, bool isError, bool responseRequired, bool responseVisible) {
	if (message != this->mMessage) {
		this->mMessage = std::move(message);
		emit this->messageChanged();
	}
	if (isError != this->mMessageIsError) {
		this->mMessageIsError = isError;
		emit this->messageIsErrorChanged();
	}
	if (responseVisible != this->mIsResponseVisible) {
		this->mIsResponseVisible = responseVisible;
		emit this->responseVisibleChanged();
	}
	if (responseRequired != this->mIsResponseRequired) {
		this->mIsResponseRequired = responseRequired;
		emit this->responseRequiredChanged();
	}
	emit this->pamMessage();
}

} // namespace qmlhost::pam
