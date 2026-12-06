#pragma once
#include <endpointvolume.h>

// While the Dynamic Island shows volume and brightness, Windows' own pop-ups are kept away.
//
// Volume: the hardware volume keys are taken in a low-level keyboard hook on its own thread and
// the default output is stepped directly, exactly as Windows would (IAudioEndpointVolume steps).
// Explorer never sees the key, so it never shows its flyout; the island reacts to the change.
//
// Brightness: laptop brightness keys are handled by firmware, not delivered as keys. Windows shows
// its flyout from a shell process right as the brightness setting changes, so a small shell window
// that appears within a moment of a brightness change is hidden. Every such decision is logged to
// osd.log next to the profile so the match can be checked on new Windows builds.
//
// Volume from anything but a plain hardware key (Lenovo Fn keys arrive injected by the vendor's
// hotkey service, volume knobs and headset buttons often bypass the keyboard hook) still makes
// Windows show its flyout, so the same "shell pop-up right after a change" rule also runs on every
// change of the default output's volume or mute, followed across default-device switches.
class OsdGuard
{
public:
    static constexpr UINT VolumeKey = WM_APP + 132; // wParam: VK_VOLUME_UP / DOWN / MUTE

private:
    // Volume changes come from the runtime's own endpoint watcher (shell.hpp, msgVolume).
    static inline ULONGLONG volumeAt = 0;
    static inline bool volumeOn = false;
public:

    struct Shown { HWND window; ULONGLONG at; };

private:
    static constexpr ULONG_PTR Marker = 0x44534B32; // "DSK2": keys this guard injects (none today).
    static inline HWND target = nullptr;
    static inline std::atomic<bool> volumeKeys{false};
    HANDLE thread = nullptr, ready = nullptr;
    DWORD threadId = 0;
    HWINEVENTHOOK showHook = nullptr, uncloakHook = nullptr;
    static inline std::vector<Shown> recent;
    static inline ULONGLONG brightnessAt = 0;
    static inline bool brightnessOn = false;
    static inline std::wstring logFile;

    static LRESULT CALLBACK filter(int code, WPARAM wp, LPARAM lp)
    {
        // While the UI thread is hung it cannot step the volume: let Windows handle the keys.
        if (code == HC_ACTION && volumeKeys && !(target && IsHungAppWindow(target)))
        {
            const auto *key = reinterpret_cast<const KBDLLHOOKSTRUCT *>(lp);
            const bool volume = key->vkCode == VK_VOLUME_UP || key->vkCode == VK_VOLUME_DOWN || key->vkCode == VK_VOLUME_MUTE;
            if (volume && key->dwExtraInfo != Marker && !(key->flags & LLKHF_INJECTED))
            {
                if (wp == WM_KEYDOWN || wp == WM_SYSKEYDOWN) PostMessageW(target, VolumeKey, key->vkCode, 0);
                return 1; // Swallow both press and release.
            }
        }
        return CallNextHookEx(nullptr, code, wp, lp);
    }
    static DWORD WINAPI run(void *signal)
    {
        MSG msg;
        PeekMessageW(&msg, nullptr, WM_USER, WM_USER, PM_NOREMOVE);
        HHOOK hook = SetWindowsHookExW(WH_KEYBOARD_LL, filter, GetModuleHandleW(nullptr), 0);
        SetEvent(static_cast<HANDLE>(signal));
        while (hook && GetMessageW(&msg, nullptr, 0, 0) > 0) {}
        if (hook) UnhookWindowsHookEx(hook);
        return hook ? 0 : 1;
    }

    static std::wstring processName(HWND window)
    {
        DWORD pid = 0;
        GetWindowThreadProcessId(window, &pid);
        std::wstring name;
        if (HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid))
        {
            wchar_t path[MAX_PATH];
            DWORD size = MAX_PATH;
            if (QueryFullProcessImageNameW(process, 0, path, &size)) name = path;
            CloseHandle(process);
        }
        auto slash = name.find_last_of(L"\\/");
        return slash == std::wstring::npos ? name : name.substr(slash + 1);
    }
    static void log(const std::wstring &line)
    {
        appendLogLine(logFile, line, 256 * 1024);
    }
    static std::wstring describe(HWND window)
    {
        wchar_t cls[128] = {}, title[128] = {};
        GetClassNameW(window, cls, 128);
        GetWindowTextW(window, title, 128);
        RECT r{}; GetWindowRect(window, &r);
        return processName(window) + L" class=" + cls + L" title=\"" + title + L"\" " +
               std::to_wstring(r.right - r.left) + L"x" + std::to_wstring(r.bottom - r.top) +
               L" at " + std::to_wstring(r.left) + L"," + std::to_wstring(r.top);
    }

public:
    // A brightness flyout is small, topmost, owned by a shell process and close to the bottom
    // or top edge of its display. Quick Settings and the notification center are much larger.
    static bool flyoutShape(const RECT &window, const RECT &monitor, UINT dpi, bool topmost)
    {
        const float scale = dpi / 96.f;
        const float w = (window.right - window.left) / scale, h = (window.bottom - window.top) / scale;
        if (!topmost || w < 40 || h < 20 || w > 420 || h > 180) return false;
        const float below = (monitor.bottom - window.bottom) / scale, above = (window.top - monitor.top) / scale;
        return below < 260 || above < 120;
    }
    static bool shellProcess(const std::wstring &name)
    {
        for (auto known : {L"explorer.exe", L"ShellHost.exe", L"ShellExperienceHost.exe"})
            if (!_wcsicmp(name.c_str(), known)) return true;
        return false;
    }

private:
    static bool recentChange(ULONGLONG now)
    {
        return (brightnessOn && brightnessAt && now - brightnessAt <= 900) || (volumeOn && volumeAt && now - volumeAt <= 900);
    }
    static bool tryHide(HWND window, ULONGLONG now)
    {
        if (!recentChange(now) || !IsWindow(window)) return false;
        HMONITOR monitor = MonitorFromWindow(window, MONITOR_DEFAULTTONEAREST);
        MONITORINFO info{sizeof(info)};
        if (!GetMonitorInfoW(monitor, &info)) return false;
        RECT r{};
        GetWindowRect(window, &r);
        UINT dpi = GetDpiForWindow(window);
        if (!dpi) dpi = 96;
        const bool topmost = (GetWindowLongPtrW(window, GWL_EXSTYLE) & WS_EX_TOPMOST) != 0;
        if (!flyoutShape(r, info.rcMonitor, dpi, topmost)) { log(L"kept   " + describe(window)); return false; }
        SetWindowPos(window, nullptr, 0, 0, 0, 0, SWP_HIDEWINDOW | SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE | SWP_ASYNCWINDOWPOS);
        // Explorer re-shows the flyout on every key repeat; one line per window per burst is enough.
        static HWND lastHidden = nullptr;
        static ULONGLONG lastHiddenAt = 0;
        if (window != lastHidden || now - lastHiddenAt > 2000) log(L"hidden " + describe(window));
        lastHidden = window; lastHiddenAt = now;
        return true;
    }
    static void CALLBACK windowShown(HWINEVENTHOOK, DWORD, HWND window, LONG object, LONG child, DWORD, DWORD)
    {
        if (object != OBJID_WINDOW || child != CHILDID_SELF || !window || GetAncestor(window, GA_ROOT) != window) return;
        if (!shellProcess(processName(window))) return;
        const ULONGLONG now = GetTickCount64();
        if (tryHide(window, now)) return;
        recent.erase(std::remove_if(recent.begin(), recent.end(), [&](const Shown &s) { return now - s.at > 900; }), recent.end());
        recent.push_back({window, now});
    }

public:
    ~OsdGuard() { stop(); }
    void enable(bool volume, bool brightness, HWND owner, const std::wstring &logPath)
    {
        target = owner;
        logFile = logPath;
        volumeKeys = volume && owner;
        brightnessOn = brightness && owner;
        if (volumeKeys && !(thread && WaitForSingleObject(thread, 0) == WAIT_TIMEOUT))
        {
            stopKeys();
            ready = CreateEventW(nullptr, TRUE, FALSE, nullptr);
            if (ready)
            {
                thread = CreateThread(nullptr, 0, run, ready, 0, &threadId);
                if (thread) WaitForSingleObject(ready, 2000);
                else { CloseHandle(ready); ready = nullptr; }
            }
        }
        else if (!volumeKeys) stopKeys();
        volumeOn = volume && owner;
        if ((brightnessOn || volumeOn) && !showHook)
        {
            showHook = SetWinEventHook(EVENT_OBJECT_SHOW, EVENT_OBJECT_SHOW, nullptr, windowShown, 0, 0, WINEVENT_OUTOFCONTEXT | WINEVENT_SKIPOWNPROCESS);
            uncloakHook = SetWinEventHook(EVENT_OBJECT_UNCLOAKED, EVENT_OBJECT_UNCLOAKED, nullptr, windowShown, 0, 0, WINEVENT_OUTOFCONTEXT | WINEVENT_SKIPOWNPROCESS);
        }
        else if (!brightnessOn && !volumeOn) stopEvents();
    }
    bool watchingVolume() const { return volumeOn; }
    // Windows' flyout can appear just before or just after the change notification arrives.
    void volumeChanged()
    {
        if (!volumeOn) return;
        const ULONGLONG now = GetTickCount64();
        volumeAt = now;
        for (auto &shown : recent) if (now - shown.at <= 900) tryHide(shown.window, now);
        recent.clear();
    }
    void stopVolume() { volumeOn = false; volumeAt = 0; }
    // Called when Windows reports a new brightness level (from hotkeys, the Action Center or apps).
    void brightnessChanged()
    {
        if (!brightnessOn) return;
        const ULONGLONG now = GetTickCount64();
        brightnessAt = now;
        // The flyout can appear just before the setting notification arrives.
        for (auto &shown : recent) if (now - shown.at <= 900) tryHide(shown.window, now);
        recent.clear();
    }
    // Steps the default output the same way Windows does for the hardware keys.
    static void stepVolume(UINT key)
    {
        IMMDeviceEnumerator *devices = nullptr;
        if (FAILED(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_INPROC_SERVER, __uuidof(IMMDeviceEnumerator), (void **)&devices))) return;
        IMMDevice *device = nullptr;
        IAudioEndpointVolume *endpoint = nullptr;
        if (SUCCEEDED(devices->GetDefaultAudioEndpoint(eRender, eMultimedia, &device)) &&
            SUCCEEDED(device->Activate(__uuidof(IAudioEndpointVolume), CLSCTX_ALL, nullptr, (void **)&endpoint)))
        {
            BOOL muted = FALSE;
            endpoint->GetMute(&muted);
            if (key == VK_VOLUME_MUTE) endpoint->SetMute(!muted, nullptr);
            else
            {
                if (muted && key == VK_VOLUME_UP) endpoint->SetMute(FALSE, nullptr);
                if (key == VK_VOLUME_UP) endpoint->VolumeStepUp(nullptr);
                else endpoint->VolumeStepDown(nullptr);
            }
        }
        if (endpoint) endpoint->Release();
        if (device) device->Release();
        devices->Release();
    }
    void stopKeys()
    {
        if (thread)
        {
            PostThreadMessageW(threadId, WM_QUIT, 0, 0);
            WaitForSingleObject(thread, 2000);
            CloseHandle(thread);
            thread = nullptr;
            threadId = 0;
        }
        if (ready) { CloseHandle(ready); ready = nullptr; }
    }
    void stopEvents()
    {
        if (showHook) { UnhookWinEvent(showHook); showHook = nullptr; }
        if (uncloakHook) { UnhookWinEvent(uncloakHook); uncloakHook = nullptr; }
        recent.clear();
    }
    void stop() { volumeKeys = false; brightnessOn = false; stopKeys(); stopVolume(); stopEvents(); }
};
