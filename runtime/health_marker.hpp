#pragma once
// The runtime health marker and the crash-loop rollback decision.
//
// A runtime that runs a desktop writes runtime-health.json beside its profile once it has been up for two
// minutes: {"version":..., "image":..., "healthy":true, "since":<unix time>}. When the recovery helper
// (NativeTaskbarLease::watch) stops relaunching a crash loop, an installed version that never got that far
// while Setup still keeps the previous installation is offered the way back: Setup.exe --rollback
// --after-crash asks the user, restores <install>.previous and skips the crashing build in update checks.
// Test modes (--self-test, --acceptance, --render-widgets, --preview) never write the real marker.
namespace health
{
constexpr UINT HealthyAfterMs = 2 * 60 * 1000;
constexpr const wchar_t *MarkerName = L"runtime-health.json";
constexpr const wchar_t *InstallMarker = L".desktop-studio-install"; // Setup.cs Marker

inline std::wstring markerFile(const std::wstring &folder) { return join(folder, MarkerName); }

inline bool writeHealthy(const std::wstring &folder, const std::string &version, const std::wstring &image)
{
    if (folder.empty())
        return false;
    Value doc;
    doc["version"] = version;
    doc["image"] = utf8(image);
    doc["healthy"] = true;
    doc["since"] = double(time(nullptr));
    return writeAtomic(markerFile(folder), json::dump(doc), false);
}

// Whether this exact build (version and image) has stayed up long enough once.
inline bool markedHealthy(const std::wstring &folder, const std::string &version, const std::wstring &image)
{
    std::string text;
    if (folder.empty() || !readBytes(markerFile(folder), text, 64 * 1024))
        return false;
    try
    {
        const Value doc = json::parse(text);
        return doc.get("healthy").flag(false) && doc.get("version").str() == version &&
               _wcsicmp(wide(doc.get("image").str()).c_str(), image.c_str()) == 0;
    }
    catch (...)
    {
        return false;
    }
}

// One timer per process: after HealthyAfterMs of uptime the marker is written once.
struct UptimeState
{
    std::wstring folder, image;
    UINT_PTR timer = 0;
    bool written = false;
};
inline UptimeState uptime;
inline void CALLBACK uptimeReached(HWND, UINT, UINT_PTR id, DWORD)
{
    KillTimer(nullptr, id);
    uptime.timer = 0;
    uptime.written = writeHealthy(uptime.folder, lifecycle::build.version, uptime.image);
    appendLogLine(join(uptime.folder, L"runtime.log"),
                  std::wstring(L"health: ") + (uptime.written ? L"marked version " : L"could not mark version ") +
                      wide(lifecycle::build.version) + L" healthy after two minutes");
}
// Hooked once from runtimeMain for a runtime that runs a desktop. The timer is a thread timer, so the
// main loop's DispatchMessage delivers it without touching controlProc.
inline bool watchUptime(const std::wstring &folder, UINT delay = HealthyAfterMs)
{
    if (harness || preview || folder.empty() || uptime.timer)
        return false;
    std::wstring image(32768, L'\0');
    image.resize(GetModuleFileNameW(nullptr, image.data(), DWORD(image.size())));
    uptime.folder = folder;
    uptime.image = image;
    uptime.written = false;
    uptime.timer = SetTimer(nullptr, 0, delay, uptimeReached);
    return uptime.timer != 0;
}

enum class Rollback
{
    Offer,        // installed copy, never healthy, previous version kept
    NotInstalled, // a development or portable copy: Setup's rollback is not about it
    WasHealthy,   // this build ran fine before; the crash is not the update's fault alone
    NoPrevious    // nothing to go back to
};
inline Rollback rollbackDecision(const std::wstring &image, const std::wstring &installed, bool previousKept, bool healthy)
{
    if (installed.empty() || !lifecycle::sameFolder(dirname(image), installed))
        return Rollback::NotInstalled;
    if (healthy)
        return Rollback::WasHealthy;
    return previousKept ? Rollback::Offer : Rollback::NoPrevious;
}
inline const wchar_t *describe(Rollback r)
{
    switch (r)
    {
    case Rollback::Offer:
        return L"this version never stayed up two minutes and the previous version is kept; offering to go back to it";
    case Rollback::NotInstalled:
        return L"no rollback: not the installed copy";
    case Rollback::WasHealthy:
        return L"no rollback: this version ran healthily before";
    default:
        return L"no rollback: no previous version is kept";
    }
}

// Called by the recovery helper when it stops relaunching a crash loop.
inline void afterCrashLoop(const std::wstring &folder, const std::wstring &image, const std::wstring &log)
{
    const auto installed = lifecycle::installedFolder();
    const bool kept = !installed.empty() &&
                      GetFileAttributesW(join(installed + L".previous", InstallMarker).c_str()) != INVALID_FILE_ATTRIBUTES;
    const auto decision = rollbackDecision(image, installed, kept, markedHealthy(folder, lifecycle::build.version, image));
    appendLogLine(log, std::wstring(L"recovery: version ") + wide(lifecycle::build.version) + L": " + describe(decision));
    if (decision != Rollback::Offer)
        return;
    const auto setup = join(installed, L"Setup.exe");
    const bool started = launchExe(setup, L"--rollback --after-crash");
    appendLogLine(log, std::wstring(L"recovery: ") + (started ? L"started " : L"could not start ") + setup + L" --rollback --after-crash");
}
} // namespace health
