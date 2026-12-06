// ds-shim.exe: multicall shim for Linux CLIs under QmlHost (no Qt, static CRT).
//
// Installed (hard-linked or copied) into a shell's <HOME>\bin as hyprctl.exe, nmcli.exe, ...; the
// command name is the exe's own base name, or argv[1] when called as ds-shim.exe. It forwards
// argv, the working directory and (for filters such as wl-copy) stdin over the named pipe in
// QMLHOST_SHIM_PIPE to the running QmlHost, which answers with the same handlers it uses for
// Process (src/commands). Without a host it runs `%QMLHOST_CORE_EXE% --shim-exec <name> ...`.
//
// Wire format: see src/commands/commands.cpp ("wire protocol").
#include <string>
#include <vector>

#include <windows.h>
// windows.h first
#include <shellapi.h>

namespace {

void putU32(std::string& b, unsigned v) {
	for (int i = 0; i < 4; i++) b.push_back(static_cast<char>((v >> (8 * i)) & 0xff));
}
unsigned getU32(const unsigned char* p) {
	return p[0] | (p[1] << 8) | (p[2] << 16) | (static_cast<unsigned>(p[3]) << 24);
}

std::string utf8(const std::wstring& w) {
	if (w.empty()) return {};
	int n = WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()), nullptr, 0, nullptr, nullptr);
	std::string s(static_cast<size_t>(n), '\0');
	WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()), s.data(), n, nullptr, nullptr);
	return s;
}

std::wstring env(const wchar_t* name) {
	wchar_t buf[32768];
	auto n = GetEnvironmentVariableW(name, buf, 32768);
	if (n == 0 || n >= 32768) return {};
	return std::wstring(buf, n);
}

bool writeAll(HANDLE h, const char* data, size_t size) {
	while (size > 0) {
		DWORD n = 0;
		if (!WriteFile(h, data, static_cast<DWORD>(size > 1 << 20 ? 1 << 20 : size), &n, nullptr) || n == 0) return false;
		data += n;
		size -= n;
	}
	return true;
}

bool readExact(HANDLE h, unsigned char* buf, size_t size) {
	while (size > 0) {
		DWORD n = 0;
		if (!ReadFile(h, buf, static_cast<DWORD>(size), &n, nullptr) || n == 0) return false;
		buf += n;
		size -= n;
	}
	return true;
}

bool isFile(const std::wstring& p) {
	auto a = GetFileAttributesW(p.c_str());
	return a != INVALID_FILE_ATTRIBUTES && !(a & FILE_ATTRIBUTE_DIRECTORY);
}

bool readsStdin(const std::wstring& name, const std::vector<std::wstring>& args) {
	auto noFileArg = [&] {
		for (const auto& a: args)
			if (!a.empty() && a[0] != L'-' && isFile(a)) return false;
		return true;
	};
	if (name == L"wl-copy") {
		for (const auto& a: args)
			if (!a.empty() && a[0] != L'-') return false;
		return true;
	}
	if (name == L"cliphist")
		return !args.empty() && (args[0] == L"store" || ((args[0] == L"decode" || args[0] == L"delete") && args.size() == 1));
	if (name == L"cat" || name == L"head" || name == L"tail" || name == L"wc" || name == L"jq" || name == L"tr") return noFileArg();
	return false;
}

std::string readStdin() {
	std::string data;
	auto h = GetStdHandle(STD_INPUT_HANDLE);
	auto type = GetFileType(h);
	if (h == INVALID_HANDLE_VALUE || h == nullptr || (type != FILE_TYPE_PIPE && type != FILE_TYPE_DISK)) return data;
	char buf[65536];
	DWORD n = 0;
	while (ReadFile(h, buf, sizeof(buf), &n, nullptr) && n > 0) data.append(buf, n);
	return data;
}

std::wstring quoteArg(const std::wstring& a) {
	if (!a.empty() && a.find_first_of(L" \t\n\v\"") == std::wstring::npos) return a;
	std::wstring q = L"\"";
	for (size_t i = 0;; i++) {
		size_t slashes = 0;
		while (i < a.size() && a[i] == L'\\') {
			i++;
			slashes++;
		}
		if (i == a.size()) {
			q.append(slashes * 2, L'\\');
			break;
		}
		if (a[i] == L'"') {
			q.append(slashes * 2 + 1, L'\\');
			q.push_back(L'"');
		} else {
			q.append(slashes, L'\\');
			q.push_back(a[i]);
		}
	}
	q.push_back(L'"');
	return q;
}

int viaPipe(const std::wstring& pipe, const std::wstring& name, const std::vector<std::wstring>& args, bool& connected) {
	connected = false;
	HANDLE h = INVALID_HANDLE_VALUE;
	for (int attempt = 0; attempt < 50; attempt++) {
		h = CreateFileW(pipe.c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr, OPEN_EXISTING, 0, nullptr);
		if (h != INVALID_HANDLE_VALUE) break;
		if (GetLastError() != ERROR_PIPE_BUSY) return 1;
		WaitNamedPipeW(pipe.c_str(), 100);
	}
	if (h == INVALID_HANDLE_VALUE) return 1;
	connected = true;

	wchar_t cwd[MAX_PATH * 4] {};
	GetCurrentDirectoryW(MAX_PATH * 4, cwd);
	std::vector<std::string> parts {utf8(name), utf8(cwd), readsStdin(name, args) ? readStdin() : std::string()};
	for (const auto& a: args) parts.push_back(utf8(a));
	std::string body;
	putU32(body, static_cast<unsigned>(parts.size()));
	for (const auto& p: parts) {
		putU32(body, static_cast<unsigned>(p.size()));
		body += p;
	}
	std::string msg;
	putU32(msg, static_cast<unsigned>(body.size()));
	msg += body;
	if (!writeAll(h, msg.data(), msg.size())) {
		CloseHandle(h);
		return 1;
	}

	auto out = GetStdHandle(STD_OUTPUT_HANDLE);
	auto err = GetStdHandle(STD_ERROR_HANDLE);
	int code = 1;
	std::vector<unsigned char> payload;
	for (;;) {
		unsigned char head[5];
		if (!readExact(h, head, 5)) break;
		auto len = getU32(head + 1);
		payload.resize(len);
		if (len > 0 && !readExact(h, payload.data(), len)) break;
		if (head[0] == 'o') writeAll(out, reinterpret_cast<const char*>(payload.data()), len);
		else if (head[0] == 'e') writeAll(err, reinterpret_cast<const char*>(payload.data()), len);
		else if (head[0] == 'x') {
			code = len >= 4 ? static_cast<int>(getU32(payload.data())) : 0;
			break;
		}
	}
	CloseHandle(h);
	return code;
}

int viaCore(const std::wstring& core, const std::wstring& name, const std::vector<std::wstring>& args) {
	std::wstring cmd = quoteArg(core) + L" --shim-exec " + quoteArg(name);
	for (const auto& a: args) cmd += L" " + quoteArg(a);
	STARTUPINFOW si {};
	si.cb = sizeof(si);
	si.dwFlags = STARTF_USESTDHANDLES;
	si.hStdInput = GetStdHandle(STD_INPUT_HANDLE);
	si.hStdOutput = GetStdHandle(STD_OUTPUT_HANDLE);
	si.hStdError = GetStdHandle(STD_ERROR_HANDLE);
	PROCESS_INFORMATION pi {};
	if (!CreateProcessW(nullptr, cmd.data(), nullptr, nullptr, TRUE, CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi)) return 127;
	WaitForSingleObject(pi.hProcess, INFINITE);
	DWORD code = 1;
	GetExitCodeProcess(pi.hProcess, &code);
	CloseHandle(pi.hThread);
	CloseHandle(pi.hProcess);
	return static_cast<int>(code);
}

} // namespace

int wmain() {
	int argc = 0;
	auto** argv = CommandLineToArgvW(GetCommandLineW(), &argc);
	wchar_t self[MAX_PATH * 4] {};
	GetModuleFileNameW(nullptr, self, MAX_PATH * 4);
	std::wstring name = self;
	name = name.substr(name.find_last_of(L"\\/") + 1);
	if (name.size() > 4 && _wcsicmp(name.c_str() + name.size() - 4, L".exe") == 0) name.resize(name.size() - 4);
	for (auto& ch: name) ch = static_cast<wchar_t>(towlower(ch));

	int first = 1;
	if (name == L"ds-shim") {
		if (argc < 2) {
			const char usage[] = "usage: ds-shim <command> [args...]  (or install as <command>.exe)\n";
			writeAll(GetStdHandle(STD_ERROR_HANDLE), usage, sizeof(usage) - 1);
			return 2;
		}
		name = argv[1];
		first = 2;
	}
	std::vector<std::wstring> args;
	for (int i = first; i < argc; i++) args.emplace_back(argv[i]);
	LocalFree(argv);

	auto pipe = env(L"QMLHOST_SHIM_PIPE");
	if (!pipe.empty()) {
		bool connected = false;
		auto code = viaPipe(pipe, name, args, connected);
		if (connected) return code;
	}
	auto core = env(L"QMLHOST_CORE_EXE");
	if (!core.empty() && isFile(core)) return viaCore(core, name, args);
	// The deployed ds-shim.exe sits next to QmlHostCore.exe (qt\).
	std::wstring selfDir = self;
	selfDir = selfDir.substr(0, selfDir.find_last_of(L"\\/") + 1) + L"QmlHostCore.exe";
	if (isFile(selfDir)) return viaCore(selfDir, name, args);
	auto msg = utf8(name) + ": QmlHost is not running (QMLHOST_SHIM_PIPE / QMLHOST_CORE_EXE unset)\n";
	writeAll(GetStdHandle(STD_ERROR_HANDLE), msg.data(), msg.size());
	return 127;
}
