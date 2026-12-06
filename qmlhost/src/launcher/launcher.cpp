// QmlHost.exe: tiny launcher (no Qt, static CRT). Starts qt\QmlHostCore.exe with the same
// arguments, inherits the standard handles, puts the core in a kill-on-close job (so killing
// the launcher kills the core and everything it started) and returns the core's exit code.
// In --run mode the core gets no console window (CREATE_NO_WINDOW), and a console that was
// created just for this launcher is hidden.
//
// Native-lock crash safety (src/win/locksettings.hpp): after the core exits, settings it changed
// and did not restore (crash, TerminateProcess) are restored here. `--lock-guardian <pid>` (started
// detached by the core, outside the kill-on-close job) does the same when the launcher was killed
// too; `--restore-native-lock` restores a stale state file whose owner is gone.
#include <string>

#include <windows.h>

#include "win/locksettings.hpp"
// Elevated tiling helper: `--wm-helper [--client <QmlHostCore.exe>]` (run elevated by the scheduled
// task), `--wm-helper-install [--expect-user <SID>]` / `--wm-helper-uninstall` (run elevated by
// Studio). None of them starts the core.
#include "win/wmhelper.hpp"

namespace {

std::wstring exeDir() {
	std::wstring buf(32768, L'\0');
	auto n = GetModuleFileNameW(nullptr, buf.data(), static_cast<DWORD>(buf.size()));
	buf.resize(n);
	auto slash = buf.find_last_of(L"\\/");
	return slash == std::wstring::npos ? std::wstring(L".") : buf.substr(0, slash);
}

// The command line after argv[0], verbatim (quoting preserved).
const wchar_t* argsTail(const wchar_t* cmd) {
	bool quoted = false;
	while (*cmd != 0) {
		if (*cmd == L'"') quoted = !quoted;
		else if (!quoted && (*cmd == L' ' || *cmd == L'\t')) break;
		cmd++;
	}
	while (*cmd == L' ' || *cmd == L'\t') cmd++;
	return cmd;
}

std::wstring parseOptValue(const wchar_t* cmd, const wchar_t* opt) {
	auto optLen = wcslen(opt);
	bool inQuote = false;
	for (const wchar_t* p = cmd; *p != 0; ++p) {
		if (*p == L'"') {
			inQuote = !inQuote;
			continue;
		}
		if (inQuote) continue;
		if ((p == cmd || p[-1] == L' ' || p[-1] == L'\t') &&
		    wcsncmp(p, opt, optLen) == 0 && (p[optLen] == L' ' || p[optLen] == L'\t')) {
			p += optLen;
			while (*p == L' ' || *p == L'\t') ++p;
			std::wstring val;
			if (*p == L'"') {
				++p;
				while (*p && *p != L'"') val += *p++;
			} else {
				while (*p && *p != L' ' && *p != L'\t') val += *p++;
			}
			return val;
		}
	}
	return {};
}

bool fileExists(const std::wstring& path) {
	auto attr = GetFileAttributesW(path.c_str());
	return attr != INVALID_FILE_ATTRIBUTES && !(attr & FILE_ATTRIBUTE_DIRECTORY);
}

void writeErr(const wchar_t* text) {
	auto h = GetStdHandle(STD_ERROR_HANDLE);
	if (h == nullptr || h == INVALID_HANDLE_VALUE) return;
	int len = WideCharToMultiByte(CP_UTF8, 0, text, -1, nullptr, 0, nullptr, nullptr);
	std::string s(static_cast<size_t>(len > 0 ? len - 1 : 0), '\0');
	if (len > 1) WideCharToMultiByte(CP_UTF8, 0, text, -1, s.data(), len, nullptr, nullptr);
	DWORD written = 0;
	WriteFile(h, s.data(), static_cast<DWORD>(s.size()), &written, nullptr);
}

} // namespace

int lockGuardian(DWORD pid) {
	namespace ls = qmlhost::locksettings;
	HANDLE h = OpenProcess(SYNCHRONIZE | PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
	if (h) {
		WaitForSingleObject(h, INFINITE);
		CloseHandle(h);
	}
	auto path = ls::defaultStatePath();
	if (path.empty()) return 0;
	auto r = ls::restoreOwnedBy(*ls::defaultBackend(), path, pid);
	return r.failed == 0 ? 0 : 1;
}

int wmain() {
	auto dir = exeDir();
	{
		const wchar_t* t = argsTail(GetCommandLineW());
		if (wcsncmp(t, L"--lock-guardian ", 16) == 0) return lockGuardian(wcstoul(t + 16, nullptr, 10));
		auto starts = [t](const wchar_t* opt) {
			auto n = wcslen(opt);
			return wcsncmp(t, opt, n) == 0 && (t[n] == 0 || t[n] == L' ' || t[n] == L'\t');
		};
		namespace wh = qmlhost::wmhelper;
		if (starts(L"--wm-helper")) {
			auto client = wh::clientArg(t);
			if (client.empty()) {
				// Development copy started by hand: the core next to this launcher.
				client = dir + L"\\qt\\QmlHostCore.exe";
				if (!fileExists(client)) client = dir + L"\\QmlHostCore.exe";
			}
			return wh::runHelper(client);
		}
		if (starts(L"--wm-helper-install")) {
			std::wstring user;
			if (auto* u = wcsstr(t, L"--expect-user ")) {
				u += 14;
				while (*u && *u != L' ') user += *u++;
			}
			return wh::install(user);
		}
		if (starts(L"--wm-helper-uninstall")) return wh::uninstall();
		if (wcscmp(t, L"--restore-native-lock") == 0) {
			namespace ls = qmlhost::locksettings;
			auto path = ls::defaultStatePath();
			if (path.empty()) return 0;
			auto r = ls::restoreStale(*ls::defaultBackend(), path);
			for (const auto& l: r.lines) writeErr((l + std::wstring(1, L'\n')).c_str());
			return r.failed == 0 ? 0 : 1;
		}
	}
	auto core = dir + L"\\qt\\QmlHostCore.exe";
	if (!fileExists(core)) core = dir + L"\\QmlHostCore.exe";
	if (!fileExists(core)) {
		writeErr(L"QmlHost: qt\\QmlHostCore.exe not found next to QmlHost.exe\n");
		return 2;
	}

	const wchar_t* tail = argsTail(GetCommandLineW());
	bool runMode = wcsncmp(tail, L"--run", 5) == 0 && (tail[5] == 0 || tail[5] == L' ' || tail[5] == L'\t');
	bool appMode = wcsncmp(tail, L"--app", 5) == 0 && (tail[5] == 0 || tail[5] == L' ' || tail[5] == L'\t');

	if (runMode || appMode) {
		// A console created only for us (we are its sole process) would linger on screen.
		DWORD pids[2];
		if (GetConsoleProcessList(pids, 2) == 1) {
			if (auto con = GetConsoleWindow()) ShowWindow(con, SW_HIDE);
		}
	}

	std::wstring cmdline = L"\"" + core + L"\"";
	if (*tail != 0) cmdline += L" " + std::wstring(tail);

	HANDLE job = CreateJobObjectW(nullptr, nullptr);
	if (job != nullptr) {
		JOBOBJECT_EXTENDED_LIMIT_INFORMATION info {};
		// Silent breakaway: only the core is in this job. Its tracked children live in their own
		// kill-on-close jobs (die with the core); execDetached children survive on purpose.
		info.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE | JOB_OBJECT_LIMIT_SILENT_BREAKAWAY_OK;
		SetInformationJobObject(job, JobObjectExtendedLimitInformation, &info, sizeof(info));
	}

	STARTUPINFOW si {};
	si.cb = sizeof(si);
	si.dwFlags = STARTF_USESTDHANDLES;
	si.hStdInput = GetStdHandle(STD_INPUT_HANDLE);
	si.hStdOutput = GetStdHandle(STD_OUTPUT_HANDLE);
	si.hStdError = GetStdHandle(STD_ERROR_HANDLE);

	HANDLE parentHandle = nullptr;
	if (auto parentStr = parseOptValue(tail, L"--parent"); !parentStr.empty()) {
		DWORD ppid = wcstoul(parentStr.c_str(), nullptr, 10);
		if (ppid > 0) parentHandle = OpenProcess(SYNCHRONIZE, FALSE, ppid);
	}
	std::wstring stopName = parseOptValue(tail, L"--stop-event");
	auto shouldStop = [&]() -> bool {
		if (parentHandle && WaitForSingleObject(parentHandle, 0) == WAIT_OBJECT_0) return true;
		if (!stopName.empty()) {
			if (HANDLE ev = OpenEventW(SYNCHRONIZE, FALSE, stopName.c_str())) {
				bool set = WaitForSingleObject(ev, 0) == WAIT_OBJECT_0;
				CloseHandle(ev);
				if (set) return true;
			}
		}
		return false;
	};

	// Ctrl+C reaches the core through the shared console; the launcher just waits.
	SetConsoleCtrlHandler(nullptr, TRUE);

	constexpr DWORD kExitGpuSwitch = 75;
	DWORD code = 1;
	int oemRecoveries = 0;
	for (;;) {
		std::wstring mutCmd = cmdline;
		PROCESS_INFORMATION pi {};
		DWORD flags = CREATE_SUSPENDED | CREATE_UNICODE_ENVIRONMENT;
		if (runMode || appMode) flags |= CREATE_NO_WINDOW;
		if (!CreateProcessW(core.c_str(), mutCmd.data(), nullptr, nullptr, TRUE, flags, nullptr, nullptr, &si, &pi)) {
			writeErr(L"QmlHost: could not start QmlHostCore.exe\n");
			code = 2;
			break;
		}
		if (job != nullptr) AssignProcessToJobObject(job, pi.hProcess);
		ULONGLONG startedAt = GetTickCount64();
		ResumeThread(pi.hThread);
		CloseHandle(pi.hThread);

		WaitForSingleObject(pi.hProcess, INFINITE);
		code = 1;
		GetExitCodeProcess(pi.hProcess, &code);
		CloseHandle(pi.hProcess);

		if (runMode) {
			// The core restores on a clean exit; after a crash or OEM kill its state file is still ours to undo.
			namespace ls = qmlhost::locksettings;
			auto path = ls::defaultStatePath();
			if (!path.empty() && ls::fileExists(path)) ls::restoreOwnedBy(*ls::defaultBackend(), path, pi.dwProcessId);
		}

		const ULONGLONG livedMs = GetTickCount64() - startedAt;
		if (livedMs >= 30000) {
			oemRecoveries = 0;
			SetEnvironmentVariableW(L"QMLHOST_FORCE_IGPU_ONCE", nullptr);
		}

		// Intentional GPU adapter handoff (dGPU <-> iGPU, charger unplug, PnP query-remove, or device-lost reset):
		// respawn QmlHostCore.exe immediately inside this launcher session so parent/stop supervision never breaks.
		if ((runMode || appMode) && code == kExitGpuSwitch && !shouldStop()) {
			SetEnvironmentVariableW(L"QMLHOST_FORCE_IGPU_ONCE", nullptr);
			continue;
		}

		// If an external OEM GPU switcher ("Automatically release GPU resources") terminated QmlHostCore.exe
		// while our supervisor is still active, respawn immediately on the iGPU instead of dropping the shell.
		if (runMode && code != 0 && code != 2 && code != 3 && code != 4 && livedMs >= 1500 && oemRecoveries < 3 && !shouldStop()) {
			++oemRecoveries;
			SetEnvironmentVariableW(L"QMLHOST_FORCE_IGPU_ONCE", L"1");
			Sleep(120);
			if (!shouldStop()) continue;
		}
		break;
	}

	if (parentHandle != nullptr) CloseHandle(parentHandle);
	if (job != nullptr) CloseHandle(job);
	return static_cast<int>(code);
}
