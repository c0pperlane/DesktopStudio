#pragma once
// WinRT System Media Transport Controls backend for Quickshell.Services.Mpris (smtc.cpp).

#include <qstring.h>

namespace qmlhost::mpris {

class MprisService;

class SmtcBackend {
public:
	// nullptr when SMTC is unavailable (logged).
	static SmtcBackend* create(MprisService* service);
	virtual ~SmtcBackend() = default;

	virtual void command(const QString& key, const QString& name, double arg) = 0;
	virtual int sessionCountBlocking() = 0;
};

} // namespace qmlhost::mpris
