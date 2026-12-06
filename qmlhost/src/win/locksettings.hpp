#pragma once
// Native-lock takeover: the Windows settings QmlHost turns off while a shell whose lock screen is
// the lock (shell.json lockMode "shell", "lockTakeover" not false) runs, so that Windows never locks
// itself and the shell's lock is the only lock. Header-only, no Qt: shared by QmlHostCore.exe
// (apply / restore, src/host/nativelock.*) and the QmlHost.exe launcher (crash guardian).
//
// Settings (all per user, no admin):
//   DisableLockWorkstation  HKCU\Software\Microsoft\Windows\CurrentVersion\Policies\System, DWORD 1
//                           (Win+L, Ctrl+Alt+Del "Lock" and Start's "Lock" do nothing; QmlHost
//                           catches Win+L in its keyboard hook and shows the shell's lock instead)
//   ScreenSaverIsSecure     HKCU\Control Panel\Desktop, REG_SZ "0" (only when it is "1")
//   DynamicLock             HKCU\Software\Microsoft\Windows NT\CurrentVersion\Winlogon\EnableGoodbye,
//                           DWORD 0 (only when it is on)
//   DelayLockInterval       HKCU\Control Panel\Desktop, DWORD 0xFFFFFFFF = "never" (Modern Standby
//                           systems only: "If you've been away, when should Windows require you to
//                           sign in again?")
//   ConsoleLockAC / DC      power setting CONSOLELOCK (SUB_NONE 0e796bdb-...) of the active power
//                           scheme, AC and DC index 0 (= powercfg /SETACVALUEINDEX SCHEME_CURRENT
//                           SUB_NONE CONSOLELOCK 0, /SETDCVALUEINDEX ..., /SETACTIVE SCHEME_CURRENT)
//
// Crash safety: the original and the applied value of every changed setting are written to a
// state file BEFORE anything is changed. restore() puts a setting back only while it still has the
// value QmlHost applied (a change the user made meanwhile wins), then deletes the file. The file
// is restored by the host on a clean stop, by the launcher when the core exits, by a detached
// guardian process (QmlHost.exe --lock-guardian <core pid>) when both are killed, and by the next
// QmlHost start when everything died (owner pid + creation time no longer alive).
//
// Tests use FileBackend (a text file instead of the registry / power scheme; QMLHOST_NATIVE_LOCK_FAKE
// makes the launcher use it too), so no test ever writes the real settings.

#include <windows.h>
// windows.h first
#include <objbase.h>
#include <powrprof.h>

#include <cstdint>
#include <cstdio>
#include <functional>
#include <string>
#include <utility>
#include <vector>

namespace qmlhost::locksettings {

enum class Knob { DisableLockWorkstation, ScreenSaverIsSecure, DynamicLock, DelayLockInterval, ConsoleLockAC, ConsoleLockDC };
constexpr Knob kAllKnobs[] = {Knob::DisableLockWorkstation, Knob::ScreenSaverIsSecure, Knob::DynamicLock,
                              Knob::DelayLockInterval,      Knob::ConsoleLockAC,       Knob::ConsoleLockDC};

inline const wchar_t* knobName(Knob k) {
	switch (k) {
	case Knob::DisableLockWorkstation: return L"DisableLockWorkstation";
	case Knob::ScreenSaverIsSecure: return L"ScreenSaverIsSecure";
	case Knob::DynamicLock: return L"DynamicLock";
	case Knob::DelayLockInterval: return L"DelayLockInterval";
	case Knob::ConsoleLockAC: return L"ConsoleLockAC";
	case Knob::ConsoleLockDC: return L"ConsoleLockDC";
	}
	return L"?";
}

inline bool knobFromName(const std::wstring& name, Knob& out) {
	for (auto k: kAllKnobs) {
		if (name == knobName(k)) {
			out = k;
			return true;
		}
	}
	return false;
}

inline bool isPowerKnob(Knob k) { return k == Knob::ConsoleLockAC || k == Knob::ConsoleLockDC; }

struct Value {
	bool exists = false;
	DWORD type = REG_NONE; // REG_DWORD or REG_SZ (power knobs: REG_DWORD)
	DWORD dw = 0;
	std::wstring sz;

	[[nodiscard]] bool same(const Value& o) const {
		if (exists != o.exists) return false;
		if (!exists) return true;
		if (type != o.type) return false;
		return type == REG_SZ ? sz == o.sz : dw == o.dw;
	}
	static Value dword(DWORD v) {
		Value r;
		r.exists = true;
		r.type = REG_DWORD;
		r.dw = v;
		return r;
	}
	static Value string(const std::wstring& v) {
		Value r;
		r.exists = true;
		r.type = REG_SZ;
		r.sz = v;
		return r;
	}
	[[nodiscard]] std::wstring text() const {
		if (!exists) return L"(absent)";
		if (type == REG_SZ) return L"\"" + sz + L"\"";
		wchar_t buf[32];
		swprintf(buf, 32, L"%lu", static_cast<unsigned long>(dw));
		return buf;
	}
};

// The value a setting gets while the takeover is active; false when `current` is already fine.
inline bool desiredValue(Knob k, const Value& current, bool modernStandby, Value& out) {
	switch (k) {
	case Knob::DisableLockWorkstation:
		out = Value::dword(1);
		return !(current.exists && current.type == REG_DWORD && current.dw == 1);
	case Knob::ScreenSaverIsSecure:
		// Absent or "0" means the screen saver does not lock.
		if (!current.exists) return false;
		if (current.type == REG_SZ && (current.sz == L"0" || current.sz.empty())) return false;
		if (current.type == REG_DWORD && current.dw == 0) return false;
		out = current.type == REG_DWORD ? Value::dword(0) : Value::string(L"0");
		return true;
	case Knob::DynamicLock:
		if (!current.exists || current.dw == 0) return false;
		out = Value::dword(0);
		return true;
	case Knob::DelayLockInterval:
		if (!modernStandby) return false;
		out = Value::dword(0xFFFFFFFFu);
		return !(current.exists && current.dw == 0xFFFFFFFFu);
	case Knob::ConsoleLockAC:
	case Knob::ConsoleLockDC:
		out = Value::dword(0);
		return !(current.exists && current.dw == 0);
	}
	return false;
}

// Where a setting lives (scope = the power scheme GUID for the power knobs, "" otherwise).
class Backend {
public:
	virtual ~Backend() = default;
	virtual std::wstring scope(Knob k) = 0;
	virtual bool read(Knob k, const std::wstring& scope, Value& out) = 0;
	virtual bool write(Knob k, const std::wstring& scope, const Value& v) = 0;
	// After a batch of writes (re-applies the active power scheme, broadcasts the change).
	virtual void commit() {}
	virtual bool modernStandby() { return false; }
};

// ---- helpers --------------------------------------------------------------------------------

inline std::string toUtf8(const std::wstring& w) {
	if (w.empty()) return {};
	int n = WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()), nullptr, 0, nullptr, nullptr);
	std::string s(static_cast<size_t>(n), '\0');
	WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()), s.data(), n, nullptr, nullptr);
	return s;
}

inline std::wstring fromUtf8(const std::string& s) {
	if (s.empty()) return {};
	int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0);
	std::wstring w(static_cast<size_t>(n), L'\0');
	MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), w.data(), n);
	return w;
}

inline std::wstring hexOf(const std::wstring& s) {
	std::wstring out;
	wchar_t buf[8];
	for (wchar_t c: s) {
		swprintf(buf, 8, L"%04x", static_cast<unsigned>(c));
		out += buf;
	}
	return out.empty() ? L"-" : out;
}

inline std::wstring unhex(const std::wstring& h) {
	std::wstring out;
	if (h == L"-") return out;
	for (size_t i = 0; i + 4 <= h.size(); i += 4) out += static_cast<wchar_t>(wcstoul(h.substr(i, 4).c_str(), nullptr, 16));
	return out;
}

inline std::vector<std::wstring> splitTabs(const std::wstring& line) {
	std::vector<std::wstring> parts;
	size_t start = 0;
	while (true) {
		auto pos = line.find(L'\t', start);
		parts.push_back(line.substr(start, pos == std::wstring::npos ? std::wstring::npos : pos - start));
		if (pos == std::wstring::npos) break;
		start = pos + 1;
	}
	return parts;
}

inline bool readFileText(const std::wstring& path, std::wstring& out) {
	HANDLE h = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, 0, nullptr);
	if (h == INVALID_HANDLE_VALUE) return false;
	std::string data;
	char buf[4096];
	DWORD got = 0;
	while (ReadFile(h, buf, sizeof(buf), &got, nullptr) && got > 0) data.append(buf, got);
	CloseHandle(h);
	out = fromUtf8(data);
	return true;
}

inline std::wstring parentDir(const std::wstring& path) {
	auto slash = path.find_last_of(L"\\/");
	return slash == std::wstring::npos ? std::wstring() : path.substr(0, slash);
}

inline void makeDirs(const std::wstring& dir) {
	if (dir.empty() || GetFileAttributesW(dir.c_str()) != INVALID_FILE_ATTRIBUTES) return;
	makeDirs(parentDir(dir));
	CreateDirectoryW(dir.c_str(), nullptr);
}

// Write-through replace (temp file + MoveFileEx), so a crash never leaves a half-written file.
inline bool writeFileText(const std::wstring& path, const std::wstring& text) {
	makeDirs(parentDir(path));
	auto tmp = path + L".tmp";
	HANDLE h = CreateFileW(tmp.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
	if (h == INVALID_HANDLE_VALUE) return false;
	auto data = toUtf8(text);
	DWORD wrote = 0;
	bool ok = WriteFile(h, data.data(), static_cast<DWORD>(data.size()), &wrote, nullptr) && wrote == data.size();
	ok = FlushFileBuffers(h) && ok;
	CloseHandle(h);
	if (!ok) {
		DeleteFileW(tmp.c_str());
		return false;
	}
	return MoveFileExW(tmp.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH) != FALSE;
}

inline bool fileExists(const std::wstring& path) {
	auto a = GetFileAttributesW(path.c_str());
	return a != INVALID_FILE_ATTRIBUTES && !(a & FILE_ATTRIBUTE_DIRECTORY);
}

// ---- state file -----------------------------------------------------------------------------

struct Entry {
	Knob knob = Knob::DisableLockWorkstation;
	std::wstring scope;
	Value original;
	Value applied;
};

struct State {
	DWORD ownerPid = 0;
	std::uint64_t ownerCreated = 0; // process creation FILETIME (pid reuse guard)
	std::vector<Entry> entries;
};

inline std::wstring valueFields(const Value& v) {
	wchar_t buf[64];
	swprintf(buf, 64, L"%d\t%lu\t%lu\t", v.exists ? 1 : 0, static_cast<unsigned long>(v.type), static_cast<unsigned long>(v.dw));
	return buf + hexOf(v.sz);
}

inline Value parseValue(const std::vector<std::wstring>& p, size_t at) {
	Value v;
	if (p.size() < at + 4) return v;
	v.exists = p[at] == L"1";
	v.type = wcstoul(p[at + 1].c_str(), nullptr, 10);
	v.dw = wcstoul(p[at + 2].c_str(), nullptr, 10);
	v.sz = unhex(p[at + 3]);
	return v;
}

inline std::wstring serialize(const State& s) {
	wchar_t head[96];
	swprintf(head, 96, L"qmlhost-native-lock\t1\nowner\t%lu\t%llu\n", static_cast<unsigned long>(s.ownerPid), static_cast<unsigned long long>(s.ownerCreated));
	std::wstring out = head;
	for (const auto& e: s.entries) {
		out += L"knob\t";
		out += knobName(e.knob);
		out += L"\t" + (e.scope.empty() ? std::wstring(L"-") : e.scope) + L"\t" + valueFields(e.original) + L"\t" + valueFields(e.applied) + L"\n";
	}
	return out;
}

// False for a file that is not a state file (it is then left alone).
inline bool parse(const std::wstring& text, State& s) {
	s = State {};
	bool header = false;
	size_t start = 0;
	while (start < text.size()) {
		auto end = text.find(L'\n', start);
		auto line = text.substr(start, end == std::wstring::npos ? std::wstring::npos : end - start);
		start = end == std::wstring::npos ? text.size() : end + 1;
		if (!line.empty() && line.back() == L'\r') line.pop_back();
		auto p = splitTabs(line);
		if (p.empty() || p[0].empty()) continue;
		if (p[0] == L"qmlhost-native-lock") header = true;
		else if (p[0] == L"owner" && p.size() >= 3) {
			s.ownerPid = wcstoul(p[1].c_str(), nullptr, 10);
			s.ownerCreated = wcstoull(p[2].c_str(), nullptr, 10);
		} else if (p[0] == L"knob" && p.size() >= 11) {
			Entry e;
			if (!knobFromName(p[1], e.knob)) continue;
			e.scope = p[2] == L"-" ? std::wstring() : p[2];
			e.original = parseValue(p, 3);
			e.applied = parseValue(p, 7);
			s.entries.push_back(e);
		}
	}
	return header;
}

inline bool loadState(const std::wstring& path, State& s) {
	std::wstring text;
	if (!readFileText(path, text)) return false;
	return parse(text, s);
}

// ---- process identity -------------------------------------------------------------------------

inline std::uint64_t processCreated(HANDLE process) {
	FILETIME c {}, e {}, k {}, u {};
	if (!GetProcessTimes(process, &c, &e, &k, &u)) return 0;
	return (static_cast<std::uint64_t>(c.dwHighDateTime) << 32) | c.dwLowDateTime;
}

inline std::uint64_t currentProcessCreated() { return processCreated(GetCurrentProcess()); }

// True while that exact process (pid + creation time) is running.
inline bool processAlive(DWORD pid, std::uint64_t created) {
	if (pid == 0) return false;
	HANDLE h = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION | SYNCHRONIZE, FALSE, pid);
	if (!h) return GetLastError() == ERROR_ACCESS_DENIED; // exists but not ours to open: assume alive
	bool alive = WaitForSingleObject(h, 0) == WAIT_TIMEOUT;
	if (alive && created != 0 && processCreated(h) != created) alive = false; // pid reused
	CloseHandle(h);
	return alive;
}

using AliveFn = std::function<bool(DWORD pid, std::uint64_t created)>;

// ---- apply / restore ----------------------------------------------------------------------------

// Serializes apply/restore between the core, the launcher and the guardian.
class NamedLock {
public:
	NamedLock() {
		this->h = CreateMutexW(nullptr, FALSE, L"Local\\DesktopStudio.QmlHost.NativeLock");
		if (this->h) WaitForSingleObject(this->h, 5000);
	}
	~NamedLock() {
		if (this->h) {
			ReleaseMutex(this->h);
			CloseHandle(this->h);
		}
	}
	NamedLock(const NamedLock&) = delete;
	NamedLock& operator=(const NamedLock&) = delete;

private:
	HANDLE h = nullptr;
};

struct Report {
	int restored = 0;  // put back to the original value
	int kept = 0;      // changed by the user meanwhile: left as is
	int failed = 0;    // could not be read or written (stays in the state file)
	int applied = 0;   // apply(): settings changed
	bool busy = false; // apply(): another live host owns the state file
	bool stateWriteFailed = false;
	std::vector<std::wstring> lines;
	void line(const std::wstring& s) { this->lines.push_back(s); }
};

// Restores every entry of the state file at `path`, then deletes it (entries that failed stay).
// With `onlyIf` set, restores only when the owner matches that predicate (e.g. "owner is dead").
inline Report restore(Backend& b, const std::wstring& path, const std::function<bool(const State&)>& onlyIf = {}) {
	Report r;
	NamedLock lock;
	State s;
	if (!fileExists(path)) return r;
	if (!loadState(path, s)) {
		r.line(L"state file is not a native-lock state file; left alone");
		return r;
	}
	if (onlyIf && !onlyIf(s)) return r;
	std::vector<Entry> remaining;
	for (const auto& e: s.entries) {
		Value cur;
		if (!b.read(e.knob, e.scope, cur)) {
			r.failed++;
			remaining.push_back(e);
			r.line(std::wstring(knobName(e.knob)) + L": could not read; kept for the next attempt");
			continue;
		}
		if (cur.same(e.original)) continue;
		if (!cur.same(e.applied)) {
			r.kept++;
			r.line(std::wstring(knobName(e.knob)) + L": changed to " + cur.text() + L" meanwhile; left as is");
			continue;
		}
		if (b.write(e.knob, e.scope, e.original)) {
			r.restored++;
			r.line(std::wstring(knobName(e.knob)) + L": restored " + e.original.text());
		} else {
			r.failed++;
			remaining.push_back(e);
			r.line(std::wstring(knobName(e.knob)) + L": could not restore " + e.original.text());
		}
	}
	b.commit();
	if (remaining.empty()) DeleteFileW(path.c_str());
	else {
		s.entries = remaining;
		writeFileText(path, serialize(s));
	}
	return r;
}

// Restores a state file whose owner is no longer running (crash recovery at start).
inline Report restoreStale(Backend& b, const std::wstring& path, const AliveFn& alive = processAlive) {
	return restore(b, path, [&](const State& s) { return !alive(s.ownerPid, s.ownerCreated); });
}

// Restores a state file owned by `pid` (launcher / guardian after that process ended).
inline Report restoreOwnedBy(Backend& b, const std::wstring& path, DWORD pid) {
	return restore(b, path, [pid](const State& s) { return s.ownerPid == pid; });
}

// Records the originals, then changes the settings. Only `knobs` are considered.
inline Report apply(Backend& b, const std::wstring& path, DWORD pid, std::uint64_t created,
                    const std::vector<Knob>& knobs, const AliveFn& alive = processAlive) {
	Report r;
	State existing;
	if (fileExists(path) && loadState(path, existing)) {
		bool mine = existing.ownerPid == pid && existing.ownerCreated == created;
		if (!mine && alive(existing.ownerPid, existing.ownerCreated)) {
			r.busy = true;
			r.line(L"another QmlHost (pid " + std::to_wstring(existing.ownerPid) + L") owns the native lock settings");
			return r;
		}
		auto rr = restore(b, path); // stale (or our own earlier apply): back to the originals first
		for (const auto& l: rr.lines) r.line(l);
		if (rr.failed > 0) {
			r.failed = rr.failed;
			r.line(L"stale settings could not all be restored; not applying");
			return r;
		}
	}
	NamedLock lock;
	State s;
	s.ownerPid = pid;
	s.ownerCreated = created;
	auto ms = b.modernStandby();
	for (auto k: knobs) {
		Entry e;
		e.knob = k;
		e.scope = b.scope(k);
		if (isPowerKnob(k) && e.scope.empty()) {
			r.line(std::wstring(knobName(k)) + L": no active power scheme");
			continue;
		}
		if (!b.read(k, e.scope, e.original)) {
			r.line(std::wstring(knobName(k)) + L": could not read; left alone");
			continue;
		}
		if (!desiredValue(k, e.original, ms, e.applied)) continue;
		s.entries.push_back(e);
	}
	if (s.entries.empty()) return r;
	// The originals go to disk before anything is changed.
	if (!writeFileText(path, serialize(s))) {
		r.stateWriteFailed = true;
		r.line(L"could not write the state file; nothing changed");
		return r;
	}
	std::vector<Entry> done;
	for (const auto& e: s.entries) {
		if (b.write(e.knob, e.scope, e.applied)) {
			done.push_back(e);
			r.applied++;
			r.line(std::wstring(knobName(e.knob)) + L": " + e.original.text() + L" -> " + e.applied.text());
		} else {
			r.failed++;
			r.line(std::wstring(knobName(e.knob)) + L": could not change (access denied or policy); left " + e.original.text());
		}
	}
	b.commit();
	if (done.size() != s.entries.size()) {
		s.entries = done;
		if (done.empty()) DeleteFileW(path.c_str());
		else writeFileText(path, serialize(s));
	}
	return r;
}

// ---- real backend: HKCU registry + the active power scheme -----------------------------------

// {0E796BDB-100D-47D6-A2D5-F7D2DAA51F51} CONSOLELOCK in SUB_NONE {FEA3413E-7E05-4911-9A71-700331F1C294}
constexpr GUID kConsoleLock = {0x0e796bdb, 0x100d, 0x47d6, {0xa2, 0xd5, 0xf7, 0xd2, 0xda, 0xa5, 0x1f, 0x51}};
constexpr GUID kSubNone = {0xfea3413e, 0x7e05, 0x4911, {0x9a, 0x71, 0x70, 0x03, 0x31, 0xf1, 0xc2, 0x94}};

struct RegLocation {
	const wchar_t* key;
	const wchar_t* name;
};

inline RegLocation regLocation(Knob k) {
	switch (k) {
	case Knob::DisableLockWorkstation: return {L"Software\\Microsoft\\Windows\\CurrentVersion\\Policies\\System", L"DisableLockWorkstation"};
	case Knob::ScreenSaverIsSecure: return {L"Control Panel\\Desktop", L"ScreenSaverIsSecure"};
	case Knob::DynamicLock: return {L"Software\\Microsoft\\Windows NT\\CurrentVersion\\Winlogon", L"EnableGoodbye"};
	case Knob::DelayLockInterval: return {L"Control Panel\\Desktop", L"DelayLockInterval"};
	default: return {nullptr, nullptr};
	}
}

inline std::wstring guidText(const GUID& g) {
	wchar_t buf[64];
	StringFromGUID2(g, buf, 64);
	return buf;
}

inline bool guidFrom(const std::wstring& s, GUID& g) {
	return CLSIDFromString(s.c_str(), &g) == NOERROR;
}

inline bool readRegistry(HKEY root, const wchar_t* key, const wchar_t* name, Value& out) {
	out = Value {};
	DWORD type = 0;
	DWORD size = 0;
	auto rc = RegGetValueW(root, key, name, RRF_RT_ANY | RRF_NOEXPAND, &type, nullptr, &size);
	if (rc == ERROR_FILE_NOT_FOUND || rc == ERROR_PATH_NOT_FOUND) return true;
	if (rc != ERROR_SUCCESS && rc != ERROR_MORE_DATA) return false;
	std::vector<BYTE> data(size + sizeof(wchar_t) * 2, 0);
	size = static_cast<DWORD>(data.size());
	rc = RegGetValueW(root, key, name, RRF_RT_ANY | RRF_NOEXPAND, &type, data.data(), &size);
	if (rc != ERROR_SUCCESS) return false;
	out.exists = true;
	out.type = type;
	if (type == REG_DWORD && size >= 4) out.dw = *reinterpret_cast<DWORD*>(data.data());
	else if (type == REG_SZ || type == REG_EXPAND_SZ) {
		out.type = REG_SZ;
		out.sz = reinterpret_cast<const wchar_t*>(data.data());
	} else if (type == REG_QWORD && size >= 8) {
		out.type = REG_DWORD;
		out.dw = static_cast<DWORD>(*reinterpret_cast<std::uint64_t*>(data.data()));
	}
	return true;
}

class Win32Backend: public Backend {
public:
	std::wstring scope(Knob k) override {
		if (!isPowerKnob(k)) return {};
		GUID* active = nullptr;
		if (PowerGetActiveScheme(nullptr, &active) != ERROR_SUCCESS || !active) return {};
		auto s = guidText(*active);
		LocalFree(active);
		return s;
	}

	bool read(Knob k, const std::wstring& scope, Value& out) override {
		if (isPowerKnob(k)) {
			GUID scheme {};
			if (!guidFrom(scope, scheme)) return false;
			DWORD v = 0;
			auto rc = k == Knob::ConsoleLockAC ? PowerReadACValueIndex(nullptr, &scheme, &kSubNone, &kConsoleLock, &v)
			                                   : PowerReadDCValueIndex(nullptr, &scheme, &kSubNone, &kConsoleLock, &v);
			if (rc != ERROR_SUCCESS) return false;
			out = Value::dword(v);
			return true;
		}
		auto loc = regLocation(k);
		return readRegistry(HKEY_CURRENT_USER, loc.key, loc.name, out);
	}

	bool write(Knob k, const std::wstring& scope, const Value& v) override {
		if (isPowerKnob(k)) {
			GUID scheme {};
			if (!guidFrom(scope, scheme) || !v.exists) return false;
			auto rc = k == Knob::ConsoleLockAC ? PowerWriteACValueIndex(nullptr, &scheme, &kSubNone, &kConsoleLock, v.dw)
			                                   : PowerWriteDCValueIndex(nullptr, &scheme, &kSubNone, &kConsoleLock, v.dw);
			if (rc == ERROR_SUCCESS) this->powerDirty = true;
			return rc == ERROR_SUCCESS;
		}
		auto loc = regLocation(k);
		bool ok = false;
		if (!v.exists) {
			auto rc = RegDeleteKeyValueW(HKEY_CURRENT_USER, loc.key, loc.name);
			ok = rc == ERROR_SUCCESS || rc == ERROR_FILE_NOT_FOUND || rc == ERROR_PATH_NOT_FOUND;
		} else {
			HKEY h = nullptr;
			if (RegCreateKeyExW(HKEY_CURRENT_USER, loc.key, 0, nullptr, 0, KEY_SET_VALUE, nullptr, &h, nullptr) != ERROR_SUCCESS) return false;
			if (v.type == REG_SZ) {
				ok = RegSetValueExW(h, loc.name, 0, REG_SZ, reinterpret_cast<const BYTE*>(v.sz.c_str()),
				                    static_cast<DWORD>((v.sz.size() + 1) * sizeof(wchar_t))) == ERROR_SUCCESS;
			} else {
				ok = RegSetValueExW(h, loc.name, 0, REG_DWORD, reinterpret_cast<const BYTE*>(&v.dw), sizeof(DWORD)) == ERROR_SUCCESS;
			}
			RegCloseKey(h);
		}
		if (ok && k == Knob::ScreenSaverIsSecure) {
			// The registry value is what Windows reads at the next start; this applies it now.
			BOOL secure = v.exists && ((v.type == REG_SZ && v.sz != L"0" && !v.sz.empty()) || (v.type == REG_DWORD && v.dw != 0));
			SystemParametersInfoW(SPI_SETSCREENSAVESECURE, secure, nullptr, 0);
			this->desktopDirty = true;
		}
		if (ok && k == Knob::DelayLockInterval) this->desktopDirty = true;
		return ok;
	}

	void commit() override {
		if (this->powerDirty) {
			GUID* active = nullptr;
			if (PowerGetActiveScheme(nullptr, &active) == ERROR_SUCCESS && active) {
				PowerSetActiveScheme(nullptr, active); // = powercfg /SETACTIVE SCHEME_CURRENT
				LocalFree(active);
			}
		}
		if (this->desktopDirty) {
			DWORD_PTR result = 0;
			SendMessageTimeoutW(HWND_BROADCAST, WM_SETTINGCHANGE, 0, reinterpret_cast<LPARAM>(L"Control Panel\\Desktop"),
			                    SMTO_ABORTIFHUNG | SMTO_NOTIMEOUTIFNOTHUNG, 500, &result);
		}
		this->powerDirty = this->desktopDirty = false;
	}

	bool modernStandby() override {
		SYSTEM_POWER_CAPABILITIES caps {};
		if (CallNtPowerInformation(SystemPowerCapabilities, nullptr, 0, &caps, sizeof(caps)) != 0) return false;
		return caps.AoAc != FALSE;
	}

private:
	bool powerDirty = false;
	bool desktopDirty = false;
};

// ---- fake backend: a text file (tests, QMLHOST_NATIVE_LOCK_FAKE) ---------------------------------
// Lines: <knob>\t<scope|->\t<exists>\t<type>\t<dw>\t<sz hex>; "scope\t<guid>" = active scheme;
// "modernstandby\t1"; "deny\t<knob>" = writes to that knob fail.
class FileBackend: public Backend {
public:
	explicit FileBackend(std::wstring path): path(std::move(path)) {}

	std::wstring scope(Knob k) override {
		if (!isPowerKnob(k)) return {};
		this->load();
		return this->activeScheme;
	}
	bool read(Knob k, const std::wstring& scope, Value& out) override {
		this->load();
		out = Value {};
		for (const auto& r: this->rows)
			if (r.knob == k && r.scope == scope) out = r.value;
		if (isPowerKnob(k) && !out.exists) out = Value::dword(1); // power values always exist (default: lock on wake)
		this->reads++;
		return true;
	}
	bool write(Knob k, const std::wstring& scope, const Value& v) override {
		this->load();
		if (this->onWrite) this->onWrite(k, v);
		for (auto d: this->denied)
			if (d == k) return false;
		bool found = false;
		for (auto& r: this->rows) {
			if (r.knob == k && r.scope == scope) {
				r.value = v;
				found = true;
			}
		}
		if (!found) this->rows.push_back(Row {k, scope, v});
		this->writes++;
		return this->save();
	}
	void commit() override { this->commits++; }
	bool modernStandby() override {
		this->load();
		return this->ms;
	}

	// Test setup.
	void set(Knob k, const std::wstring& scope, const Value& v) {
		this->load();
		bool found = false;
		for (auto& r: this->rows)
			if (r.knob == k && r.scope == scope) {
				r.value = v;
				found = true;
			}
		if (!found) this->rows.push_back(Row {k, scope, v});
		this->save();
	}
	void setActiveScheme(const std::wstring& s) {
		this->load();
		this->activeScheme = s;
		this->save();
	}
	void setModernStandby(bool on) {
		this->load();
		this->ms = on;
		this->save();
	}
	void deny(Knob k) {
		this->load();
		this->denied.push_back(k);
		this->save();
	}
	Value get(Knob k, const std::wstring& scope = {}) {
		Value v;
		this->read(k, scope, v);
		return v;
	}

	int writes = 0;
	int reads = 0;
	int commits = 0;
	std::function<void(Knob, const Value&)> onWrite;

private:
	struct Row {
		Knob knob;
		std::wstring scope;
		Value value;
	};
	void load() {
		this->rows.clear();
		this->denied.clear();
		this->activeScheme.clear();
		this->ms = false;
		std::wstring text;
		if (!readFileText(this->path, text)) return;
		size_t start = 0;
		while (start < text.size()) {
			auto end = text.find(L'\n', start);
			auto line = text.substr(start, end == std::wstring::npos ? std::wstring::npos : end - start);
			start = end == std::wstring::npos ? text.size() : end + 1;
			auto p = splitTabs(line);
			if (p.size() >= 2 && p[0] == L"scope") this->activeScheme = p[1];
			else if (p.size() >= 2 && p[0] == L"modernstandby") this->ms = p[1] == L"1";
			else if (p.size() >= 2 && p[0] == L"deny") {
				Knob k;
				if (knobFromName(p[1], k)) this->denied.push_back(k);
			} else if (p.size() >= 6) {
				Row r;
				if (!knobFromName(p[0], r.knob)) continue;
				r.scope = p[1] == L"-" ? std::wstring() : p[1];
				r.value = parseValue(p, 2);
				this->rows.push_back(r);
			}
		}
	}
	bool save() {
		std::wstring out;
		if (!this->activeScheme.empty()) out += L"scope\t" + this->activeScheme + L"\n";
		if (this->ms) out += L"modernstandby\t1\n";
		for (auto d: this->denied) out += std::wstring(L"deny\t") + knobName(d) + L"\n";
		for (const auto& r: this->rows)
			out += std::wstring(knobName(r.knob)) + L"\t" + (r.scope.empty() ? std::wstring(L"-") : r.scope) + L"\t" + valueFields(r.value) + L"\n";
		return writeFileText(this->path, out);
	}

	std::wstring path;
	std::vector<Row> rows;
	std::vector<Knob> denied;
	std::wstring activeScheme;
	bool ms = false;
};

// ---- locations ----------------------------------------------------------------------------------

inline std::wstring envValue(const wchar_t* name) {
	wchar_t buf[32768];
	auto n = GetEnvironmentVariableW(name, buf, 32768);
	return n > 0 && n < 32768 ? std::wstring(buf, n) : std::wstring();
}

// %LOCALAPPDATA%\DesktopStudio\qmlhost\native-lock-state.txt (QMLHOST_NATIVE_LOCK_STATE overrides).
inline std::wstring defaultStatePath() {
	auto over = envValue(L"QMLHOST_NATIVE_LOCK_STATE");
	if (!over.empty()) return over;
	auto local = envValue(L"LOCALAPPDATA");
	if (local.empty()) return {};
	return local + L"\\DesktopStudio\\qmlhost\\native-lock-state.txt";
}

// The real backend, or FileBackend when QMLHOST_NATIVE_LOCK_FAKE names a file (tests).
inline Backend* defaultBackend() {
	static Win32Backend real;
	static FileBackend* fake = nullptr;
	auto f = envValue(L"QMLHOST_NATIVE_LOCK_FAKE");
	if (!f.empty()) {
		if (!fake) fake = new FileBackend(f);
		return fake;
	}
	return &real;
}

} // namespace qmlhost::locksettings
