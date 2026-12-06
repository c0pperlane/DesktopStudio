#pragma once
// Windows authentication backend for Quickshell.Services.Pam.
//
// Password: LogonUserW for the current Windows user (or PamContext.user), on a worker thread.
//   Account kinds: local (".\user"), Microsoft account (NetUserGetInfo level 24 gives the
//   linked e-mail -> "MicrosoftAccount\<email>"), domain / Entra ID ("DOMAIN\user", UPN).
//   LOGON32_LOGON_NETWORK first; LOGON32_LOGON_INTERACTIVE only after an error that is not a
//   wrong password (logon type not granted, no logon servers), so one wrong password is one
//   failed logon against the account lockout policy. The password lives only in a wchar_t
//   buffer that is SecureZeroMemory'd after the call; it is never logged or stored.
// Windows Hello: UserConsentVerifier (PIN, face, fingerprint) through IUserConsentVerifierInterop
//   so the system prompt is owned by the lock surface.
//
// Tests inject a fake backend (setBackendForTest); the self-test never tries a real password.

#include <memory>

#include <qstring.h>

namespace qmlhost::pam {

enum class PwOutcome {
	Success,
	Failed,     // wrong password (or unknown user)
	LockedOut,  // the Windows account is locked out
	Disabled,   // account disabled / expired
	Error,      // the check itself failed
};

enum class HelloOutcome {
	Success,
	Canceled,
	Failed,         // not recognised
	RetriesExhausted,
	Unavailable,    // no Windows Hello set up / no device / disabled by policy
	Error,
};

struct PwResult {
	PwOutcome outcome = PwOutcome::Error;
	QString note; // diagnostics without secrets ("msa/network: 1326")
};

class Backend {
public:
	virtual ~Backend() = default;
	// `password` is a NUL-terminated buffer the caller zeroes afterwards.
	virtual PwResult checkPassword(const QString& user, const wchar_t* password) = 0;
	virtual bool helloAvailable() = 0;
	virtual HelloOutcome hello(quintptr ownerWindow, const QString& message) = 0;
	// Cancels a running hello() (best effort).
	virtual void cancelHello() {}
};

// Process-wide backend (the Windows one unless a test installed another).
std::shared_ptr<Backend> backend();
void setBackendForTest(std::shared_ptr<Backend> b);

// pam_faillock-like rate limit (process-wide, per user name).
struct Policy {
	int maxFailures = 5;      // consecutive failures before the delay
	int lockoutMs = 30000;    // delay after maxFailures
	int failDelayMs = 1500;   // pam_faildelay after each failure
};
Policy& policy();
// ms left before another password attempt is allowed (0 = allowed).
int lockoutRemainingMs(const QString& user);
void recordFailure(const QString& user);
void recordSuccess(const QString& user);
void resetRateLimitForTest();

// Current Windows user as shown to configs (sAMAccountName).
QString currentUserName();

} // namespace qmlhost::pam
