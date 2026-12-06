#pragma once
// Elevated tiling helper (opt-in): lets the medium-integrity tiling WM (src/wm) move and decorate
// windows of elevated processes (Task Manager, admin terminals, installers), which UIPI otherwise
// blocks. Header-only, no Qt: shared by the QmlHost.exe launcher (the helper itself and its
// install / uninstall) and QmlHostCore.exe (the client in src/wm/elevatedhelper.*, self-tests).
//
// Install (once, one UAC prompt; Studio > QML shells > "Tile admin windows too"):
//   QmlHost.exe --wm-helper-install [--expect-user <SID>]   (run elevated)
//     copies QmlHost.exe to %ProgramFiles%\DesktopStudio\QmlHostWmHelper\ (admin-only folder, so a
//     medium process cannot swap the binary that runs elevated) and creates the scheduled task
//     "DesktopStudio QmlHost WM helper" (RunLevel HighestAvailable, interactive token of the
//     user, no triggers) whose action is that copy with
//       --wm-helper --client "<install>\qt\QmlHostCore.exe".
//   QmlHost.exe --wm-helper-uninstall (elevated) deletes the task and the copy.
// Run: QmlHostCore runs `schtasks /Run /TN <task>` (no prompt) when it meets an elevated window,
// then connects to \\.\pipe\DesktopStudio.QmlHost.WmHelper.<session>.
//
// The helper (--wm-helper):
//   - creates the pipe as the first instance only (no squatting), DACL = the current user's SID
//     only, medium mandatory label (the medium client may connect), remote clients rejected;
//   - accepts a client only when GetNamedPipeClientProcessId's image (QueryFullProcessImageName)
//     is exactly the --client path and it runs in the helper's session;
//   - serves that one client; exits when it disconnects or its process exits (and when none
//     connects within 60 s), restoring the DWM attributes of every window it touched;
//   - commands (one ASCII line each, reply "OK ..." / "ERR ..."):
//       HELLO <version>
//       POS <hwnd> <x> <y> <w> <h> <swp flags> [TOP]   SetWindowPos (flags from a small whitelist)
//       SHOW <hwnd> restore|maximize|noactivate          ShowWindowAsync
//       DWM <hwnd> border|corner <value>                 DWMWA_BORDER_COLOR / WINDOW_CORNER_PREFERENCE
//       FOCUS <hwnd>                                     SetForegroundWindow
//       BYE
//     and only for top-level windows of elevated (high, not system integrity) processes. Nothing
//     else: no process launch, no file access, no arbitrary messages.

#include <windows.h>
// windows.h first
#include <sddl.h>

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cwchar>
#include <string>
#include <string_view>
#include <vector>

namespace qmlhost::wmhelper {

constexpr int kVersion = 1;
constexpr const wchar_t* kTaskName = L"DesktopStudio QmlHost WM helper";
constexpr const wchar_t* kPipePrefix = L"\\\\.\\pipe\\DesktopStudio.QmlHost.WmHelper.";
constexpr size_t kMaxLine = 256;

// SetWindowPos flags a client may pass.
constexpr unsigned kAllowedSwp = SWP_NOSIZE | SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE | SWP_NOOWNERZORDER | SWP_ASYNCWINDOWPOS;
constexpr unsigned kDwmCorner = 33; // DWMWA_WINDOW_CORNER_PREFERENCE
constexpr unsigned kDwmBorder = 34; // DWMWA_BORDER_COLOR
constexpr unsigned kColorDefault = 0xFFFFFFFFu;

// ---- protocol (pure) -------------------------------------------------------------------------
struct Command {
	enum Kind { Hello, Pos, Show, Dwm, Focus, Bye } kind = Hello;
	std::uintptr_t hwnd = 0;
	int x = 0, y = 0, w = 0, h = 0;
	unsigned flags = 0;
	bool top = false;
	int show = 0;       // SW_RESTORE / SW_MAXIMIZE / SW_SHOWNOACTIVATE
	unsigned attr = 0;  // kDwmBorder / kDwmCorner
	unsigned value = 0;
	int version = 0;
};

inline std::vector<std::string_view> tokens(std::string_view s) {
	std::vector<std::string_view> out;
	size_t i = 0;
	while (i < s.size()) {
		while (i < s.size() && s[i] == ' ') i++;
		size_t j = i;
		while (j < s.size() && s[j] != ' ') j++;
		if (j > i) out.push_back(s.substr(i, j - i));
		i = j;
	}
	return out;
}

inline bool parseUnsigned(std::string_view t, std::uint64_t max, std::uint64_t& out) {
	if (t.empty() || t.size() > 20) return false;
	int base = 10;
	if (t.size() > 2 && t[0] == '0' && (t[1] == 'x' || t[1] == 'X')) {
		base = 16;
		t.remove_prefix(2);
	}
	std::uint64_t v = 0;
	for (char c: t) {
		int d = c >= '0' && c <= '9' ? c - '0' : base == 16 && c >= 'a' && c <= 'f' ? c - 'a' + 10 : base == 16 && c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1;
		if (d < 0 || d >= base) return false;
		if (v > (max - static_cast<std::uint64_t>(d)) / static_cast<std::uint64_t>(base)) return false;
		v = v * static_cast<std::uint64_t>(base) + static_cast<std::uint64_t>(d);
	}
	out = v;
	return true;
}

inline bool parseInt(std::string_view t, int lo, int hi, int& out) {
	bool neg = !t.empty() && t[0] == '-';
	if (neg) t.remove_prefix(1);
	std::uint64_t v = 0;
	if (!parseUnsigned(t, 1000000, v)) return false;
	long long s = neg ? -static_cast<long long>(v) : static_cast<long long>(v);
	if (s < lo || s > hi) return false;
	out = static_cast<int>(s);
	return true;
}

inline bool parseHwnd(std::string_view t, std::uintptr_t& out) {
	if (t.size() < 3 || t[0] != '0' || (t[1] != 'x' && t[1] != 'X')) return false;
	std::uint64_t v = 0;
	if (!parseUnsigned(t, UINTPTR_MAX, v) || v == 0) return false;
	out = static_cast<std::uintptr_t>(v);
	return true;
}

// Strict: unknown verbs, extra / missing arguments, out-of-range values and flags outside the
// whitelist are errors.
inline bool parseCommand(std::string_view line, Command& c, std::string* err = nullptr) {
	auto fail = [&](const char* why) {
		if (err) *err = why;
		return false;
	};
	if (line.size() > kMaxLine) return fail("line too long");
	for (char ch: line)
		if (static_cast<unsigned char>(ch) < 0x20 || static_cast<unsigned char>(ch) > 0x7e) return fail("bad character");
	auto t = tokens(line);
	if (t.empty()) return fail("empty");
	c = Command {};
	const auto& v = t[0];
	if (v == "HELLO") {
		c.kind = Command::Hello;
		if (t.size() != 2 || !parseInt(t[1], 1, 1000, c.version)) return fail("usage: HELLO <version>");
		return true;
	}
	if (v == "BYE") {
		c.kind = Command::Bye;
		return t.size() == 1 ? true : fail("usage: BYE");
	}
	if (t.size() < 2 || !parseHwnd(t[1], c.hwnd)) return fail("bad window handle");
	if (v == "POS") {
		c.kind = Command::Pos;
		if (t.size() != 7 && t.size() != 8) return fail("usage: POS <hwnd> <x> <y> <w> <h> <flags> [TOP]");
		std::uint64_t f = 0;
		if (!parseInt(t[2], -100000, 100000, c.x) || !parseInt(t[3], -100000, 100000, c.y) || !parseInt(t[4], 0, 100000, c.w) ||
		    !parseInt(t[5], 0, 100000, c.h) || !parseUnsigned(t[6], 0xFFFFFFFFu, f))
			return fail("bad geometry");
		if (f & ~static_cast<std::uint64_t>(kAllowedSwp)) return fail("flag not allowed");
		c.flags = static_cast<unsigned>(f);
		if (t.size() == 8) {
			if (t[7] != "TOP") return fail("usage: POS ... [TOP]");
			c.top = true;
			if (c.flags & SWP_NOZORDER) return fail("TOP with SWP_NOZORDER");
		} else {
			c.flags |= SWP_NOZORDER;
		}
		return true;
	}
	if (v == "SHOW") {
		c.kind = Command::Show;
		if (t.size() != 3) return fail("usage: SHOW <hwnd> restore|maximize|noactivate");
		if (t[2] == "restore") c.show = SW_RESTORE;
		else if (t[2] == "maximize") c.show = SW_MAXIMIZE;
		else if (t[2] == "noactivate") c.show = SW_SHOWNOACTIVATE;
		else return fail("show state not allowed");
		return true;
	}
	if (v == "DWM") {
		c.kind = Command::Dwm;
		if (t.size() != 4) return fail("usage: DWM <hwnd> border|corner <value>");
		std::uint64_t val = 0;
		if (!parseUnsigned(t[3], 0xFFFFFFFFu, val)) return fail("bad value");
		c.value = static_cast<unsigned>(val);
		if (t[2] == "border") c.attr = kDwmBorder;
		else if (t[2] == "corner") {
			c.attr = kDwmCorner;
			if (c.value > 3) return fail("corner preference 0-3");
		} else return fail("attribute not allowed");
		return true;
	}
	if (v == "FOCUS") {
		c.kind = Command::Focus;
		return t.size() == 2 ? true : fail("usage: FOCUS <hwnd>");
	}
	return fail("unknown command");
}

inline std::string hexOf(std::uint64_t v) {
	char buf[24];
	std::snprintf(buf, sizeof(buf), "0x%llx", static_cast<unsigned long long>(v));
	return buf;
}

inline std::string formatCommand(const Command& c) {
	switch (c.kind) {
	case Command::Hello: return "HELLO " + std::to_string(c.version);
	case Command::Bye: return "BYE";
	case Command::Pos: {
		auto flags = c.top ? (c.flags & ~static_cast<unsigned>(SWP_NOZORDER)) : c.flags;
		return "POS " + hexOf(c.hwnd) + " " + std::to_string(c.x) + " " + std::to_string(c.y) + " " + std::to_string(c.w) + " " +
		       std::to_string(c.h) + " " + hexOf(flags & kAllowedSwp) + (c.top ? " TOP" : "");
	}
	case Command::Show:
		return "SHOW " + hexOf(c.hwnd) + (c.show == SW_MAXIMIZE ? " maximize" : c.show == SW_SHOWNOACTIVATE ? " noactivate" : " restore");
	case Command::Dwm: return "DWM " + hexOf(c.hwnd) + (c.attr == kDwmCorner ? " corner " : " border ") + hexOf(c.value);
	case Command::Focus: return "FOCUS " + hexOf(c.hwnd);
	}
	return {};
}

// What the helper may do to a window (Win32Windows below; fakes in the self-test).
class Windows {
public:
	virtual ~Windows() = default;
	virtual bool topLevel(std::uintptr_t h) = 0;          // a live top-level window
	virtual bool ownerElevated(std::uintptr_t h) = 0;     // its process is elevated (high, not system)
	virtual bool setPos(std::uintptr_t h, bool top, int x, int y, int w, int hh, unsigned flags) = 0;
	virtual bool show(std::uintptr_t h, int sw) = 0;
	virtual bool dwm(std::uintptr_t h, unsigned attr, unsigned value) = 0;
	virtual bool focus(std::uintptr_t h) = 0;
};

// Runs one parsed command; `touched` collects windows whose DWM attributes were set.
inline std::string execute(Windows& w, const Command& c, std::vector<std::uintptr_t>* touched = nullptr) {
	if (c.kind == Command::Hello) return c.version == kVersion ? "OK " + std::to_string(kVersion) + " " + std::to_string(GetCurrentProcessId())
	                                                          : "ERR version " + std::to_string(kVersion);
	if (c.kind == Command::Bye) return "OK bye";
	if (!w.topLevel(c.hwnd)) return "ERR not a top-level window";
	if (!w.ownerElevated(c.hwnd)) return "ERR not an elevated window";
	bool ok = false;
	switch (c.kind) {
	case Command::Pos: ok = w.setPos(c.hwnd, c.top, c.x, c.y, c.w, c.h, (c.flags & kAllowedSwp) | (c.top ? 0u : unsigned(SWP_NOZORDER))); break;
	case Command::Show: ok = w.show(c.hwnd, c.show); break;
	case Command::Dwm:
		ok = w.dwm(c.hwnd, c.attr, c.value);
		if (ok && touched) {
			bool seen = false;
			for (auto h: *touched) seen = seen || h == c.hwnd;
			if (!seen) touched->push_back(c.hwnd);
		}
		break;
	case Command::Focus: ok = w.focus(c.hwnd); break;
	default: break;
	}
	return ok ? "OK" : "ERR failed";
}

// ---- client validation (pure) ----------------------------------------------------------------
inline std::wstring normalizePath(std::wstring p) {
	if (p.rfind(L"\\\\?\\", 0) == 0) p = p.substr(4);
	for (auto& ch: p) {
		if (ch == L'/') ch = L'\\';
		if (ch >= L'A' && ch <= L'Z') ch = static_cast<wchar_t>(ch - L'A' + L'a');
	}
	std::wstring out;
	for (auto ch: p)
		if (!(ch == L'\\' && !out.empty() && out.back() == L'\\')) out += ch;
	return out;
}

struct ClientFacts {
	bool known = false;   // pid, image and session could be read
	unsigned long pid = 0;
	std::wstring image;   // QueryFullProcessImageName
	unsigned long session = 0;
};

inline bool clientAllowed(const ClientFacts& f, const std::wstring& expectedImage, unsigned long ourSession, std::wstring* why = nullptr) {
	auto no = [&](const wchar_t* w) {
		if (why) *why = w;
		return false;
	};
	if (expectedImage.size() < 4 || expectedImage[1] != L':') return no(L"no client path configured");
	if (!f.known || f.pid == 0) return no(L"client process unknown");
	if (f.session != ourSession) return no(L"client in another session");
	if (normalizePath(f.image) != normalizePath(expectedImage)) return no(L"client is not QmlHostCore.exe of this install");
	return true;
}

// ---- Win32 helpers -----------------------------------------------------------------------------
inline unsigned long currentSession() {
	DWORD s = 0;
	ProcessIdToSessionId(GetCurrentProcessId(), &s);
	return s;
}

inline std::wstring pipeName(unsigned long session) { return kPipePrefix + std::to_wstring(session); }

inline std::wstring envVar(const wchar_t* name) {
	wchar_t buf[1024];
	auto n = GetEnvironmentVariableW(name, buf, 1024);
	return n > 0 && n < 1024 ? std::wstring(buf, n) : std::wstring();
}

inline std::wstring installedHelperDir() {
	auto pf = envVar(L"ProgramW6432");
	if (pf.empty()) pf = envVar(L"ProgramFiles");
	if (pf.empty()) return {};
	return pf + L"\\DesktopStudio\\QmlHostWmHelper";
}

// %ProgramFiles%\DesktopStudio\QmlHostWmHelper\QmlHostWmHelper.exe (the 64-bit Program Files).
inline std::wstring installedHelperPath() {
	auto dir = installedHelperDir();
	return dir.empty() ? std::wstring() : dir + L"\\QmlHostWmHelper.exe";
}

// Legacy pre-split helper copy (%ProgramFiles%\DesktopStudio\QmlHostWmHelper\QmlHost.exe).
inline std::wstring legacyInstalledHelperPath() {
	auto dir = installedHelperDir();
	return dir.empty() ? std::wstring() : dir + L"\\QmlHost.exe";
}

inline std::wstring moduleDir() {
	std::wstring buf(32768, L'\0');
	auto n = GetModuleFileNameW(nullptr, buf.data(), static_cast<DWORD>(buf.size()));
	buf.resize(n);
	auto slash = buf.find_last_of(L"\\/");
	return slash == std::wstring::npos ? std::wstring(L".") : buf.substr(0, slash);
}

inline bool tokenElevated(HANDLE process, bool requireHighNotSystem) {
	HANDLE tok = nullptr;
	if (!OpenProcessToken(process, TOKEN_QUERY, &tok)) return false;
	bool elevated = false;
	TOKEN_ELEVATION e {};
	DWORD n = 0;
	if (GetTokenInformation(tok, TokenElevation, &e, sizeof(e), &n)) elevated = e.TokenIsElevated != 0;
	if (elevated && requireHighNotSystem) {
		unsigned char buf[256];
		if (GetTokenInformation(tok, TokenIntegrityLevel, buf, sizeof(buf), &n)) {
			auto* tml = reinterpret_cast<TOKEN_MANDATORY_LABEL*>(buf);
			auto count = *GetSidSubAuthorityCount(tml->Label.Sid);
			auto rid = *GetSidSubAuthority(tml->Label.Sid, count - 1u);
			elevated = rid >= SECURITY_MANDATORY_HIGH_RID && rid < SECURITY_MANDATORY_SYSTEM_RID;
		} else {
			elevated = false;
		}
	}
	CloseHandle(tok);
	return elevated;
}

inline bool selfElevated() { return tokenElevated(GetCurrentProcess(), false); }

inline std::wstring processImage(HANDLE p) {
	std::wstring buf(32768, L'\0');
	DWORD n = static_cast<DWORD>(buf.size());
	if (!QueryFullProcessImageNameW(p, 0, buf.data(), &n)) return {};
	buf.resize(n);
	return buf;
}

inline std::wstring currentUserSid() {
	HANDLE tok = nullptr;
	if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &tok)) return {};
	std::wstring out;
	unsigned char buf[512];
	DWORD n = 0;
	if (GetTokenInformation(tok, TokenUser, buf, sizeof(buf), &n)) {
		LPWSTR s = nullptr;
		if (ConvertSidToStringSidW(reinterpret_cast<TOKEN_USER*>(buf)->User.Sid, &s)) {
			out = s;
			LocalFree(s);
		}
	}
	CloseHandle(tok);
	return out;
}

inline bool fileExists(const std::wstring& path) {
	auto a = GetFileAttributesW(path.c_str());
	return a != INVALID_FILE_ATTRIBUTES && !(a & FILE_ATTRIBUTE_DIRECTORY);
}

// Runs a system tool hidden and returns its exit code (-1 = could not start / timed out).
inline int runHidden(const std::wstring& exe, const std::wstring& args, DWORD timeoutMs = 30000) {
	std::wstring cmd = L"\"" + exe + L"\" " + args;
	STARTUPINFOW si {};
	si.cb = sizeof(si);
	PROCESS_INFORMATION pi {};
	if (!CreateProcessW(exe.c_str(), cmd.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi)) return -1;
	CloseHandle(pi.hThread);
	DWORD code = static_cast<DWORD>(-1);
	if (WaitForSingleObject(pi.hProcess, timeoutMs) == WAIT_OBJECT_0) GetExitCodeProcess(pi.hProcess, &code);
	else TerminateProcess(pi.hProcess, 1);
	CloseHandle(pi.hProcess);
	return static_cast<int>(code);
}

inline std::wstring schtasksExe() {
	auto root = envVar(L"SystemRoot");
	return (root.empty() ? std::wstring(L"C:\\Windows") : root) + L"\\System32\\schtasks.exe";
}

class Win32Windows: public Windows {
public:
	Win32Windows() {
		if (auto dll = LoadLibraryExW(L"dwmapi.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32))
			this->setAttr = reinterpret_cast<SetAttrFn>(reinterpret_cast<void*>(GetProcAddress(dll, "DwmSetWindowAttribute")));
	}
	bool topLevel(std::uintptr_t v) override {
		auto h = reinterpret_cast<HWND>(v);
		return IsWindow(h) && GetAncestor(h, GA_ROOT) == h && !(GetWindowLongW(h, GWL_STYLE) & WS_CHILD);
	}
	bool ownerElevated(std::uintptr_t v) override {
		DWORD pid = 0;
		GetWindowThreadProcessId(reinterpret_cast<HWND>(v), &pid);
		if (!pid || pid == GetCurrentProcessId()) return false;
		HANDLE p = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
		if (!p) return false;
		bool e = tokenElevated(p, true);
		CloseHandle(p);
		return e;
	}
	bool setPos(std::uintptr_t v, bool top, int x, int y, int w, int h, unsigned flags) override {
		return SetWindowPos(reinterpret_cast<HWND>(v), top ? HWND_TOP : nullptr, x, y, w, h, flags) != FALSE;
	}
	bool show(std::uintptr_t v, int sw) override { return ShowWindowAsync(reinterpret_cast<HWND>(v), sw) != FALSE; }
	bool dwm(std::uintptr_t v, unsigned attr, unsigned value) override {
		if (!this->setAttr) return false;
		DWORD val = value;
		return SUCCEEDED(this->setAttr(reinterpret_cast<HWND>(v), attr, &val, sizeof(val)));
	}
	bool focus(std::uintptr_t v) override { return SetForegroundWindow(reinterpret_cast<HWND>(v)) != FALSE; }

private:
	using SetAttrFn = HRESULT(WINAPI*)(HWND, DWORD, LPCVOID, DWORD);
	SetAttrFn setAttr = nullptr;
};

// ---- the helper (--wm-helper) ------------------------------------------------------------------
inline bool waitIo(HANDLE pipe, OVERLAPPED& ov, HANDLE client, DWORD timeoutMs, DWORD& bytes) {
	HANDLE hs[2] = {ov.hEvent, client};
	auto r = WaitForMultipleObjects(client ? 2 : 1, hs, FALSE, timeoutMs);
	if (r != WAIT_OBJECT_0) {
		CancelIoEx(pipe, &ov);
		GetOverlappedResult(pipe, &ov, &bytes, TRUE);
		return false;
	}
	return GetOverlappedResult(pipe, &ov, &bytes, FALSE) != FALSE;
}

// Exit codes: 0 served (or nobody came), 3 not elevated, 4 pipe exists (another helper / squatter),
// 5 security descriptor failed.
inline int runHelper(const std::wstring& expectedClient) {
	SetDefaultDllDirectories(LOAD_LIBRARY_SEARCH_SYSTEM32);
	if (!selfElevated()) return 3;
	auto sid = currentUserSid();
	if (sid.empty()) return 5;
	// Only this user; medium label so the medium-integrity client can open it for writing.
	std::wstring sddl = L"D:P(A;;GRGW;;;" + sid + L")S:(ML;;NW;;;ME)";
	PSECURITY_DESCRIPTOR sd = nullptr;
	if (!ConvertStringSecurityDescriptorToSecurityDescriptorW(sddl.c_str(), SDDL_REVISION_1, &sd, nullptr)) return 5;
	SECURITY_ATTRIBUTES sa {sizeof(sa), sd, FALSE};
	auto session = currentSession();
	HANDLE pipe = CreateNamedPipeW(pipeName(session).c_str(), PIPE_ACCESS_DUPLEX | FILE_FLAG_FIRST_PIPE_INSTANCE | FILE_FLAG_OVERLAPPED,
	                               PIPE_TYPE_BYTE | PIPE_READMODE_BYTE | PIPE_WAIT | PIPE_REJECT_REMOTE_CLIENTS, 1, 4096, 4096, 0, &sa);
	LocalFree(sd);
	if (pipe == INVALID_HANDLE_VALUE) return 4;
	OVERLAPPED ov {};
	ov.hEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
	Win32Windows windows;
	std::vector<std::uintptr_t> touched;
	auto deadline = GetTickCount64() + 60000;
	HANDLE client = nullptr;
	for (int attempt = 0; attempt < 5 && !client; attempt++) {
		ResetEvent(ov.hEvent);
		DWORD bytes = 0;
		bool connected = ConnectNamedPipe(pipe, &ov) != FALSE || GetLastError() == ERROR_PIPE_CONNECTED;
		if (!connected && GetLastError() == ERROR_IO_PENDING) {
			auto now = GetTickCount64();
			connected = now < deadline && waitIo(pipe, ov, nullptr, static_cast<DWORD>(deadline - now), bytes);
		}
		if (!connected) break;
		ClientFacts f;
		ULONG pid = 0;
		if (GetNamedPipeClientProcessId(pipe, &pid) && pid) {
			HANDLE p = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION | SYNCHRONIZE, FALSE, pid);
			DWORD s = 0;
			if (p && ProcessIdToSessionId(pid, &s)) {
				f.known = true;
				f.pid = pid;
				f.session = s;
				f.image = processImage(p);
			}
			if (p && clientAllowed(f, expectedClient, session)) client = p;
			else if (p) CloseHandle(p);
		}
		if (!client) DisconnectNamedPipe(pipe);
	}
	if (client) {
		std::string buf;
		char chunk[512];
		bool alive = true;
		while (alive) {
			ResetEvent(ov.hEvent);
			DWORD got = 0;
			BOOL ok = ReadFile(pipe, chunk, sizeof(chunk), nullptr, &ov);
			if (!ok && GetLastError() != ERROR_IO_PENDING) break;
			if (!waitIo(pipe, ov, client, INFINITE, got) || got == 0) break;
			buf.append(chunk, got);
			if (buf.size() > 64 * 1024) break; // a client that never sends newlines
			size_t nl;
			while ((nl = buf.find('\n')) != std::string::npos) {
				auto line = buf.substr(0, nl);
				buf.erase(0, nl + 1);
				if (!line.empty() && line.back() == '\r') line.pop_back();
				Command c;
				std::string err;
				std::string reply = parseCommand(line, c, &err) ? execute(windows, c, &touched) : "ERR " + err;
				reply += '\n';
				ResetEvent(ov.hEvent);
				DWORD wrote = 0;
				BOOL wok = WriteFile(pipe, reply.data(), static_cast<DWORD>(reply.size()), nullptr, &ov);
				if ((!wok && GetLastError() != ERROR_IO_PENDING) || !waitIo(pipe, ov, client, 5000, wrote)) {
					alive = false;
					break;
				}
				if (c.kind == Command::Bye && reply.rfind("OK", 0) == 0) {
					alive = false;
					break;
				}
			}
		}
		CloseHandle(client);
	}
	// Give the touched windows their default frame back.
	for (auto h: touched) {
		if (!windows.topLevel(h)) continue;
		windows.dwm(h, kDwmBorder, kColorDefault);
		windows.dwm(h, kDwmCorner, 0);
	}
	DisconnectNamedPipe(pipe);
	CloseHandle(ov.hEvent);
	CloseHandle(pipe);
	return 0;
}

// ---- install / uninstall (run elevated) --------------------------------------------------------
inline std::wstring xmlEscape(const std::wstring& s) {
	std::wstring o;
	for (auto ch: s) {
		if (ch == L'&') o += L"&amp;";
		else if (ch == L'<') o += L"&lt;";
		else if (ch == L'>') o += L"&gt;";
		else if (ch == L'"') o += L"&quot;";
		else o += ch;
	}
	return o;
}

inline std::wstring taskXml(const std::wstring& userSid, const std::wstring& helperExe, const std::wstring& clientImage) {
	return L"<?xml version=\"1.0\" encoding=\"UTF-16\"?>\r\n"
	       L"<Task version=\"1.2\" xmlns=\"http://schemas.microsoft.com/windows/2004/02/mit/task\">\r\n"
	       L"  <RegistrationInfo><Description>Lets Desktop Studio's QmlHost tile windows of programs that run as administrator. "
	       L"Started on demand by QmlHost; exits with it.</Description></RegistrationInfo>\r\n"
	       L"  <Triggers />\r\n"
	       L"  <Principals><Principal id=\"Author\"><UserId>" + xmlEscape(userSid) +
	       L"</UserId><LogonType>InteractiveToken</LogonType><RunLevel>HighestAvailable</RunLevel></Principal></Principals>\r\n"
	       L"  <Settings><MultipleInstancesPolicy>IgnoreNew</MultipleInstancesPolicy><DisallowStartIfOnBatteries>false</DisallowStartIfOnBatteries>"
	       L"<StopIfGoingOnBatteries>false</StopIfGoingOnBatteries><AllowHardTerminate>true</AllowHardTerminate><StartWhenAvailable>false</StartWhenAvailable>"
	       L"<AllowStartOnDemand>true</AllowStartOnDemand><Enabled>true</Enabled><Hidden>true</Hidden><ExecutionTimeLimit>PT0S</ExecutionTimeLimit>"
	       L"<Priority>5</Priority></Settings>\r\n"
	       L"  <Actions Context=\"Author\"><Exec><Command>" + xmlEscape(helperExe) + L"</Command><Arguments>--wm-helper --client \"" +
	       xmlEscape(clientImage) + L"\"</Arguments></Exec></Actions>\r\n"
	       L"</Task>\r\n";
}

// Exit codes: 0 ok, 3 not elevated, 6 wrong user (elevated as another account), 7 QmlHostCore.exe
// not found, 8 copy failed, 9 schtasks failed.
inline int install(const std::wstring& expectUser) {
	if (!selfElevated()) return 3;
	auto sid = currentUserSid();
	if (!expectUser.empty() && _wcsicmp(expectUser.c_str(), sid.c_str()) != 0) return 6;
	auto dir = moduleDir();
	auto client = dir + L"\\qt\\QmlHostCore.exe";
	if (!fileExists(client)) client = dir + L"\\QmlHostCore.exe";
	if (!fileExists(client)) return 7;
	auto dest = installedHelperPath();
	if (dest.empty()) return 8;
	auto destDir = dest.substr(0, dest.find_last_of(L'\\'));
	CreateDirectoryW(destDir.substr(0, destDir.find_last_of(L'\\')).c_str(), nullptr);
	CreateDirectoryW(destDir.c_str(), nullptr);
	std::wstring self(32768, L'\0');
	self.resize(GetModuleFileNameW(nullptr, self.data(), static_cast<DWORD>(self.size())));
	auto src = dir + L"\\QmlHostWmHelper.exe";
	if (!fileExists(src)) src = self;
	if (normalizePath(src) != normalizePath(dest) && !CopyFileW(src.c_str(), dest.c_str(), FALSE)) return 8;
	auto legacy = legacyInstalledHelperPath();
	if (!legacy.empty() && fileExists(legacy)) {
		if (!DeleteFileW(legacy.c_str())) MoveFileExW(legacy.c_str(), nullptr, MOVEFILE_DELAY_UNTIL_REBOOT);
	}
	wchar_t tmp[MAX_PATH + 1];
	GetTempPathW(MAX_PATH, tmp);
	std::wstring xmlPath = std::wstring(tmp) + L"qmlhost-wm-helper-task-" + std::to_wstring(GetCurrentProcessId()) + L".xml";
	auto xml = taskXml(sid, dest, client);
	HANDLE f = CreateFileW(xmlPath.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_TEMPORARY, nullptr);
	if (f == INVALID_HANDLE_VALUE) return 9;
	DWORD w = 0;
	const wchar_t bom = 0xFEFF;
	WriteFile(f, &bom, sizeof(bom), &w, nullptr);
	WriteFile(f, xml.data(), static_cast<DWORD>(xml.size() * sizeof(wchar_t)), &w, nullptr);
	CloseHandle(f);
	int code = runHidden(schtasksExe(), L"/Create /TN \"" + std::wstring(kTaskName) + L"\" /XML \"" + xmlPath + L"\" /F");
	DeleteFileW(xmlPath.c_str());
	return code == 0 ? 0 : 9;
}

// Exit codes: 0 ok (also when nothing was installed), 3 not elevated.
inline int uninstall() {
	if (!selfElevated()) return 3;
	runHidden(schtasksExe(), L"/Delete /TN \"" + std::wstring(kTaskName) + L"\" /F");
	auto deleteCopy = [](const std::wstring& p) {
		if (!p.empty() && fileExists(p)) {
			if (!DeleteFileW(p.c_str())) MoveFileExW(p.c_str(), nullptr, MOVEFILE_DELAY_UNTIL_REBOOT);
		}
	};
	auto dest = installedHelperPath();
	deleteCopy(dest);
	deleteCopy(legacyInstalledHelperPath());
	if (!dest.empty()) RemoveDirectoryW(dest.substr(0, dest.find_last_of(L'\\')).c_str());
	return 0;
}

// `--client "<path>"` from a helper command line tail.
inline std::wstring clientArg(const wchar_t* tail) {
	const wchar_t* p = std::wcsstr(tail, L"--client ");
	if (!p) return {};
	p += 9;
	while (*p == L' ') p++;
	std::wstring out;
	if (*p == L'"') {
		p++;
		while (*p && *p != L'"') out += *p++;
	} else {
		while (*p && *p != L' ') out += *p++;
	}
	return out;
}

} // namespace qmlhost::wmhelper
