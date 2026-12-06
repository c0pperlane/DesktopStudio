#pragma once
// Quickshell.Services.Pam on Windows (upstream src/services/pam/qml.hpp, conversation.hpp).
//
// PamContext keeps upstream's state machine exactly (active/start/abort/respond, message,
// messageIsError, responseRequired, responseVisible, pamMessage, completed, error). The
// "conversation" is answered by Windows instead of libpam:
//   password configs (anything else, e.g. caelestia's "passwd", end_4's default "login"):
//     message "Password: " with responseRequired, then respond(text) -> LogonUserW for the
//     user on a worker thread (pamauth.hpp). An EMPTY response uses Windows Hello instead
//     (PIN / face / fingerprint) when it is set up, so PIN-only accounts can unlock.
//     After a wrong password a hint is sent when Windows Hello is available.
//   biometric configs (a config file naming pam_fprintd / pam_howdy / pam_visage, or a config
//     name containing fprint, howdy, visage, face, hello or biometric): no prompt; the system
//     Windows Hello dialog opens at once, owned by the lock surface.
// Rate limit like pam_faillock + pam_faildelay: 1.5 s delay after each wrong password, and
// after 5 consecutive failures attempts are refused for 30 s (process-wide, per user).
// The config file is only read to pick the method; configDirectory need not exist (Linux
// paths such as /etc/pam.d are accepted).

#include <atomic>
#include <memory>

#include <qobject.h>
#include <qpointer.h>
#include <qqmlintegration.h>
#include <qqmlparserstatus.h>
#include <qstring.h>

namespace qmlhost::pam {

class PamResult: public QObject {
	Q_OBJECT;
	QML_ELEMENT;
	QML_SINGLETON;

public:
	enum Enum : quint8 {
		Success = 0,
		Failed = 1,
		Error = 2,
		MaxTries = 3,
	};
	Q_ENUM(Enum);

	Q_INVOKABLE static QString toString(qmlhost::pam::PamResult::Enum value);
};

class PamError: public QObject {
	Q_OBJECT;
	QML_ELEMENT;
	QML_SINGLETON;

public:
	enum Enum : quint8 {
		StartFailed = 1,
		TryAuthFailed = 2,
		InternalError = 3,
	};
	Q_ENUM(Enum);

	Q_INVOKABLE static QString toString(qmlhost::pam::PamError::Enum value);
};

// One authentication (upstream PamConversation; here answered by pamauth.hpp).
class PamConversation: public QObject {
	Q_OBJECT;

public:
	enum class Method { Password, Hello };

	PamConversation(Method method, QString user, QObject* parent = nullptr);
	~PamConversation() override;
	PamConversation(const PamConversation&) = delete;
	PamConversation& operator=(const PamConversation&) = delete;

	void start();
	void respond(const QString& response);

	// Picks the method for `config` in `configDirectory` (exposed for the self-test).
	static Method methodFor(const QString& configDirectory, const QString& config);

signals:
	void completed(qmlhost::pam::PamResult::Enum result);
	void error(qmlhost::pam::PamError::Enum error);
	void message(QString message, bool isError, bool responseRequired, bool responseVisible);

private:
	void runHello(bool fromPassword);
	void finishPassword(int outcome, bool helloHint);
	void setPaused(bool paused);

	Method method;
	QString user;
	bool awaiting = false;
	bool busy = false;
	bool paused = false;
	std::shared_ptr<std::atomic<bool>> cancelled = std::make_shared<std::atomic<bool>>(false);
};

class PamContext
    : public QObject
    , public QQmlParserStatus {
	Q_OBJECT;
	QML_ELEMENT;
	Q_INTERFACES(QQmlParserStatus);
	// clang-format off
	Q_PROPERTY(bool active READ isActive WRITE setActive NOTIFY activeChanged);
	Q_PROPERTY(QString config READ config WRITE setConfig NOTIFY configChanged);
	Q_PROPERTY(QString configDirectory READ configDirectory WRITE setConfigDirectory NOTIFY configDirectoryChanged);
	Q_PROPERTY(QString user READ user WRITE setUser NOTIFY userChanged);
	Q_PROPERTY(QString message READ message NOTIFY messageChanged);
	Q_PROPERTY(bool messageIsError READ messageIsError NOTIFY messageIsErrorChanged);
	Q_PROPERTY(bool responseRequired READ isResponseRequired NOTIFY responseRequiredChanged);
	Q_PROPERTY(bool responseVisible READ isResponseVisible NOTIFY responseVisibleChanged);
	// clang-format on

public:
	explicit PamContext(QObject* parent = nullptr): QObject(parent) {}

	void classBegin() override {}
	void componentComplete() override;

	void startConversation();
	void abortConversation();

	Q_INVOKABLE bool start();
	Q_INVOKABLE void abort();
	Q_INVOKABLE void respond(const QString& response);

	[[nodiscard]] bool isActive() const;
	void setActive(bool active);

	[[nodiscard]] QString config() const { return this->mConfig; }
	void setConfig(QString config);
	[[nodiscard]] QString configDirectory() const { return this->mConfigDirectory; }
	void setConfigDirectory(QString configDirectory);
	[[nodiscard]] QString user() const { return this->mUser; }
	void setUser(QString user);

	[[nodiscard]] QString message() const { return this->mMessage; }
	[[nodiscard]] bool messageIsError() const { return this->mMessageIsError; }
	[[nodiscard]] bool isResponseRequired() const { return this->mIsResponseRequired; }
	[[nodiscard]] bool isResponseVisible() const { return this->mIsResponseVisible; }

signals:
	void completed(qmlhost::pam::PamResult::Enum result);
	void error(qmlhost::pam::PamError::Enum error);
	void pamMessage();

	void activeChanged();
	void configChanged();
	void configDirectoryChanged();
	void userChanged();
	void messageChanged();
	void messageIsErrorChanged();
	void responseRequiredChanged();
	void responseVisibleChanged();

private slots:
	void onCompleted(qmlhost::pam::PamResult::Enum result);
	void onError(qmlhost::pam::PamError::Enum error);
	void onMessage(QString message, bool isError, bool responseRequired, bool responseVisible);

private:
	PamConversation* conversation = nullptr;

	bool postInit = false;
	bool mTargetActive = false;
	QString mConfig = QStringLiteral("login");
	QString mConfigDirectory = QStringLiteral("/etc/pam.d");
	QString mUser;
	QString mMessage;
	bool mMessageIsError = false;
	bool mIsResponseRequired = false;
	bool mIsResponseVisible = false;
};

} // namespace qmlhost::pam
