#pragma once
// Included inside main.cpp's anonymous namespace: <csignal>, <exception> and <dbghelp.h> are
// included at the top of main.cpp.

// The runtime's lifecycle bookkeeping:
//  - runtime.log beside the profile gets one line for every start, every exit and why, and every
//    recovery step, so "the bars disappeared at 08:24" can be traced afterwards;
//  - crash.log gets the build identity and return addresses of every crash, and a minidump goes to
//    %LOCALAPPDATA%\DesktopStudio\crashes (the newest five are kept);
//  - the rules for which profile file to load, and when a runtime may replace another copy.
namespace lifecycle
{
// WM_CLOSE wParam values that tell the runtime who asked it to close (lParam: the asking process).
constexpr WPARAM CloseByStop = 0x5D570001, CloseByTakeover = 0x5D570002;
// Exit code of a runtime that Runtime.exe --stop had to end because it did not respond.
constexpr DWORD StopTerminatedCode = 0xDEAD;
// The runtime's own control-window timers and notification icon (clear of the main timer table).
constexpr UINT_PTR NoticeTimer = 0x5D01, WatchRetryTimer = 0x5D02;
constexpr UINT NoticeIconId = 0x5D57;
constexpr size_t ProfileByteLimit = 4u * 1024 * 1024;
constexpr int KeptDumps = 5;

// The native-taskbar lifecycle test hangs a runtime on purpose to check that --stop still frees the
// taskbar. Only a runtime started with DESKTOPSTUDIO_TEST_HANG=1 in its environment registers it.
inline UINT testHangMessage = 0;
inline void registerTestHooks()
{
    wchar_t value[8] = {};
    if (GetEnvironmentVariableW(L"DESKTOPSTUDIO_TEST_HANG", value, 8) == 1 && value[0] == L'1')
        testHangMessage = RegisterWindowMessageW(L"DesktopStudio.Test.HangRuntime.1");
}
inline std::wstring logFile;
inline void log(const std::wstring &line)
{
    appendLogLine(logFile, L"[" + std::to_wstring(GetCurrentProcessId()) + L"] " + line);
}

// Which build is running: version.txt from the build, the image's link time stamp and its CodeView
// (PDB) signature, so a crash offset can be matched to the exact binary and its symbols.
// build.ps1 defines DESKTOPSTUDIO_BUILD_VERSION as a string literal (DS_VERSION_STRING from the
// generated desktop-studio-version.h).
#ifdef DESKTOPSTUDIO_BUILD_VERSION
#define DESKTOPSTUDIO_VERSION_TEXT DESKTOPSTUDIO_BUILD_VERSION
#else
#define DESKTOPSTUDIO_VERSION_TEXT "development"
#endif
struct BuildIdentity
{
    // version.txt beside the binary when present, else the version compiled in by build.ps1.
    char version[40] = DESKTOPSTUDIO_VERSION_TEXT;
    DWORD stamp = 0, imageSize = 0;
    char pdb[48] = "none";
};
inline BuildIdentity build;
inline void readBuildIdentity()
{
    std::string text;
    if (readBytes(join(binDir(), L"version.txt"), text, 64))
    {
        while (!text.empty() && (text.back() == '\n' || text.back() == '\r' || text.back() == ' '))
            text.pop_back();
        if (!text.empty())
            snprintf(build.version, sizeof(build.version), "%s", text.c_str());
    }
    auto *base = reinterpret_cast<const BYTE *>(GetModuleHandleW(nullptr));
    auto *dos = reinterpret_cast<const IMAGE_DOS_HEADER *>(base);
    if (!base || dos->e_magic != IMAGE_DOS_SIGNATURE)
        return;
    auto *nt = reinterpret_cast<const IMAGE_NT_HEADERS *>(base + dos->e_lfanew);
    build.stamp = nt->FileHeader.TimeDateStamp;
    build.imageSize = nt->OptionalHeader.SizeOfImage;
    const auto &entry = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_DEBUG];
    if (!entry.VirtualAddress || !entry.Size)
        return;
    auto *debug = reinterpret_cast<const IMAGE_DEBUG_DIRECTORY *>(base + entry.VirtualAddress);
    for (DWORD i = 0; i < entry.Size / sizeof(IMAGE_DEBUG_DIRECTORY); ++i)
    {
        if (debug[i].Type != IMAGE_DEBUG_TYPE_CODEVIEW || !debug[i].AddressOfRawData || debug[i].SizeOfData < 24)
            continue;
        auto *cv = base + debug[i].AddressOfRawData;
        if (memcmp(cv, "RSDS", 4) != 0)
            continue;
        GUID g;
        DWORD age;
        memcpy(&g, cv + 4, sizeof(g));
        memcpy(&age, cv + 20, sizeof(age));
        snprintf(build.pdb, sizeof(build.pdb), "%08lX%04X%04X%02X%02X%02X%02X%02X%02X%02X%02X%lX", g.Data1, g.Data2,
                 g.Data3, g.Data4[0], g.Data4[1], g.Data4[2], g.Data4[3], g.Data4[4], g.Data4[5], g.Data4[6],
                 g.Data4[7], age);
        break;
    }
}
inline std::wstring describeBuild()
{
    wchar_t text[160];
    swprintf(text, 160, L"version %hs, image stamp %08lX size %lX, pdb %hs", build.version, build.stamp,
             build.imageSize, build.pdb);
    return text;
}

// ---- Crash records ---------------------------------------------------------------------------
using DumpWriter = BOOL(WINAPI *)(HANDLE, DWORD, HANDLE, MINIDUMP_TYPE, PMINIDUMP_EXCEPTION_INFORMATION,
                                  PMINIDUMP_USER_STREAM_INFORMATION, PMINIDUMP_CALLBACK_INFORMATION);
inline DumpWriter writeDump = nullptr;
// Fixed buffers: the crash path avoids the heap where it can.
inline wchar_t crashLogPath[2048] = {}, crashDumpFolder[2048] = {};
inline volatile LONG recording = 0;

inline void timestampUtc(char *out, size_t size, bool forFileName)
{
    SYSTEMTIME t;
    GetSystemTime(&t);
    snprintf(out, size, forFileName ? "%04u%02u%02u-%02u%02u%02u-%03u" : "%04u-%02u-%02uT%02u:%02u:%02u.%03uZ", t.wYear,
             t.wMonth, t.wDay, t.wHour, t.wMinute, t.wSecond, t.wMilliseconds);
}
// Keep the newest `keep` dumps (their names sort by time) and delete the rest.
inline int pruneDumps(const std::wstring &folder, int keep)
{
    std::vector<std::wstring> names;
    WIN32_FIND_DATAW found;
    HANDLE search = FindFirstFileW(join(folder, L"crash-*.dmp").c_str(), &found);
    if (search != INVALID_HANDLE_VALUE)
    {
        do
            if (!(found.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY))
                names.push_back(found.cFileName);
        while (FindNextFileW(search, &found));
        FindClose(search);
    }
    std::sort(names.begin(), names.end());
    int removed = 0;
    for (size_t i = 0; i + size_t(std::max(keep, 0)) < names.size(); ++i)
        removed += DeleteFileW(join(folder, names[i]).c_str()) ? 1 : 0;
    return removed;
}
// Where crash.log and the dumps go; also loads dbghelp now, not while the process is failing.
inline void prepareCrashRecords(const std::wstring &logFolder, const std::wstring &dumpFolder)
{
    wcsncpy(crashLogPath, logFolder.empty() ? L"" : join(logFolder, L"crash.log").c_str(), std::size(crashLogPath) - 1);
    wcsncpy(crashDumpFolder, dumpFolder.c_str(), std::size(crashDumpFolder) - 1);
    if (!writeDump)
        if (HMODULE help = LoadLibraryExW(L"dbghelp.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32))
            writeDump = reinterpret_cast<DumpWriter>(reinterpret_cast<void *>(GetProcAddress(help, "MiniDumpWriteDump")));
}
// Writes a minidump into the crash folder; returns its file name (empty on failure).
inline std::wstring writeMiniDump(EXCEPTION_POINTERS *info)
{
    if (!writeDump || !crashDumpFolder[0])
        return {};
    CreateDirectoryW(crashDumpFolder, nullptr);
    pruneDumps(crashDumpFolder, KeptDumps - 1);
    char stamp[40];
    timestampUtc(stamp, sizeof(stamp), true);
    wchar_t name[96];
    swprintf(name, 96, L"crash-%hs-%lu.dmp", stamp, GetCurrentProcessId());
    const std::wstring path = join(crashDumpFolder, name);
    HANDLE file = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE)
        return {};
    MINIDUMP_EXCEPTION_INFORMATION exception{GetCurrentThreadId(), info, FALSE};
    const BOOL ok = writeDump(GetCurrentProcess(), GetCurrentProcessId(), file,
                              MINIDUMP_TYPE(MiniDumpWithThreadInfo | MiniDumpWithIndirectlyReferencedMemory |
                                            MiniDumpWithUnloadedModules),
                              info ? &exception : nullptr, nullptr, nullptr);
    CloseHandle(file);
    if (!ok)
    {
        DeleteFileW(path.c_str());
        return {};
    }
    return name;
}
// One crash record: build identity, code, faulting offset and the return addresses inside the
// image, then a minidump. `kind` names failures that raise no exception (terminate, abort...).
inline void recordCrash(EXCEPTION_POINTERS *info, const char *kind, DWORD code)
{
    if (InterlockedExchange(&recording, 1))
        return;
    void *frames[48]{};
    const USHORT count = RtlCaptureStackBackTrace(0, 48, frames, nullptr);
    const auto base = reinterpret_cast<uintptr_t>(GetModuleHandleW(nullptr));
    const auto address = info ? reinterpret_cast<uintptr_t>(info->ExceptionRecord->ExceptionAddress) : 0;
    if (info)
        code = info->ExceptionRecord->ExceptionCode;
    const std::wstring dump = writeMiniDump(info);
    if (crashLogPath[0])
    {
        WIN32_FILE_ATTRIBUTE_DATA size{};
        if (GetFileAttributesExW(crashLogPath, GetFileExInfoStandard, &size) && size.nFileSizeLow > 256 * 1024)
        {
            wchar_t older[2056];
            swprintf(older, std::size(older), L"%ls.1", crashLogPath);
            MoveFileExW(crashLogPath, older, MOVEFILE_REPLACE_EXISTING);
        }
        HANDLE file = CreateFileW(crashLogPath, FILE_APPEND_DATA, FILE_SHARE_READ, nullptr, OPEN_ALWAYS,
                                  FILE_ATTRIBUTE_NORMAL, nullptr);
        if (file != INVALID_HANDLE_VALUE)
        {
            char stamp[40], line[512];
            timestampUtc(stamp, sizeof(stamp), false);
            DWORD written = 0;
            int n = snprintf(line, sizeof(line),
                             "%s crash kind=%s code=%08lx at +%llx version=%s image=%08lx size=%lx pdb=%s pid=%lu tid=%lu dump=%ls\r\n",
                             stamp, kind, code,
                             (unsigned long long)(address >= base && address < base + build.imageSize ? address - base : address),
                             build.version, build.stamp, build.imageSize, build.pdb, GetCurrentProcessId(),
                             GetCurrentThreadId(), dump.empty() ? L"none" : dump.c_str());
            WriteFile(file, line, DWORD(std::max(n, 0)), &written, nullptr);
            for (USHORT i = 0; i < count; i++)
            {
                const auto at = reinterpret_cast<uintptr_t>(frames[i]);
                if (at < base || at > base + build.imageSize)
                    continue;
                n = snprintf(line, sizeof(line), "  +%llx\r\n", (unsigned long long)(at - base));
                WriteFile(file, line, DWORD(n), &written, nullptr);
            }
            CloseHandle(file);
        }
    }
    wchar_t text[160];
    swprintf(text, 160, L"exit: crash (%hs, code 0x%08lX)", kind, code);
    log(text);
    InterlockedExchange(&recording, 0);
}
inline LONG WINAPI unhandledException(EXCEPTION_POINTERS *info)
{
    recordCrash(info, "exception", 0);
    return EXCEPTION_CONTINUE_SEARCH;
}
// Failures that raise no exception end the process with a crash status, so the recovery helper
// treats them like any other crash (restores the taskbar, relaunches within its limit).
[[noreturn]] inline void fatal(const char *kind)
{
    constexpr DWORD FailFast = 0xC0000409;
    recordCrash(nullptr, kind, FailFast);
    TerminateProcess(GetCurrentProcess(), FailFast);
    for (;;)
        Sleep(INFINITE);
}
inline void onTerminate() { fatal("std::terminate"); }
inline void onPurecall() { fatal("pure virtual call"); }
inline void onInvalidParameter(const wchar_t *, const wchar_t *, const wchar_t *, unsigned, uintptr_t)
{
    fatal("invalid CRT parameter");
}
inline void onAbort(int) { fatal("abort"); }
inline void installCrashHandlers()
{
    SetUnhandledExceptionFilter(unhandledException);
    std::set_terminate(onTerminate);
    _set_purecall_handler(onPurecall);
    _set_invalid_parameter_handler(onInvalidParameter);
    signal(SIGABRT, onAbort);
}

// ---- Profile loading -------------------------------------------------------------------------
struct LoadedProfile
{
    Profile profile;
    std::string bytes;
    std::wstring source;
};
// The files tried in order: the profile, Studio's last good save, then the copy the runtime last
// loaded successfully.
inline std::vector<std::wstring> profileCandidates(const std::wstring &file)
{
    return {file, file + L".lastgood", file + L".lastloaded"};
}
inline bool parseProfileFile(const std::wstring &file, LoadedProfile &out, std::wstring &problem)
{
    std::string bytes;
    DWORD error = 0;
    if (!readBytes(file, bytes, ProfileByteLimit, &error))
    {
        WIN32_FILE_ATTRIBUTE_DATA info{};
        const bool exists = GetFileAttributesExW(file.c_str(), GetFileExInfoStandard, &info) != FALSE;
        const unsigned long long size = exists ? (unsigned long long)info.nFileSizeHigh << 32 | info.nFileSizeLow : 0;
        problem = !exists                    ? L"not found"
                  : size > ProfileByteLimit  ? L"larger than 4 MB"
                                             : L"could not be read (error " + std::to_wstring(error) + L")";
        return false;
    }
    try
    {
        out.profile = profileFrom(bytes);
        out.bytes = std::move(bytes);
        out.source = file;
        return true;
    }
    catch (const std::exception &e)
    {
        problem = L"rejected: " + wide(e.what());
    }
    catch (...)
    {
        problem = L"rejected";
    }
    return false;
}
// Loads the first usable candidate. `problems` gets one "file: reason" entry per file skipped.
inline bool loadProfile(const std::wstring &file, LoadedProfile &out, std::wstring &problems)
{
    for (const auto &candidate : profileCandidates(file))
    {
        std::wstring problem;
        if (parseProfileFile(candidate, out, problem))
            return true;
        if (!problems.empty())
            problems += L"; ";
        problems += filebase(candidate) + L" " + problem;
    }
    return false;
}
// Keep a copy of a profile the runtime accepted, for the next start if the profile breaks.
inline void rememberLoaded(const std::wstring &file, const std::string &bytes)
{
    const auto copy = file + L".lastloaded";
    std::string existing;
    if (readBytes(copy, existing, ProfileByteLimit) && existing == bytes)
        return;
    writeAtomic(copy, bytes);
}

// ---- Which copy runs -------------------------------------------------------------------------
inline std::wstring normalizedFolder(const std::wstring &path)
{
    std::wstring full(32768, L'\0');
    DWORD n = GetFullPathNameW(path.c_str(), DWORD(full.size()), full.data(), nullptr);
    full.resize(n && n < 32768 ? n : 0);
    if (full.empty())
        full = path;
    while (full.size() > 3 && (full.back() == L'\\' || full.back() == L'/'))
        full.pop_back();
    return full;
}
inline std::wstring installedFolder()
{
    wchar_t base[MAX_PATH];
    DWORD n = GetEnvironmentVariableW(L"LOCALAPPDATA", base, MAX_PATH);
    return n && n < MAX_PATH ? join(base, L"Programs\\DesktopStudio") : std::wstring();
}
inline bool sameFolder(const std::wstring &a, const std::wstring &b)
{
    return !a.empty() && !b.empty() && _wcsicmp(normalizedFolder(a).c_str(), normalizedFolder(b).c_str()) == 0;
}
// Whether a runtime image belongs to the installed copy (%LOCALAPPDATA%\Programs\DesktopStudio).
inline bool installedCopy(const std::wstring &image, const std::wstring &installed)
{
    return sameFolder(dirname(image), installed);
}
// When another copy's runtime already runs this desktop, may this one replace it? The installed
// copy always wins; a development or other copy never replaces the installed one unless asked
// with --takeover; between two other copies the sign-in entry (--startup) wins.
inline bool mayReplace(const std::wstring &mine, const std::wstring &theirs, bool startup, bool takeover,
                       const std::wstring &installed)
{
    if (takeover || installedCopy(mine, installed))
        return true;
    if (installedCopy(theirs, installed))
        return false;
    return startup;
}

// ---- Notices ---------------------------------------------------------------------------------
// A notification-area message, for problems the user would otherwise only notice as missing bars.
inline bool showNotice(HWND owner, const std::wstring &title, const std::wstring &text)
{
    NOTIFYICONDATAW n{};
    n.cbSize = sizeof(n);
    n.hWnd = owner;
    n.uID = NoticeIconId;
    n.uFlags = NIF_ICON | NIF_TIP | NIF_INFO;
    n.hIcon = LoadIconW(GetModuleHandleW(nullptr), MAKEINTRESOURCEW(102));
    n.dwInfoFlags = NIIF_WARNING;
    wcsncpy(n.szTip, L"Desktop Studio", std::size(n.szTip) - 1);
    wcsncpy(n.szInfoTitle, title.c_str(), std::size(n.szInfoTitle) - 1);
    wcsncpy(n.szInfo, text.c_str(), std::size(n.szInfo) - 1);
    return Shell_NotifyIconW(NIM_ADD, &n) || Shell_NotifyIconW(NIM_MODIFY, &n);
}
inline void hideNotice(HWND owner)
{
    NOTIFYICONDATAW n{};
    n.cbSize = sizeof(n);
    n.hWnd = owner;
    n.uID = NoticeIconId;
    Shell_NotifyIconW(NIM_DELETE, &n);
}
// For a runtime about to exit without any window of its own: show the notice for a few seconds.
inline void noticeBeforeExit(const std::wstring &title, const std::wstring &text)
{
    HWND owner = CreateWindowExW(0, L"STATIC", L"Desktop Studio notice", WS_POPUP, 0, 0, 0, 0, HWND_MESSAGE, nullptr,
                                 GetModuleHandleW(nullptr), nullptr);
    if (!owner)
        return;
    bool shown = false;
    // At sign-in the notification area may not be ready yet.
    for (int attempt = 0; attempt < 20 && !(shown = showNotice(owner, title, text)); ++attempt)
        Sleep(1000);
    if (shown)
    {
        const ULONGLONG until = GetTickCount64() + 8000;
        MSG msg;
        while (GetTickCount64() < until)
        {
            MsgWaitForMultipleObjects(0, nullptr, FALSE, 200, QS_ALLINPUT);
            while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE))
                DispatchMessageW(&msg);
        }
        hideNotice(owner);
    }
    DestroyWindow(owner);
}

// ---- Stopping a running copy ------------------------------------------------------------------
// Ask the runtime that owns `existing` to close; end it if it does not, then release anything it
// still holds. Returns 0 once no Explorer taskbar carries a Desktop Studio hide mark, 9 otherwise.
inline int stopRunning(HWND existing)
{
    DWORD pid = 0;
    GetWindowThreadProcessId(existing, &pid);
    HANDLE process = OpenProcess(SYNCHRONIZE | PROCESS_TERMINATE | PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    DWORD_PTR result = 0;
    const bool answered = SendMessageTimeoutW(existing, WM_CLOSE, CloseByStop, LPARAM(GetCurrentProcessId()),
                                              SMTO_ABORTIFHUNG, 5000, &result) != 0;
    bool ended = !process || WaitForSingleObject(process, answered ? 10000 : 3000) == WAIT_OBJECT_0;
    if (!ended)
    {
        log(L"stop: runtime " + std::to_wstring(pid) + (answered ? L" accepted the close but did not exit" : L" is not responding") +
            L"; ending it");
        ended = TerminateProcess(process, StopTerminatedCode) && WaitForSingleObject(process, 5000) == WAIT_OBJECT_0;
    }
    if (process)
        CloseHandle(process);
    // The recovery helper normally restores the taskbar; repeat it here in case it was ended too.
    if (ended)
        NativeTaskbarLease::restoreIfStopped();
    const bool marked = NativeTaskbarLease::anyMarked();
    log(std::wstring(L"stop: ") + (ended ? L"runtime ended" : L"runtime could not be ended") +
        (marked ? L"; a Windows taskbar is still hidden" : L"; Windows taskbar released"));
    return marked ? 9 : 0;
}
} // namespace lifecycle
