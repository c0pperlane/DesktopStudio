#pragma once
// Client of the opt-in elevated tiling helper (src/win/wmhelper.hpp): the manager sends
// SetWindowPos / ShowWindow / DWM / focus requests for windows of elevated processes through it.
// Started on demand with `schtasks /Run` (the task Studio installs once); never elevates anything
// itself. Calls are synchronous on the GUI thread with short timeouts (the helper only forwards
// to user32 / dwmapi).

#include <functional>
#include <string>

#include <qelapsedtimer.h>
#include <qrect.h>
#include <qstring.h>
#include <qtimer.h>

#include <windows.h>

namespace qmlhost::wm {

class ElevatedHelper {
public:
	enum class State { Unknown, NotInstalled, Starting, Connected, Failed, Outdated };

	ElevatedHelper();
	~ElevatedHelper();

	// Starts the helper task and connects (asynchronously) unless connected, starting, not
	// installed (re-checked at most every 30 s) or it failed less than 30 s ago.
	void ensure();
	void disconnect();
	[[nodiscard]] bool connected() const { return this->state == State::Connected; }
	[[nodiscard]] State status() const { return this->state; }
	[[nodiscard]] static QString stateName(State s);
	[[nodiscard]] static bool installed();
	[[nodiscard]] DWORD helperPid() const { return this->pid; }

	bool setPos(HWND h, bool top, const QRect& r, UINT flags);
	bool show(HWND h, int sw);
	bool dwm(HWND h, unsigned attr, unsigned value);
	bool focus(HWND h);

	std::function<void()> onConnected; // the manager re-considers the skipped windows
	std::function<void()> onLost;

private:
	void tryConnect();
	bool call(const std::string& line, std::string* reply = nullptr);
	void fail(State s, const QString& why);

	State state = State::Unknown;
	HANDLE pipe = INVALID_HANDLE_VALUE;
	HANDLE event = nullptr;
	DWORD pid = 0;
	QTimer connectTimer;
	QElapsedTimer since;     // start of the current connect attempt
	QElapsedTimer lastTry;   // throttles ensure()
};

} // namespace qmlhost::wm
