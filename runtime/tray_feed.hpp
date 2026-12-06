#pragma once
// Live notification icons. DesktopStudioTray.dll (tray_hook.cpp) runs inside Explorer and forwards
// every icon's current state; this side keeps the latest copy per icon and can press an icon the way
// Explorer does, by posting the app's own callback message to its window.
//
// Without the hook (Explorer refused it, or it has not loaded yet) the tray falls back to Windows'
// registry snapshots and UI Automation, as before.
#include "tray_feed.h"
#include <mutex>
#include <atomic>

struct TrayLive
{
    std::wstring path, tip;
    DWORD hwnd = 0, state = 0;
    UINT uid = 0, callback = 0, version = 0;
    GUID guid{};
    bool hasGuid = false;
    HICON icon = nullptr; // Our own copy.
    uint64_t serial = 0;  // Changes with every new icon image.
    int renderedSize = 0;
    uint64_t renderedSerial = 0;
    TaskPixels pixels;
};

inline HWND trayHandle(DWORD value) { return reinterpret_cast<HWND>(static_cast<LONG_PTR>(static_cast<LONG>(value))); }

inline std::wstring trayWindowImage(DWORD hwnd)
{
    DWORD pid = 0;
    if (!GetWindowThreadProcessId(trayHandle(hwnd), &pid) || !pid) return {};
    HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!process) return {};
    wchar_t image[MAX_PATH * 2];
    DWORD size = DWORD(std::size(image));
    std::wstring path = QueryFullProcessImageNameW(process, 0, image, &size) ? std::wstring(image, size) : std::wstring();
    CloseHandle(process);
    return path;
}

// Presses an icon as Explorer would: the button messages, then the version-4/3 notification.
// Returns false when the app's window is gone or refuses the message (an elevated app).
inline bool trayDeliverClick(DWORD hwnd, UINT uid, UINT callback, UINT version, bool context, POINT at)
{
    HWND window = trayHandle(hwnd);
    if (!callback || !IsWindow(window)) return false;
    DWORD pid = 0;
    GetWindowThreadProcessId(window, &pid);
    // The app opens its menu or window with SetForegroundWindow; pass on our click's permission.
    AllowSetForegroundWindow(pid ? pid : ASFW_ANY);
    auto post = [&](UINT event) {
        return version >= 4 ? PostMessageW(window, callback, MAKEWPARAM(at.x, at.y), MAKELPARAM(event, uid))
                            : PostMessageW(window, callback, uid, event);
    };
    if (!post(WM_MOUSEMOVE)) return false;
    if (context)
    {
        bool sent = post(WM_RBUTTONDOWN) && post(WM_RBUTTONUP);
        if (sent && version >= 4) sent = post(WM_CONTEXTMENU);
        return sent;
    }
    bool sent = post(WM_LBUTTONDOWN) && post(WM_LBUTTONUP);
    if (sent && version >= 3) sent = post(NIN_SELECT);
    return sent;
}

class TrayFeed
{
    HANDLE thread = nullptr;
    DWORD threadId = 0;
    HANDLE ready = nullptr;
    HWND notify = nullptr;
    UINT notifyMessage = 0;
    std::atomic<bool> pending{false};
    uint64_t serials = 0;

    static LRESULT CALLBACK proc(HWND w, UINT m, WPARAM wp, LPARAM lp)
    {
        auto *self = reinterpret_cast<TrayFeed *>(GetWindowLongPtrW(w, GWLP_USERDATA));
        if (m == WM_COPYDATA && self)
        {
            auto *copy = reinterpret_cast<const COPYDATASTRUCT *>(lp);
            if (copy && copy->dwData == TrayFeedMagic && copy->cbData == sizeof(TrayFeedRecord) && copy->lpData)
            {
                self->receive(*static_cast<const TrayFeedRecord *>(copy->lpData));
                return 1;
            }
            return 0;
        }
        return DefWindowProcW(w, m, wp, lp);
    }
    static DWORD WINAPI run(void *raw)
    {
        auto *self = static_cast<TrayFeed *>(raw);
        WNDCLASSW wc{};
        wc.lpfnWndProc = proc;
        wc.hInstance = GetModuleHandleW(nullptr);
        wc.lpszClassName = DS_TRAY_FEED_CLASS;
        RegisterClassW(&wc);
        HWND w = CreateWindowExW(0, DS_TRAY_FEED_CLASS, L"", 0, 0, 0, 0, 0, HWND_MESSAGE, nullptr, wc.hInstance, nullptr);
        if (w)
        {
            SetWindowLongPtrW(w, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
            // Explorer runs at the same integrity level; let its copies through any message filter.
            ChangeWindowMessageFilterEx(w, WM_COPYDATA, MSGFLT_ALLOW, nullptr);
        }
        self->window = w;
        SetEvent(self->ready);
        MSG msg;
        while (w && GetMessageW(&msg, nullptr, 0, 0) > 0) DispatchMessageW(&msg);
        if (w) DestroyWindow(w);
        return 0;
    }
    void receive(const TrayFeedRecord &record)
    {
        {
            std::lock_guard<std::mutex> hold(lock);
            if (record.op == TrayFeedReplayDone) { replays++; }
            else
            {
                auto same = [&](const TrayLive &item) {
                    return record.hasGuid ? item.hasGuid && IsEqualGUID(item.guid, record.guid)
                                          : !item.hasGuid && item.hwnd == record.hwnd && item.uid == record.uid;
                };
                auto at = std::find_if(items.begin(), items.end(), same);
                if (record.op == TrayFeedDelete)
                {
                    if (at != items.end()) { if (at->icon) DestroyIcon(at->icon); items.erase(at); }
                }
                else
                {
                    if (at == items.end()) { items.emplace_back(); at = items.end() - 1; }
                    auto &item = *at;
                    if (item.path.empty() || item.hwnd != record.hwnd) item.path = trayWindowImage(record.hwnd);
                    item.hwnd = record.hwnd;
                    item.uid = record.uid;
                    item.guid = record.guid;
                    item.hasGuid = record.hasGuid != 0;
                    item.callback = record.callback;
                    item.version = record.version;
                    item.state = record.state;
                    WCHAR tip[128];
                    memcpy(tip, record.tip, sizeof(tip));
                    tip[127] = 0;
                    item.tip = tip;
                    // The hook's copy lives only until the app changes the icon again: keep our own.
                    HICON next = record.icon ? CopyIcon(reinterpret_cast<HICON>(static_cast<LONG_PTR>(static_cast<LONG>(record.icon)))) : nullptr;
                    if (item.icon) DestroyIcon(item.icon);
                    item.icon = next;
                    item.serial = ++serials;
                }
            }
            received++;
        }
        if (notify && !pending.exchange(true)) PostMessageW(notify, notifyMessage, 0, 0);
    }

  public:
    HWND window = nullptr;
    std::mutex lock;
    std::vector<TrayLive> items;
    uint64_t received = 0, replays = 0;

    ~TrayFeed() { stop(); }
    bool start(HWND notifyWindow = nullptr, UINT message = 0)
    {
        if (thread) return window != nullptr;
        notify = notifyWindow;
        notifyMessage = message;
        ready = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        thread = CreateThread(nullptr, 0, run, this, 0, &threadId);
        if (thread) WaitForSingleObject(ready, 3000);
        return window != nullptr;
    }
    void stop()
    {
        if (thread)
        {
            PostThreadMessageW(threadId, WM_QUIT, 0, 0);
            WaitForSingleObject(thread, 2000);
            CloseHandle(thread);
            thread = nullptr;
        }
        if (ready) { CloseHandle(ready); ready = nullptr; }
        window = nullptr;
        std::lock_guard<std::mutex> hold(lock);
        for (auto &item : items)
            if (item.icon) DestroyIcon(item.icon);
        items.clear();
    }
    // The UI thread acknowledges a change notification before reading.
    void acknowledge() { pending = false; }

    // The first visible live icon of an executable, rendered at `size`.
    bool lookup(const std::wstring &path, int size, TrayIcon &out)
    {
        std::lock_guard<std::mutex> hold(lock);
        TrayLive *best = nullptr;
        for (auto &item : items)
        {
            if ((item.state & NIS_HIDDEN) || !item.icon || _wcsicmp(item.path.c_str(), path.c_str())) continue;
            best = &item;
            break;
        }
        if (!best) return false;
        if (best->renderedSerial != best->serial || best->renderedSize != size)
        {
            best->pixels.reset();
            IWICImagingFactory *factory = nullptr;
            IWICBitmap *image = nullptr;
            if (SUCCEEDED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&factory))) &&
                SUCCEEDED(factory->CreateBitmapFromHICON(best->icon, &image)))
                best->pixels = taskIconPixels(factory, image, size);
            release(image);
            release(factory);
            best->renderedSerial = best->serial;
            best->renderedSize = size;
        }
        if (!best->pixels) return false;
        out.pixels = best->pixels;
        // Some apps (Electron) re-add their icon without a tooltip until their status next changes.
        if (!best->tip.empty()) out.tip = best->tip;
        out.liveWindow = best->hwnd;
        out.liveId = best->uid;
        out.liveCallback = best->callback;
        out.liveVersion = best->version;
        return true;
    }
    // Asks the hook in Explorer to send every icon it knows; `replays` counts the answers.
    static bool requestReplay()
    {
        HWND tray = FindWindowW(L"Shell_TrayWnd", nullptr);
        static const UINT message = RegisterWindowMessageW(DS_TRAY_REPLAY_MESSAGE);
        return tray && GetPropW(tray, DS_TRAY_ACTIVE_PROP) && PostMessageW(tray, message, 0, 0);
    }
    bool waitForReplay(uint64_t before, DWORD ms)
    {
        const ULONGLONG until = GetTickCount64() + ms;
        while (GetTickCount64() < until)
        {
            { std::lock_guard<std::mutex> hold(lock); if (replays > before) return true; }
            Sleep(20);
        }
        return false;
    }

    // Loads the hook into Explorer from a content-named copy of `dll` in `folder` (a loaded copy stays
    // locked until Explorer restarts, so updates never collide with it). Returns 1 when a new hook
    // instance took over (it knows nothing yet: apps must announce their icons again), 0 when the
    // same hook was already active, -1 on failure.
    static int inject(const std::wstring &dll, const std::wstring &folder, std::wstring &why)
    {
        HWND tray = FindWindowW(L"Shell_TrayWnd", nullptr);
        DWORD explorer = 0, taskbarThread = tray ? GetWindowThreadProcessId(tray, &explorer) : 0;
        if (!taskbarThread) { why = L"no taskbar window"; return -1; }
        std::string bytes;
        if (!readBytes(dll, bytes, 8u << 20) || bytes.empty()) { why = L"cannot read " + dll; return -1; }
        uint64_t hash = 1469598103934665603ull;
        for (unsigned char c : bytes) hash = (hash ^ c) * 1099511628211ull;
        wchar_t name[64];
        swprintf(name, 64, L"DesktopStudioTray-%016llx.dll", static_cast<unsigned long long>(hash));
        CreateDirectoryW(folder.c_str(), nullptr);
        const std::wstring copy = folder + L"\\" + name;
        std::string existing;
        if (!readBytes(copy, existing, 8u << 20) || existing != bytes)
            if (!CopyFileW(dll.c_str(), copy.c_str(), FALSE)) { why = L"cannot copy the hook to " + copy; return -1; }
        HMODULE module = LoadLibraryExW(copy.c_str(), nullptr, 0);
        if (!module) { why = L"cannot load " + copy; return -1; }
        auto hook = reinterpret_cast<HOOKPROC>(GetProcAddress(module, DS_TRAY_HOOK_EXPORT));
        HANDLE before = GetPropW(tray, DS_TRAY_ACTIVE_PROP);
        int result = -1;
        if (before == reinterpret_cast<HANDLE>(module)) result = 0;
        else if (!hook) why = L"the hook has no entry point";
        else if (HHOOK installed = SetWindowsHookExW(WH_GETMESSAGE, hook, module, taskbarThread))
        {
            // The hook procedure runs on Explorer's taskbar thread once it reads a message.
            for (int wait = 0; wait < 100 && GetPropW(tray, DS_TRAY_ACTIVE_PROP) == before; ++wait)
            {
                PostMessageW(tray, WM_NULL, 0, 0);
                Sleep(20);
            }
            // The module pins itself in Explorer, so the hook is not needed any more.
            UnhookWindowsHookEx(installed);
            HANDLE after = GetPropW(tray, DS_TRAY_ACTIVE_PROP);
            if (after && after != before) result = 1;
            else if (after) result = 0;
            else why = L"Explorer did not load the hook";
        }
        else why = L"SetWindowsHookEx failed (" + std::to_wstring(GetLastError()) + L")";
        FreeLibrary(module);
        // Older copies Explorer no longer holds can go; loaded ones refuse deletion.
        WIN32_FIND_DATAW found;
        HANDLE search = FindFirstFileW((folder + L"\\DesktopStudioTray-*.dll").c_str(), &found);
        if (search != INVALID_HANDLE_VALUE)
        {
            do
                if (_wcsicmp(found.cFileName, name)) DeleteFileW((folder + L"\\" + found.cFileName).c_str());
            while (FindNextFileW(search, &found));
            FindClose(search);
        }
        return result;
    }
    // Apps add their icons again when told the taskbar was (re)created, as after an Explorer restart.
    // Our own windows are skipped: they would treat it as an Explorer restart.
    static int announceTaskbar()
    {
        static const UINT created = RegisterWindowMessageW(L"TaskbarCreated");
        struct Count { int posted = 0; DWORD self = GetCurrentProcessId(), shell = 0; } count;
        GetWindowThreadProcessId(FindWindowW(L"Shell_TrayWnd", nullptr), &count.shell);
        EnumWindows([](HWND w, LPARAM raw) -> BOOL {
            auto &c = *reinterpret_cast<Count *>(raw);
            DWORD pid = 0;
            GetWindowThreadProcessId(w, &pid);
            if (pid && pid != c.self && pid != c.shell && !TrayIconSource::sameFolderAsThisProgram(trayWindowImage(DWORD(reinterpret_cast<ULONG_PTR>(w)))))
                if (PostMessageW(w, created, 0, 0)) c.posted++;
            return TRUE;
        }, reinterpret_cast<LPARAM>(&count));
        return count.posted;
    }
};
