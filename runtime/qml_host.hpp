#pragma once

// QML shells (docs\quickshell-plan.md §5, qmlhost\CONTRACT.md). For every shell folder
// <localDir>\qml-shells\<id>\ whose shell.json is enabled and acknowledged, the runtime runs
//   bin\QmlHost.exe --run <shellDir> --parent <runtime pid> --stop-event DesktopStudio.QmlHost.Stop.<id>
// Supervised like IslandProcess: up to three restarts after a crash (a run of over a minute resets
// the count), stopped by setting the event and ended 3 s later if it is still there. A recursive
// watch on qml-shells\ re-syncs when a manifest, a status file or a shell folder changes, so
// Studio's Enabled switch takes effect at once. A shell that another process already runs
// (Studio's "Run now" preview, seen through its status.json) is left to it and checked again later.
// Each host also watches --parent, so a runtime that dies takes its shells with it.
namespace qmlshells
{
constexpr wchar_t StopEventPrefix[] = L"DesktopStudio.QmlHost.Stop.";
constexpr size_t MaxHosts = 16; // the message loop waits on every host handle (64-handle limit)

struct Manifest
{
    std::wstring id, dir;
    // readable: shell.json was read and parsed, or is missing (then the folder is no shell). A file
    // being replaced or holding broken JSON is not readable and leaves the shell as it is.
    bool readable = false, enabled = false, acknowledged = false;
    // shell.json "hideWindowsTaskbar" (default true): while this shell runs, Windows' taskbar is
    // hidden on every display (qml_exclusive.hpp), because the shell brings its own bar.
    bool hideWindowsTaskbar = true;
    bool wanted() const { return readable && enabled && acknowledged; }
};

// Studio's QmlShells.ValidId: lowercase [a-z0-9-], at most 64 characters, not starting with '-'.
inline bool validId(const std::wstring &id)
{
    if (id.empty() || id.size() > 64 || id[0] == L'-')
        return false;
    for (wchar_t c : id)
        if (!((c >= L'a' && c <= L'z') || (c >= L'0' && c <= L'9') || c == L'-'))
            return false;
    return true;
}

// Studio's QmlShells.Root: DESKTOPSTUDIO_QML_SHELLS_ROOT, else %LOCALAPPDATA%\DesktopStudio\qml-shells.
inline std::wstring root()
{
    wchar_t value[MAX_PATH * 2];
    DWORD n = GetEnvironmentVariableW(L"DESKTOPSTUDIO_QML_SHELLS_ROOT", value, DWORD(std::size(value)));
    if (n && n < std::size(value))
    {
        wchar_t full[MAX_PATH * 2];
        DWORD m = GetFullPathNameW(value, DWORD(std::size(full)), full, nullptr);
        std::wstring path = m && m < std::size(full) ? std::wstring(full, m) : std::wstring(value, n);
        while (path.size() > 3 && (path.back() == L'\\' || path.back() == L'/'))
            path.pop_back();
        return path;
    }
    return join(localDir(), L"qml-shells");
}

inline Manifest readManifest(const std::wstring &folder, const std::wstring &id)
{
    Manifest m;
    m.id = id;
    m.dir = join(folder, id);
    std::string text;
    DWORD error = ERROR_SUCCESS;
    if (!readBytes(join(m.dir, L"shell.json"), text, 256 * 1024, &error))
    {
        // No manifest: not a shell (or one being removed). Anything else may be a write in progress.
        m.readable = error == ERROR_FILE_NOT_FOUND || error == ERROR_PATH_NOT_FOUND;
        return m;
    }
    try
    {
        auto doc = json::parse(text);
        if (doc.kind != json::Value::Object)
            return m;
        m.readable = true;
        m.enabled = doc.get("enabled").flag();
        m.acknowledged = doc.get("acknowledged").flag();
        m.hideWindowsTaskbar = doc.get("hideWindowsTaskbar").flag(true);
    }
    catch (...)
    {
    }
    return m;
}

// Shell folders in id order; dot folders (.import-*, .trash), links and invalid ids are skipped.
inline std::vector<Manifest> scan(const std::wstring &folder)
{
    std::vector<Manifest> out;
    WIN32_FIND_DATAW fd;
    HANDLE find = FindFirstFileExW(join(folder, L"*").c_str(), FindExInfoBasic, &fd, FindExSearchLimitToDirectories,
                                   nullptr, 0);
    if (find == INVALID_HANDLE_VALUE)
        return out;
    do
    {
        if (!(fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) || (fd.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT))
            continue;
        std::wstring id = fd.cFileName;
        if (validId(id))
            out.push_back(readManifest(folder, id));
    } while (FindNextFileW(find, &fd));
    FindClose(find);
    std::sort(out.begin(), out.end(), [](const Manifest &a, const Manifest &b) { return a.id < b.id; });
    return out;
}

// A change below qml-shells\ that can change what runs: a shell folder itself (added, removed,
// renamed), its shell.json or its status.json. Logs and the QML files are ignored.
inline bool relevantChange(std::wstring name)
{
    for (auto &c : name)
        c = wchar_t(towlower(c));
    if (name == L"*")
        return true;
    auto slash = name.find(L'\\');
    if (slash == std::wstring::npos)
        return true;
    auto rest = name.substr(slash + 1);
    return rest == L"shell.json" || rest == L"status.json";
}

// status.json names a live QmlHostCore.exe (not one of ours) that still runs this shell.
inline bool runningElsewhere(const std::wstring &dir)
{
    std::string text;
    if (!readBytes(join(dir, L"status.json"), text, 1024 * 1024))
        return false;
    DWORD pid = 0;
    try
    {
        auto doc = json::parse(text);
        if (doc.get("state").str() == "stopped")
            return false;
        int value = doc.get("pid").integer();
        pid = value > 0 ? DWORD(value) : 0;
    }
    catch (...)
    {
        return false;
    }
    if (!pid || pid == GetCurrentProcessId())
        return false;
    HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION | SYNCHRONIZE, FALSE, pid);
    if (!process)
        return false;
    bool alive = WaitForSingleObject(process, 0) == WAIT_TIMEOUT;
    wchar_t path[MAX_PATH * 2];
    DWORD size = DWORD(std::size(path));
    bool host = alive && QueryFullProcessImageNameW(process, 0, path, &size) &&
                _wcsicmp(filebase(std::wstring(path, size)).c_str(), L"QmlHostCore.exe") == 0;
    CloseHandle(process);
    return host;
}
} // namespace qmlshells

class QmlShellHosts
{
    struct Host
    {
        std::wstring dir;
        HANDLE process = nullptr, stop = nullptr;
        unsigned failures = 0;
        ULONGLONG started = 0, retryAt = 0, killAt = 0;
        // parked: not started again until the shell is turned off and on (it exited by itself, was
        // refused, or crashed more than three times).
        bool wanted = false, stopping = false, parked = false;
    };
    std::map<std::wstring, Host> hosts;
    std::wstring folder;
    HANDLE dir = INVALID_HANDLE_VALUE, dirEvent = nullptr, parentChange = INVALID_HANDLE_VALUE, timer = nullptr;
    OVERLAPPED ov{};
    std::array<DWORD, 4096> buffer{};
    bool armed = false, active = false, cappedLogged = false;

    static ULONGLONG now() { return GetTickCount64(); }
    void closeWatch()
    {
        if (dir != INVALID_HANDLE_VALUE)
        {
            if (armed)
            {
                CancelIoEx(dir, &ov);
                DWORD count;
                GetOverlappedResult(dir, &ov, &count, TRUE);
            }
            CloseHandle(dir);
            dir = INVALID_HANDLE_VALUE;
        }
        if (dirEvent)
            CloseHandle(dirEvent);
        dirEvent = nullptr;
        armed = false;
        if (parentChange != INVALID_HANDLE_VALUE)
            FindCloseChangeNotification(parentChange);
        parentChange = INVALID_HANDLE_VALUE;
    }
    void arm()
    {
        ResetEvent(dirEvent);
        ov = {};
        ov.hEvent = dirEvent;
        armed = ReadDirectoryChangesW(dir, buffer.data(), DWORD(sizeof(buffer)), TRUE,
                                      FILE_NOTIFY_CHANGE_FILE_NAME | FILE_NOTIFY_CHANGE_DIR_NAME |
                                          FILE_NOTIFY_CHANGE_LAST_WRITE,
                                      nullptr, &ov, nullptr) != FALSE;
    }
    // Watches qml-shells\ recursively, or its parent folder until qml-shells\ exists.
    void watch()
    {
        closeWatch();
        dir = CreateFileW(folder.c_str(), FILE_LIST_DIRECTORY, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                          nullptr, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OVERLAPPED, nullptr);
        if (dir != INVALID_HANDLE_VALUE)
        {
            dirEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
            if (dirEvent)
                arm();
            if (armed)
                return;
            closeWatch();
        }
        parentChange = FindFirstChangeNotificationW(dirname(folder).c_str(), FALSE, FILE_NOTIFY_CHANGE_DIR_NAME);
    }
    void schedule()
    {
        if (!timer)
            timer = CreateWaitableTimerW(nullptr, FALSE, nullptr);
        if (!timer)
            return;
        ULONGLONG next = 0;
        for (auto &[id, h] : hosts)
        {
            ULONGLONG due = 0;
            if (h.process && h.stopping)
                due = h.killAt;
            else if (!h.process && h.wanted && !h.parked && h.retryAt)
                due = h.retryAt;
            if (due && (!next || due < next))
                next = due;
        }
        if (!next)
        {
            CancelWaitableTimer(timer);
            return;
        }
        const ULONGLONG t = now();
        LARGE_INTEGER relative;
        relative.QuadPart = -LONGLONG((next > t ? next - t : 1) * 10000); // 100 ns units, negative = relative
        SetWaitableTimer(timer, &relative, 0, nullptr, nullptr, FALSE);
    }
    void requestStop(Host &h)
    {
        if (!h.process || h.stopping)
            return;
        h.stopping = true;
        h.killAt = now() + 3000;
        if (h.stop)
            SetEvent(h.stop);
    }
    void launch(const std::wstring &id, Host &h)
    {
        if (h.process || !h.wanted || h.parked || ending)
            return;
        if (h.retryAt && now() < h.retryAt)
            return;
        h.retryAt = 0;
        if (qmlshells::runningElsewhere(h.dir))
        {
            h.retryAt = now() + 5000; // Studio's preview has it; look again later
            return;
        }
        const std::wstring eventName = qmlshells::StopEventPrefix + id;
        if (!h.stop)
            h.stop = CreateEventW(nullptr, TRUE, FALSE, eventName.c_str());
        if (h.stop)
            ResetEvent(h.stop); // a stop left set by an earlier run (or a Studio preview) must not end this one
        PROCESS_INFORMATION child{};
        const auto exe = join(binDir(), L"QmlHost.exe");
        if (!h.stop || !launchExe(exe, L"--run " + quote(h.dir) + L" --parent " + std::to_wstring(GetCurrentProcessId()) +
                                           L" --stop-event " + quote(eventName),
                                  &child))
        {
            lastError = GetLastError();
            if (++h.failures <= 3)
                h.retryAt = now() + (1000ull << (h.failures - 1));
            else
                h.parked = true;
            lifecycle::log(L"qml: could not start " + exe + L" for " + id + L" (error " + std::to_wstring(lastError) + L")");
            return;
        }
        h.process = child.hProcess;
        h.started = now();
        h.stopping = false;
        lastError = 0;
        lifecycle::log(L"qml: started shell " + id);
    }
    void apply()
    {
        size_t running = 0;
        for (auto it = hosts.begin(); it != hosts.end();)
        {
            Host &h = it->second;
            if (!h.wanted || !active)
            {
                h.wanted = false;
                if (h.process)
                {
                    requestStop(h);
                    ++it;
                    continue;
                }
                if (h.stop)
                    CloseHandle(h.stop);
                it = hosts.erase(it);
                continue;
            }
            if (running >= qmlshells::MaxHosts)
            {
                if (!cappedLogged)
                    lifecycle::log(L"qml: more than 16 shells are enabled; the rest stay off");
                cappedLogged = true;
                ++it;
                continue;
            }
            launch(it->first, h);
            if (h.process)
                running++;
            ++it;
        }
        schedule();
    }
    void rescan()
    {
        std::set<std::wstring> seen;
        if (active)
            for (auto &m : qmlshells::scan(folder))
            {
                seen.insert(m.id);
                if (!m.readable)
                    continue; // keep it as it is until the manifest can be read
                auto it = hosts.find(m.id);
                if (m.wanted())
                {
                    Host &h = hosts[m.id];
                    h.dir = m.dir;
                    if (!h.wanted)
                    {
                        h.wanted = true;
                        h.parked = false;
                        h.failures = 0;
                        h.retryAt = 0;
                    }
                }
                else if (it != hosts.end())
                    it->second.wanted = false;
            }
        for (auto &[id, h] : hosts)
            if (!seen.count(id))
                h.wanted = false;
        apply();
    }
    void exited(const std::wstring &id, Host &h)
    {
        DWORD code = 1;
        GetExitCodeProcess(h.process, &code);
        CloseHandle(h.process);
        h.process = nullptr;
        const bool asked = h.stopping;
        h.stopping = false;
        h.killAt = 0;
        if (now() - h.started > 60000)
            h.failures = 0;
        if (asked || !h.wanted)
            lifecycle::log(L"qml: stopped shell " + id);
        else if (code == 75)
        {
            // 75 (ExitGpuSwitch): intentional GPU mode/unplug handoff; restart immediately without penalty.
            h.failures = 0;
            h.retryAt = 0;
            lifecycle::log(L"qml: shell " + id + L" requested GPU adapter handoff; restarting immediately");
        }
        else if (code == 0 || code == 2 || code == 3)
        {
            // 0: it quit or was stopped from outside; 2: bad arguments; 3: not acknowledged.
            h.parked = true;
            lastError = code;
            lifecycle::log(L"qml: shell " + id + L" exited with " + std::to_wstring(code) + L"; not restarting it");
        }
        else if (++h.failures <= 3)
        {
            h.retryAt = now() + (1000ull << (h.failures - 1));
            lastError = code;
            lifecycle::log(L"qml: shell " + id + L" ended with " + std::to_wstring(code) + L"; restart " +
                           std::to_wstring(h.failures) + L" of 3");
        }
        else
        {
            h.parked = true;
            lastError = code;
            lifecycle::log(L"qml: shell " + id + L" keeps failing (" + std::to_wstring(code) +
                           L"); it stays off until it is turned off and on again");
        }
    }

  public:
    DWORD lastError = 0;
    // The shell exited by itself, was refused or kept crashing: it stays off until turned off and on.
    bool parked(const std::wstring &id) const
    {
        auto it = hosts.find(id);
        return it != hosts.end() && it->second.parked;
    }
    size_t running() const
    {
        size_t n = 0;
        for (auto &[id, h] : hosts)
            n += h.process != nullptr;
        return n;
    }
    // Every handle the message loop waits on for QML shells; all of them go back to signaled().
    template <class Add> void addHandles(Add &&add) const
    {
        if (armed)
            add(dirEvent, 12);
        if (parentChange != INVALID_HANDLE_VALUE)
            add(parentChange, 12);
        add(timer, 12);
        for (auto &[id, h] : hosts)
            add(h.process, 12);
    }
    // Starts or stops the shells when the runtime's mode changes (harness, preview, shutdown).
    void sync()
    {
        const bool want = !harness && !preview && !ending;
        if (want == active)
            return;
        active = want;
        if (active)
        {
            folder = qmlshells::root();
            watch();
        }
        else
            closeWatch();
        rescan();
    }
    void signaled(HANDLE handle)
    {
        if (!handle)
            return;
        if (armed && handle == dirEvent)
        {
            bool relevant = false;
            DWORD bytes = 0;
            if (GetOverlappedResult(dir, &ov, &bytes, FALSE))
            {
                if (!bytes)
                    relevant = true; // the change list overflowed
                for (DWORD off = 0; off < bytes && !relevant;)
                {
                    auto p = (FILE_NOTIFY_INFORMATION *)((BYTE *)buffer.data() + off);
                    relevant = qmlshells::relevantChange(std::wstring(p->FileName, p->FileNameLength / sizeof(wchar_t)));
                    if (!p->NextEntryOffset)
                        break;
                    off += p->NextEntryOffset;
                }
                arm();
                if (!armed)
                    watch();
            }
            else if (GetLastError() == ERROR_IO_INCOMPLETE)
                return;
            else
            {
                relevant = true; // the folder went away or the watch broke: watch again
                watch();
            }
            if (relevant)
                rescan();
            return;
        }
        if (parentChange != INVALID_HANDLE_VALUE && handle == parentChange)
        {
            FindNextChangeNotification(parentChange);
            if (GetFileAttributesW(folder.c_str()) != INVALID_FILE_ATTRIBUTES)
            {
                watch();
                rescan();
            }
            return;
        }
        if (handle == timer)
        {
            const ULONGLONG t = now();
            for (auto &[id, h] : hosts)
                if (h.process && h.stopping && h.killAt && t >= h.killAt)
                {
                    TerminateProcess(h.process, 1); // the launcher's job ends the core with it
                    h.killAt = 0;
                }
            apply();
            return;
        }
        for (auto &[id, h] : hosts)
            if (h.process == handle)
            {
                exited(id, h);
                break;
            }
        apply();
    }
    // Runtime exit: set every stop event, give the hosts up to 3 s together, then end the rest.
    void close()
    {
        active = false;
        closeWatch();
        std::vector<HANDLE> waiting;
        for (auto &[id, h] : hosts)
            if (h.process)
            {
                if (h.stop)
                    SetEvent(h.stop);
                waiting.push_back(h.process);
            }
        const ULONGLONG deadline = now() + 3000;
        for (HANDLE p : waiting)
        {
            const ULONGLONG t = now();
            if (WaitForSingleObject(p, t < deadline ? DWORD(deadline - t) : 0) != WAIT_OBJECT_0)
                TerminateProcess(p, 1);
        }
        for (auto &[id, h] : hosts)
        {
            if (h.process)
                CloseHandle(h.process);
            if (h.stop)
                CloseHandle(h.stop);
        }
        hosts.clear();
        if (timer)
            CloseHandle(timer);
        timer = nullptr;
    }
};
QmlShellHosts qmlShellHosts;

// --self-test: manifest filtering on a private folder (no host is started). Codes 520-529.
inline int qmlShellsSelfTest()
{
    wchar_t temp[MAX_PATH];
    if (!GetTempPathW(MAX_PATH, temp))
        return 520;
    const std::wstring base = join(temp, L"ds-qml-shells-" + std::to_wstring(GetCurrentProcessId()) + L"-" +
                                             std::to_wstring(GetTickCount64()));
    auto shell = [&](const std::wstring &id, const char *manifest) {
        CreateDirectoryW(join(base, id).c_str(), nullptr);
        if (manifest)
            writeAtomic(join(join(base, id), L"shell.json"), manifest, false);
    };
    auto removeTree = [&]() {
        for (auto *id : {L"on", L"off", L"untrusted", L"broken", L"empty", L"Upper", L".trash", L"-dash"})
        {
            DeleteFileW(join(join(base, id), L"shell.json").c_str());
            DeleteFileW(join(join(base, id), L"status.json").c_str());
            RemoveDirectoryW(join(base, id).c_str());
        }
        RemoveDirectoryW(base.c_str());
    };
    if (!CreateDirectoryW(base.c_str(), nullptr))
        return 521;
    int failed = 0;
    shell(L"on", R"({"version":1,"id":"on","name":"On","enabled":true,"acknowledged":true,"extra":{"kept":1}})");
    shell(L"off", R"({"version":1,"id":"off","enabled":false,"acknowledged":true})");
    shell(L"untrusted", R"({"version":1,"id":"untrusted","enabled":true,"acknowledged":false})");
    shell(L"broken", R"({"version":1,"enabled":true,"acknowledged":tr)");
    shell(L"empty", nullptr);
    shell(L"Upper", R"({"enabled":true,"acknowledged":true})");
    shell(L".trash", R"({"enabled":true,"acknowledged":true})");
    shell(L"-dash", R"({"enabled":true,"acknowledged":true})");
    const auto list = qmlshells::scan(base);
    std::vector<std::wstring> ids, wanted;
    for (auto &m : list)
    {
        ids.push_back(m.id);
        if (m.wanted())
            wanted.push_back(m.id);
    }
    auto find = [&](const wchar_t *id) -> const qmlshells::Manifest * {
        for (auto &m : list)
            if (m.id == id)
                return &m;
        return nullptr;
    };
    // "Upper", ".trash" and "-dash" are no valid ids; "empty" has no manifest; "broken" is half written.
    if (ids != std::vector<std::wstring>{L"broken", L"empty", L"off", L"on", L"untrusted"})
        failed = 522;
    else if (wanted != std::vector<std::wstring>{L"on"})
        failed = 523;
    else if (find(L"broken")->readable || !find(L"empty")->readable || find(L"empty")->wanted())
        failed = 524; // a half-written manifest keeps the shell as it is; a missing one is no shell
    else if (find(L"on")->dir != join(base, L"on"))
        failed = 525;
    else if (!qmlshells::relevantChange(L"on\\shell.json") || !qmlshells::relevantChange(L"ON\\STATUS.JSON") ||
             !qmlshells::relevantChange(L"new-shell") || qmlshells::relevantChange(L"on\\logs\\qml.log") ||
             qmlshells::relevantChange(L"on\\config\\shell.json") || !qmlshells::relevantChange(L"*"))
        failed = 526;
    else
    {
        // A status.json naming this process, a dead pid or a stopped host is not another instance.
        writeAtomic(join(join(base, L"on"), L"status.json"),
                    "{\"version\":1,\"pid\":" + std::to_string(GetCurrentProcessId()) + ",\"state\":\"running\"}", false);
        bool self = qmlshells::runningElsewhere(join(base, L"on"));
        writeAtomic(join(join(base, L"on"), L"status.json"), R"({"version":1,"pid":4,"state":"stopped"})", false);
        bool stopped = qmlshells::runningElsewhere(join(base, L"on"));
        if (self || stopped || qmlshells::runningElsewhere(join(base, L"off")))
            failed = 527;
    }
    if (!failed && (!qmlshells::validId(L"caelestia") || !qmlshells::validId(L"end-4") || qmlshells::validId(L"-x") ||
                    qmlshells::validId(L"a_b") || qmlshells::validId(L"") || qmlshells::validId(std::wstring(65, L'a'))))
        failed = 528;
    removeTree();
    return failed;
}
