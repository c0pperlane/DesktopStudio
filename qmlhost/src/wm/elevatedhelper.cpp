#include "elevatedhelper.hpp"

#include <algorithm>
#include <utility>

#include <qloggingcategory.h>

#include "win/wmhelper.hpp"

Q_DECLARE_LOGGING_CATEGORY(logWm)

namespace qmlhost::wm {

namespace wh = qmlhost::wmhelper;

ElevatedHelper::ElevatedHelper() {
	this->connectTimer.setInterval(200);
	QObject::connect(&this->connectTimer, &QTimer::timeout, [this] { this->tryConnect(); });
}

ElevatedHelper::~ElevatedHelper() { this->disconnect(); }

QString ElevatedHelper::stateName(State s) {
	switch (s) {
	case State::Unknown: return "unknown";
	case State::NotInstalled: return "not-installed";
	case State::Starting: return "starting";
	case State::Connected: return "connected";
	case State::Failed: return "failed";
	case State::Outdated: return "outdated";
	}
	return "unknown";
}

bool ElevatedHelper::installed() {
	auto p = wh::installedHelperPath();
	return !p.empty() && wh::fileExists(p);
}

void ElevatedHelper::fail(State s, const QString& why) {
	bool was = this->state == State::Connected;
	if (this->pipe != INVALID_HANDLE_VALUE) CloseHandle(this->pipe);
	this->pipe = INVALID_HANDLE_VALUE;
	this->connectTimer.stop();
	this->state = s;
	this->pid = 0;
	if (!why.isEmpty()) qCInfo(logWm).noquote() << "tiling: elevated helper:" << why;
	if (was && this->onLost) this->onLost();
}

void ElevatedHelper::ensure() {
	if (this->state == State::Connected || this->state == State::Starting) return;
	if (this->lastTry.isValid() && this->lastTry.elapsed() < 30000) return;
	this->lastTry.start();
	if (!installed()) {
		this->state = State::NotInstalled;
		return;
	}
	// Already running (an earlier attempt)? Connect straight away; else start the task.
	this->state = State::Starting;
	this->since.start();
	auto name = wh::pipeName(wh::currentSession());
	if (!WaitNamedPipeW(name.c_str(), 1)) {
		auto exe = wh::schtasksExe();
		std::wstring cmd = L"\"" + exe + L"\" /Run /TN \"" + std::wstring(wh::kTaskName) + L"\"";
		STARTUPINFOW si {};
		si.cb = sizeof(si);
		PROCESS_INFORMATION pi {};
		if (!CreateProcessW(exe.c_str(), cmd.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi)) {
			this->fail(State::Failed, "could not run schtasks");
			return;
		}
		CloseHandle(pi.hThread);
		CloseHandle(pi.hProcess);
		qCInfo(logWm) << "tiling: starting the elevated helper (scheduled task)";
	}
	this->connectTimer.start();
}

void ElevatedHelper::tryConnect() {
	if (this->state != State::Starting) {
		this->connectTimer.stop();
		return;
	}
	if (this->since.elapsed() > 8000) {
		this->fail(State::Failed, "did not start within 8 s (task missing or disabled? reinstall it in Studio)");
		return;
	}
	auto name = wh::pipeName(wh::currentSession());
	HANDLE h = CreateFileW(name.c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr, OPEN_EXISTING, FILE_FLAG_OVERLAPPED, nullptr);
	if (h == INVALID_HANDLE_VALUE) return; // not up yet
	// The server must be the installed helper (an elevated copy in Program Files), not a squatter.
	ULONG spid = 0;
	bool genuine = false;
	if (GetNamedPipeServerProcessId(h, &spid) && spid) {
		if (HANDLE p = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, spid)) {
			genuine = wh::normalizePath(wh::processImage(p)) == wh::normalizePath(wh::installedHelperPath());
			CloseHandle(p);
		}
	}
	this->connectTimer.stop();
	if (!genuine) {
		CloseHandle(h);
		this->fail(State::Failed, "the helper pipe is served by another program; not using it");
		return;
	}
	this->pipe = h;
	if (!this->event) this->event = CreateEventW(nullptr, TRUE, FALSE, nullptr);
	this->state = State::Connected; // call() needs it
	std::string reply;
	wh::Command hello;
	hello.kind = wh::Command::Hello;
	hello.version = wh::kVersion;
	if (!this->call(wh::formatCommand(hello), &reply)) {
		bool outdated = reply.rfind("ERR version", 0) == 0;
		this->state = State::Starting; // no onLost: it never was usable
		this->fail(outdated ? State::Outdated : State::Failed,
		           outdated ? "version mismatch; reinstall it in Studio (QML shells > Tile admin windows too)"
		                    : "refused the connection (" + QString::fromStdString(reply) + ")");
		return;
	}
	this->pid = spid;
	qCInfo(logWm) << "tiling: elevated helper connected; admin windows tile too";
	if (this->onConnected) this->onConnected();
}

bool ElevatedHelper::call(const std::string& lineIn, std::string* reply) {
	if (this->state != State::Connected || this->pipe == INVALID_HANDLE_VALUE) return false;
	auto line = lineIn + "\n";
	auto io = [this](bool write, void* buf, DWORD len, DWORD& done) {
		OVERLAPPED ov {};
		ov.hEvent = this->event;
		ResetEvent(this->event);
		BOOL ok = write ? WriteFile(this->pipe, buf, len, nullptr, &ov) : ReadFile(this->pipe, buf, len, nullptr, &ov);
		if (!ok && GetLastError() != ERROR_IO_PENDING) return false;
		if (WaitForSingleObject(this->event, 1000) != WAIT_OBJECT_0) {
			CancelIoEx(this->pipe, &ov);
			GetOverlappedResult(this->pipe, &ov, &done, TRUE);
			return false;
		}
		return GetOverlappedResult(this->pipe, &ov, &done, FALSE) != FALSE;
	};
	DWORD done = 0;
	if (!io(true, line.data(), static_cast<DWORD>(line.size()), done) || done != line.size()) {
		this->fail(State::Failed, "connection lost");
		return false;
	}
	std::string got;
	char buf[256];
	while (got.find('\n') == std::string::npos) {
		if (!io(false, buf, sizeof(buf), done) || done == 0 || got.size() > 4096) {
			this->fail(State::Failed, "connection lost");
			return false;
		}
		got.append(buf, done);
	}
	got.resize(got.find('\n'));
	if (reply) *reply = got;
	return got.rfind("OK", 0) == 0;
}

bool ElevatedHelper::setPos(HWND h, bool top, const QRect& r, UINT flags) {
	wh::Command c;
	c.kind = wh::Command::Pos;
	c.hwnd = reinterpret_cast<std::uintptr_t>(h);
	c.x = r.x(), c.y = r.y(), c.w = std::max(0, r.width()), c.h = std::max(0, r.height());
	c.flags = flags & wh::kAllowedSwp;
	c.top = top;
	return this->call(wh::formatCommand(c));
}

bool ElevatedHelper::show(HWND h, int sw) {
	wh::Command c;
	c.kind = wh::Command::Show;
	c.hwnd = reinterpret_cast<std::uintptr_t>(h);
	c.show = sw == SW_MAXIMIZE ? SW_MAXIMIZE : sw == SW_SHOWNOACTIVATE ? SW_SHOWNOACTIVATE : SW_RESTORE;
	return this->call(wh::formatCommand(c));
}

bool ElevatedHelper::dwm(HWND h, unsigned attr, unsigned value) {
	wh::Command c;
	c.kind = wh::Command::Dwm;
	c.hwnd = reinterpret_cast<std::uintptr_t>(h);
	c.attr = attr;
	c.value = value;
	return this->call(wh::formatCommand(c));
}

bool ElevatedHelper::focus(HWND h) {
	if (this->pid) AllowSetForegroundWindow(this->pid);
	wh::Command c;
	c.kind = wh::Command::Focus;
	c.hwnd = reinterpret_cast<std::uintptr_t>(h);
	return this->call(wh::formatCommand(c));
}

void ElevatedHelper::disconnect() {
	this->connectTimer.stop();
	auto lost = std::exchange(this->onLost, nullptr); // an intended disconnect is not a loss
	if (this->state == State::Connected) {
		wh::Command bye;
		bye.kind = wh::Command::Bye;
		this->call(wh::formatCommand(bye));
	}
	this->onLost = lost;
	if (this->pipe != INVALID_HANDLE_VALUE) CloseHandle(this->pipe);
	this->pipe = INVALID_HANDLE_VALUE;
	if (this->event) CloseHandle(this->event);
	this->event = nullptr;
	this->state = State::Unknown;
	this->pid = 0;
	this->lastTry.invalidate();
}

} // namespace qmlhost::wm
