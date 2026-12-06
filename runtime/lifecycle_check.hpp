#pragma once
// Self-tests for the runtime's lifecycle and recovery rules (Runtime.exe --self-test). They touch
// only a private folder under %TEMP% and never start, stop or signal another runtime.

// A private scratch folder for one check, removed afterwards.
struct LifecycleScratch
{
    std::wstring dir;
    LifecycleScratch()
    {
        wchar_t base[MAX_PATH];
        GetTempPathW(MAX_PATH, base);
        dir = join(base, L"DesktopStudio-lifecycle-" + std::to_wstring(GetCurrentProcessId()) + L"-" +
                             std::to_wstring(GetTickCount64()));
        CreateDirectoryW(dir.c_str(), nullptr);
    }
    ~LifecycleScratch() { removeTree(dir); }
    static void removeTree(const std::wstring &folder)
    {
        WIN32_FIND_DATAW found;
        HANDLE search = FindFirstFileW(join(folder, L"*").c_str(), &found);
        if (search != INVALID_HANDLE_VALUE)
        {
            do
            {
                std::wstring name = found.cFileName;
                if (name == L"." || name == L"..")
                    continue;
                auto path = join(folder, name);
                if (found.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)
                    removeTree(path);
                else
                    DeleteFileW(path.c_str());
            } while (FindNextFileW(search, &found));
            FindClose(search);
        }
        RemoveDirectoryW(folder.c_str());
    }
};
inline int countFiles(const std::wstring &pattern)
{
    int n = 0;
    WIN32_FIND_DATAW found;
    HANDLE search = FindFirstFileW(pattern.c_str(), &found);
    if (search == INVALID_HANDLE_VALUE)
        return 0;
    do
        ++n;
    while (FindNextFileW(search, &found));
    FindClose(search);
    return n;
}

// The crash writer: build identity in crash.log, a real minidump, and only the newest five kept.
// Returns 0 on success or the number of the failed step.
inline int lifecycleCrashRecordCheck(const std::wstring &folder)
{
    CreateDirectoryW(folder.c_str(), nullptr);
    const auto dumps = join(folder, L"crashes");
    CreateDirectoryW(dumps.c_str(), nullptr);
    for (int i = 0; i < 7; ++i) // Older dumps from earlier crashes; names sort by time.
        writeAtomic(join(dumps, L"crash-20000101-00000" + std::to_wstring(i) + L"-000-1.dmp"), "old", false);
    lifecycle::readBuildIdentity();
    lifecycle::prepareCrashRecords(folder, dumps);
    lifecycle::recordCrash(nullptr, "self-test", 0xC0000409);
    std::string log;
    if (!readBytes(join(folder, L"crash.log"), log))
        return 1;
    if (log.find("kind=self-test") == std::string::npos || log.find("code=c0000409") == std::string::npos ||
        log.find(std::string("version=") + lifecycle::build.version) == std::string::npos ||
        log.find("pid=") == std::string::npos || log.find("tid=") == std::string::npos)
        return 2;
    if (!lifecycle::writeDump)
        return 3;
    if (log.find("dump=crash-") == std::string::npos)
        return 4;
    if (countFiles(join(dumps, L"crash-*.dmp")) != lifecycle::KeptDumps)
        return 5;
    if (GetFileAttributesW(join(dumps, L"crash-20000101-000000-000-1.dmp").c_str()) != INVALID_FILE_ATTRIBUTES)
        return 6; // The oldest dumps must be the ones removed.
    if (strcmp(lifecycle::build.pdb, "none") == 0 || strchr(lifecycle::build.version, '"'))
        return 7; // build.ps1 links with --build-id so crash.log can name the exact binary.
    lifecycle::prepareCrashRecords(L"", L"");
    return 0;
}

inline int lifecycleChecks()
{
    // Device-name pinning: a widget pinned to a display name never collides onto another connected
    // display holding its previous index when that display is disconnected.
    {
        Display a{nullptr, {0, 0, 1920, 1080}, {0, 0, 1920, 1040}, 96, L"\\\\.\\DISPLAY5", true};
        Display b{nullptr, {1920, 0, 3840, 1080}, {1920, 0, 3840, 1080}, 96, L"\\\\.\\DISPLAY6", false};
        std::vector<Display> screens{a, b};
        linkDisplays(screens);
        Widget pinnedMissing;
        pinnedMissing.monitor = 1;
        pinnedMissing.monitorDevice = L"\\\\.\\DISPLAY2";
        if (onDisplay(pinnedMissing, 0, screens[0]) || onDisplay(pinnedMissing, 1, screens[1]))
            return 80;
        Widget indexOnly;
        indexOnly.monitor = 1;
        if (onDisplay(indexOnly, 0, screens[0]) || !onDisplay(indexOnly, 1, screens[1]))
            return 80;
        Widget named;
        named.monitor = 0;
        named.monitorDevice = L"\\\\.\\display6"; // A connected name wins over the number.
        if (onDisplay(named, 0, screens[0]) || !onDisplay(named, 1, screens[1]))
            return 80;
        Widget allMons;
        allMons.monitor = 0;
        allMons.allMonitors = true;
        if (!onDisplay(allMons, 0, screens[0]) || !onDisplay(allMons, 1, screens[1]))
            return 80;
    }
    // While a screen reader runs, Explorer's taskbar is never hidden.
    {
        auto p = profileFrom(R"({"version":1,"hideWindowsTaskbar":true,"widgets":[{"id":"t","type":"tasks","surface":"dock","monitor":0}]})");
        Display a{reinterpret_cast<HMONITOR>(1), {0, 0, 1920, 1080}, {0, 0, 1920, 1040}, 96, L"A", true};
        Display b{reinterpret_cast<HMONITOR>(2), {1920, 0, 3840, 1080}, {1920, 0, 3840, 1080}, 96, L"B", false};
        std::vector<Display> screens{a, b};
        linkDisplays(screens);
        if (NativeTaskbarLease::hiddenDisplays(p, screens, false).size() != 2 ||
            !NativeTaskbarLease::hiddenDisplays(p, screens, true).empty())
            return 79;
    }
    // A stale display index after a display was removed resolves to an existing display.
    {
        auto saved = monitors;
        monitors = {Display{nullptr, {0, 0, 10, 10}, {0, 0, 10, 10}, 144, L"only", true}};
        const bool clamped = displayAt(3).dpi == 144 && displayAt(0).dpi == 144;
        monitors.clear();
        const bool empty = displayAt(2).dpi == 96;
        monitors = std::move(saved);
        if (!clamped || !empty)
            return 81;
    }
    // One invalid UTF-8 byte becomes U+FFFD instead of blanking the whole string.
    if (wide(std::string("Caf\xe9 bar")) != L"Caf\uFFFD bar" || wide("ok") != L"ok")
        return 82;
    // Profile loading falls back to .lastgood, then .lastloaded, and says why.
    {
        LifecycleScratch scratch;
        const auto file = join(scratch.dir, L"layout.json");
        const std::string good = R"({"version":1,"widgets":[{"id":"c","type":"clock"}]})";
        lifecycle::LoadedProfile loaded;
        std::wstring problems;
        writeAtomic(file, "{\"version\":1,\"widgets\":[", false);
        writeAtomic(file + L".lastgood", good, false);
        if (!lifecycle::loadProfile(file, loaded, problems) || loaded.source != file + L".lastgood" ||
            problems.find(L"rejected") == std::wstring::npos || loaded.profile.widgets.size() != 1)
            return 83;
        // A profile over the old 1 MB limit loads; one over 4 MB falls through to the saved copy.
        Value doc = json::parse(good);
        doc["notes"] = std::string(1500 * 1024, 'x');
        writeAtomic(file, json::dump(doc), false);
        loaded = {};
        problems.clear();
        if (!lifecycle::loadProfile(file, loaded, problems) || loaded.source != file)
            return 84;
        lifecycle::rememberLoaded(file, loaded.bytes);
        writeAtomic(file, std::string(lifecycle::ProfileByteLimit + 16, ' '), false);
        DeleteFileW((file + L".lastgood").c_str());
        loaded = {};
        problems.clear();
        if (!lifecycle::loadProfile(file, loaded, problems) || loaded.source != file + L".lastloaded" ||
            problems.find(L"larger than 4 MB") == std::wstring::npos || problems.find(L"not found") == std::wstring::npos)
            return 85;
        DeleteFileW((file + L".lastloaded").c_str());
        loaded = {};
        problems.clear();
        if (lifecycle::loadProfile(file, loaded, problems))
            return 86;
    }
    // Which copy may replace a running one.
    {
        const std::wstring installed = L"C:\\Users\\U\\AppData\\Local\\Programs\\DesktopStudio";
        const std::wstring inst = installed + L"\\Runtime.exe", dev = L"D:\\src\\DesktopStudio\\bin\\Runtime.exe",
                           other = L"E:\\Portable\\DesktopStudio\\Runtime.exe";
        if (lifecycle::mayReplace(dev, inst, false, false, installed) || lifecycle::mayReplace(dev, inst, true, false, installed) ||
            !lifecycle::mayReplace(dev, inst, false, true, installed) || !lifecycle::mayReplace(inst, dev, false, false, installed) ||
            !lifecycle::mayReplace(installed + L"\\.\\Runtime.exe", dev, false, false, installed) ||
            lifecycle::mayReplace(other, dev, false, false, installed) || !lifecycle::mayReplace(other, dev, true, false, installed))
            return 87;
    }
    // The recovery helper relaunches with the running profile, and keeps its history beside it.
    {
        const std::wstring profile = L"C:\\Some Folder\\custom layout.json";
        if (NativeTaskbarLease::relaunchArguments(profile) != L"--profile \"C:\\Some Folder\\custom layout.json\"" ||
            !NativeTaskbarLease::relaunchArguments(L"").empty() ||
            NativeTaskbarLease::stateFolder(profile) != L"C:\\Some Folder")
            return 88;
        LifecycleScratch scratch;
        const auto restarts = join(scratch.dir, L"restarts.txt");
        if (!NativeTaskbarLease::allowRestart(restarts) || !NativeTaskbarLease::allowRestart(restarts) ||
            !NativeTaskbarLease::allowRestart(restarts) || NativeTaskbarLease::allowRestart(restarts))
            return 89;
    }
    // The profile watch survives its folder being deleted and recreated.
    {
        LifecycleScratch scratch;
        const auto folder = join(scratch.dir, L"profile");
        CreateDirectoryW(folder.c_str(), nullptr);
        DirectoryWatch watch;
        if (!watch.start(folder))
            return 90;
        // A save is several notices (temporary file, rename): collect them until the name shows up.
        auto sees = [&](const wchar_t *name) {
            const ULONGLONG until = GetTickCount64() + 3000;
            while (GetTickCount64() < until)
                if (WaitForSingleObject(watch.event, 100) == WAIT_OBJECT_0 && watch.changed(name))
                    return true;
            return false;
        };
        writeAtomic(join(folder, L"layout.json"), "{}", false);
        if (!sees(L"layout.json"))
            return 91;
        // Wait out any further notices from that write before removing the folder.
        while (WaitForSingleObject(watch.event, 200) == WAIT_OBJECT_0)
            watch.changes();
        DeleteFileW(join(folder, L"layout.json").c_str());
        while (WaitForSingleObject(watch.event, 200) == WAIT_OBJECT_0)
            watch.changes();
        RemoveDirectoryW(folder.c_str());
        if (WaitForSingleObject(watch.event, 3000) == WAIT_OBJECT_0)
            watch.changes(); // Fails to re-arm: the folder is gone.
        CreateDirectoryW(folder.c_str(), nullptr);
        if (!watch.armed && !watch.restart())
            return 92;
        writeAtomic(join(folder, L"layout.json"), "{}", false);
        if (!sees(L"layout.json"))
            return 93;
        watch.close();
    }
    // Logs move to <file>.1 instead of being deleted, and every line carries the date.
    {
        LifecycleScratch scratch;
        const auto file = join(scratch.dir, L"runtime.log");
        for (int i = 0; i < 40; ++i)
            appendLogLine(file, L"line " + std::to_wstring(i) + L" " + std::wstring(60, L'.'), 1024);
        std::string text, older;
        SYSTEMTIME now;
        GetLocalTime(&now);
        char date[16];
        snprintf(date, sizeof(date), "%04u-%02u-", now.wYear, now.wMonth);
        if (!readBytes(file, text) || !readBytes(file + L".1", older) || text.find(date) == std::string::npos ||
            text.find("line 39") == std::string::npos || text.size() > 2048)
            return 94;
    }
    // Crash records.
    {
        LifecycleScratch scratch;
        if (int step = lifecycleCrashRecordCheck(scratch.dir))
            return 94 + step; // 95..101
    }
    // Health marker (health_marker.hpp): written after the uptime delay, for this exact build only.
    {
        LifecycleScratch scratch;
        const std::wstring image = L"C:\\Users\\U\\AppData\\Local\\Programs\\DesktopStudio\\Runtime.exe";
        if (health::markedHealthy(scratch.dir, "1.2.3.4", image) || !health::writeHealthy(scratch.dir, "1.2.3.4", image) ||
            !health::markedHealthy(scratch.dir, "1.2.3.4", image) || health::markedHealthy(scratch.dir, "1.2.3.5", image) ||
            health::markedHealthy(scratch.dir, "1.2.3.4", L"D:\\src\\DesktopStudio\\bin\\Runtime.exe"))
            return 102;
        writeAtomic(health::markerFile(scratch.dir), "{\"version\":", false);
        if (health::markedHealthy(scratch.dir, "1.2.3.4", image))
            return 102; // A torn marker is not healthy.
        // The uptime timer is delivered by the message loop and writes this build's marker once.
        DeleteFileW(health::markerFile(scratch.dir).c_str());
        std::wstring self(32768, L'\0');
        self.resize(GetModuleFileNameW(nullptr, self.data(), DWORD(self.size())));
        if (!health::watchUptime(scratch.dir, 30) || health::watchUptime(scratch.dir, 30))
            return 103;
        const ULONGLONG until = GetTickCount64() + 3000;
        MSG msg;
        while (!health::uptime.written && GetTickCount64() < until)
        {
            MsgWaitForMultipleObjects(0, nullptr, FALSE, 50, QS_ALLINPUT);
            while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE))
                DispatchMessageW(&msg);
        }
        if (!health::uptime.written || health::uptime.timer || !health::markedHealthy(scratch.dir, lifecycle::build.version, self))
            return 103;
        health::uptime = {};
    }
    // The crash-loop rollback decision: only the installed copy, only a build never marked healthy,
    // and only when Setup keeps a previous installation.
    {
        using health::Rollback;
        const std::wstring installed = L"C:\\Users\\U\\AppData\\Local\\Programs\\DesktopStudio";
        const std::wstring inst = installed + L"\\Runtime.exe", dev = L"D:\\src\\DesktopStudio\\bin\\Runtime.exe";
        if (health::rollbackDecision(inst, installed, true, false) != Rollback::Offer ||
            health::rollbackDecision(installed + L"\\.\\Runtime.exe", installed + L"\\", true, false) != Rollback::Offer ||
            health::rollbackDecision(inst, installed, true, true) != Rollback::WasHealthy ||
            health::rollbackDecision(inst, installed, false, false) != Rollback::NoPrevious ||
            health::rollbackDecision(dev, installed, true, false) != Rollback::NotInstalled ||
            health::rollbackDecision(inst, L"", true, false) != Rollback::NotInstalled)
            return 104;
    }
    return 0;
}
