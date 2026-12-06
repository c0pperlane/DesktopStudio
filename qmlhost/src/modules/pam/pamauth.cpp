// Windows authentication backend for Quickshell.Services.Pam (see pamauth.hpp).
// The only C++/WinRT translation unit of the Pam module.
#include "pamauth.hpp"

#include <mutex>
#include <string>

#include <windows.h>
// windows.h first
#define SECURITY_WIN32
#include <lm.h>
#include <security.h>

#include <UserConsentVerifierInterop.h>
#include <winrt/base.h>
#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.Security.Credentials.UI.h>

#include <qdatetime.h>
#include <qhash.h>
#include <qloggingcategory.h>
#include <qmutex.h>

Q_LOGGING_CATEGORY(logPamAuth, "qmlhost.pam", QtInfoMsg);

namespace qmlhost::pam {

namespace {

namespace ui = winrt::Windows::Security::Credentials::UI;

void ensureMta() {
	try {
		winrt::init_apartment(winrt::apartment_type::multi_threaded);
	} catch (...) { // already initialised (either kind): fine for our worker threads
	}
}

QString samCompatibleName() {
	wchar_t buf[512] {};
	ULONG size = 512;
	if (GetUserNameExW(NameSamCompatible, buf, &size)) return QString::fromWCharArray(buf, static_cast<int>(size));
	DWORD n = 256;
	wchar_t user[256] {};
	if (GetUserNameW(user, &n)) return ".\\" + QString::fromWCharArray(user);
	return {};
}

QString computerName() {
	wchar_t buf[MAX_COMPUTERNAME_LENGTH + 1] {};
	DWORD size = MAX_COMPUTERNAME_LENGTH + 1;
	if (GetComputerNameW(buf, &size)) return QString::fromWCharArray(buf, static_cast<int>(size));
	return {};
}

struct Identity {
	std::wstring user;
	std::wstring domain; // empty = nullptr (UPN form)
	QString kind;        // local | msa | domain | entra | named
};

// Microsoft account linked to a local account: NetUserGetInfo level 24.
QString linkedMicrosoftAccount(const QString& localUser) {
	LPBYTE buf = nullptr;
	auto w = localUser.toStdWString();
	QString email;
	if (NetUserGetInfo(nullptr, w.c_str(), 24, &buf) == NERR_Success && buf) {
		const auto* info = reinterpret_cast<const USER_INFO_24*>(buf);
		if (info->usri24_internet_identity && info->usri24_internet_principal_name) {
			email = QString::fromWCharArray(info->usri24_internet_principal_name);
		}
	}
	if (buf) NetApiBufferFree(buf);
	return email;
}

Identity resolveIdentity(const QString& requested) {
	Identity id;
	auto sam = samCompatibleName();
	auto domainPart = sam.section('\\', 0, 0);
	auto userPart = sam.section('\\', 1);
	bool current = requested.isEmpty() || requested.compare(userPart, Qt::CaseInsensitive) == 0
	            || requested.compare(sam, Qt::CaseInsensitive) == 0;
	if (!current) {
		if (requested.contains('\\')) {
			id.domain = requested.section('\\', 0, 0).toStdWString();
			id.user = requested.section('\\', 1).toStdWString();
		} else if (requested.contains('@')) {
			id.user = requested.toStdWString();
		} else {
			id.user = requested.toStdWString();
			id.domain = L".";
		}
		id.kind = "named";
		return id;
	}

	if (domainPart.compare(computerName(), Qt::CaseInsensitive) == 0 || domainPart == ".") {
		auto email = linkedMicrosoftAccount(userPart);
		if (!email.isEmpty()) {
			id.user = email.toStdWString();
			id.domain = L"MicrosoftAccount";
			id.kind = "msa";
		} else {
			id.user = userPart.toStdWString();
			id.domain = L".";
			id.kind = "local";
		}
	} else if (domainPart.compare("AzureAD", Qt::CaseInsensitive) == 0) {
		wchar_t upn[512] {};
		ULONG size = 512;
		if (GetUserNameExW(NameUserPrincipal, upn, &size)) {
			id.user = std::wstring(upn, size);
		} else {
			id.user = userPart.toStdWString();
			id.domain = L"AzureAD";
		}
		id.kind = "entra";
	} else {
		id.user = userPart.toStdWString();
		id.domain = domainPart.toStdWString();
		id.kind = "domain";
	}
	return id;
}

bool tryLogon(const Identity& id, const wchar_t* password, DWORD type, DWORD* error) {
	HANDLE token = nullptr;
	auto ok = LogonUserW(id.user.c_str(), id.domain.empty() ? nullptr : id.domain.c_str(), password, type,
	                     LOGON32_PROVIDER_DEFAULT, &token);
	*error = ok ? 0 : GetLastError();
	if (token) CloseHandle(token);
	return ok != FALSE;
}

class WindowsBackend: public Backend {
public:
	PwResult checkPassword(const QString& user, const wchar_t* password) override {
		auto id = resolveIdentity(user);
		DWORD err = 0;
		PwResult r;
		auto label = [&](const char* type, DWORD e) { return QString("%1/%2: %3").arg(id.kind, type).arg(e); };
		if (tryLogon(id, password, LOGON32_LOGON_NETWORK, &err)) {
			r.outcome = PwOutcome::Success;
			r.note = label("network", 0);
			return r;
		}
		r.note = label("network", err);
		switch (err) {
		case ERROR_LOGON_FAILURE: r.outcome = PwOutcome::Failed; return r;
		case ERROR_ACCOUNT_LOCKED_OUT: r.outcome = PwOutcome::LockedOut; return r;
		case ERROR_ACCOUNT_DISABLED:
		case ERROR_ACCOUNT_EXPIRED: r.outcome = PwOutcome::Disabled; return r;
		// The password was accepted; only the account must change it.
		case ERROR_PASSWORD_EXPIRED:
		case ERROR_PASSWORD_MUST_CHANGE: r.outcome = PwOutcome::Success; return r;
		// Not a wrong password: the network logon type is denied ("Deny access to this computer
		// from the network", blank-password restriction) or no domain controller is reachable
		// (cached credentials only work for interactive logons). One interactive retry.
		case ERROR_LOGON_TYPE_NOT_GRANTED:
		case ERROR_ACCOUNT_RESTRICTION:
		case ERROR_NO_LOGON_SERVERS:
		case ERROR_NO_SUCH_DOMAIN:
		case ERROR_TRUSTED_RELATIONSHIP_FAILURE:
		case ERROR_TRUSTED_DOMAIN_FAILURE:
		case ERROR_DOWNGRADE_DETECTED: break;
		default: r.outcome = PwOutcome::Error; return r;
		}
		auto first = err;
		if (tryLogon(id, password, LOGON32_LOGON_INTERACTIVE, &err)) {
			r.outcome = PwOutcome::Success;
		} else if (err == ERROR_LOGON_FAILURE) {
			r.outcome = PwOutcome::Failed;
		} else if (err == ERROR_ACCOUNT_LOCKED_OUT) {
			r.outcome = PwOutcome::LockedOut;
		} else if ((first == ERROR_LOGON_TYPE_NOT_GRANTED || first == ERROR_ACCOUNT_RESTRICTION)
		           && (err == ERROR_LOGON_TYPE_NOT_GRANTED || err == ERROR_ACCOUNT_RESTRICTION)) {
			// LSA reports logon-right / restriction errors only after the password matched.
			r.outcome = PwOutcome::Success;
		} else {
			r.outcome = PwOutcome::Error;
		}
		r.note += ", " + label("interactive", err);
		return r;
	}

	bool helloAvailable() override {
		ensureMta();
		try {
			return ui::UserConsentVerifier::CheckAvailabilityAsync().get() == ui::UserConsentVerifierAvailability::Available;
		} catch (const winrt::hresult_error& e) {
			qCInfo(logPamAuth) << "Windows Hello availability check failed" << Qt::hex << static_cast<quint32>(e.code());
			return false;
		}
	}

	HelloOutcome hello(quintptr ownerWindow, const QString& message) override {
		ensureMta();
		try {
			winrt::hstring msg(message.toStdWString());
			winrt::Windows::Foundation::IAsyncOperation<ui::UserConsentVerificationResult> op {nullptr};
			if (ownerWindow != 0) {
				auto interop = winrt::get_activation_factory<ui::UserConsentVerifier, IUserConsentVerifierInterop>();
				winrt::check_hresult(interop->RequestVerificationForWindowAsync(
				    reinterpret_cast<HWND>(ownerWindow), static_cast<HSTRING>(winrt::get_abi(msg)),
				    winrt::guid_of<decltype(op)>(), winrt::put_abi(op)
				));
			} else {
				op = ui::UserConsentVerifier::RequestVerificationAsync(msg);
			}
			{
				std::lock_guard lock(this->mutex);
				this->pending = op;
			}
			auto result = op.get();
			{
				std::lock_guard lock(this->mutex);
				this->pending = nullptr;
			}
			switch (result) {
			case ui::UserConsentVerificationResult::Verified: return HelloOutcome::Success;
			case ui::UserConsentVerificationResult::Canceled: return HelloOutcome::Canceled;
			case ui::UserConsentVerificationResult::RetriesExhausted: return HelloOutcome::RetriesExhausted;
			case ui::UserConsentVerificationResult::DeviceNotPresent:
			case ui::UserConsentVerificationResult::NotConfiguredForUser:
			case ui::UserConsentVerificationResult::DisabledByPolicy: return HelloOutcome::Unavailable;
			case ui::UserConsentVerificationResult::DeviceBusy:
			default: return HelloOutcome::Error;
			}
		} catch (const winrt::hresult_canceled&) {
			std::lock_guard lock(this->mutex);
			this->pending = nullptr;
			return HelloOutcome::Canceled;
		} catch (const winrt::hresult_error& e) {
			qCInfo(logPamAuth) << "Windows Hello verification failed" << Qt::hex << static_cast<quint32>(e.code());
			std::lock_guard lock(this->mutex);
			this->pending = nullptr;
			return HelloOutcome::Error;
		}
	}

	void cancelHello() override {
		std::lock_guard lock(this->mutex);
		if (this->pending) {
			try {
				this->pending.Cancel();
			} catch (...) {
			}
		}
	}

private:
	std::mutex mutex;
	winrt::Windows::Foundation::IAsyncOperation<ui::UserConsentVerificationResult> pending {nullptr};
};

QMutex gMutex; // NOLINT
std::shared_ptr<Backend> gBackend; // NOLINT

struct FailState {
	int failures = 0;
	qint64 lockedUntil = 0;
};
QHash<QString, FailState> gFails; // NOLINT

} // namespace

std::shared_ptr<Backend> backend() {
	QMutexLocker lock(&gMutex);
	if (!gBackend) gBackend = std::make_shared<WindowsBackend>();
	return gBackend;
}

void setBackendForTest(std::shared_ptr<Backend> b) {
	QMutexLocker lock(&gMutex);
	gBackend = std::move(b);
}

Policy& policy() {
	static Policy p; // NOLINT
	return p;
}

int lockoutRemainingMs(const QString& user) {
	QMutexLocker lock(&gMutex);
	auto it = gFails.constFind(user.toLower());
	if (it == gFails.constEnd()) return 0;
	auto left = it->lockedUntil - QDateTime::currentMSecsSinceEpoch();
	return left > 0 ? static_cast<int>(left) : 0;
}

void recordFailure(const QString& user) {
	QMutexLocker lock(&gMutex);
	auto& s = gFails[user.toLower()];
	s.failures++;
	if (s.failures >= policy().maxFailures) {
		s.lockedUntil = QDateTime::currentMSecsSinceEpoch() + policy().lockoutMs;
		s.failures = 0;
	}
}

void recordSuccess(const QString& user) {
	QMutexLocker lock(&gMutex);
	gFails.remove(user.toLower());
}

void resetRateLimitForTest() {
	QMutexLocker lock(&gMutex);
	gFails.clear();
}

QString currentUserName() {
	auto sam = samCompatibleName();
	return sam.contains('\\') ? sam.section('\\', 1) : sam;
}

} // namespace qmlhost::pam
