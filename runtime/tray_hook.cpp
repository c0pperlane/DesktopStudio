// DesktopStudioTray.dll: loaded into Explorer through a WH_GETMESSAGE hook on the taskbar's thread.
//
// Windows 11 keeps no readable live copy of notification icons (the registry snapshot is written once),
// so this watches the Shell_NotifyIcon traffic Explorer's Shell_TrayWnd receives as WM_COPYDATA.
// Explorer always handles the message first and unchanged; afterwards the icon's merged state (tooltip,
// icon, callback window and message) is sent to Desktop Studio's feed windows with a short timeout.
//
// The module pins itself: the subclass must stay valid even if Runtime.exe exits without unhooking.
// Several builds can be loaded at once (an update loads a new file); only the newest one forwards.
#include "tray_feed.h"
#include <commctrl.h>
#include <cstddef>
#include <cstring>

namespace {
HMODULE self = nullptr;
UINT replayMessage = 0;

struct Slot
{
    bool used;
    DWORD hwnd;
    UINT uid;
    GUID guid;
    bool hasGuid;
    UINT callback, version;
    HICON icon;
    DWORD state;
    WCHAR tip[128];
};
Slot slots[256];

// NOTIFYICONDATAW as Shell_NotifyIcon sends it to the taskbar: handles are 32-bit on every platform.
struct NotifyData32
{
    DWORD cbSize, hWnd;
    UINT uID, uFlags, uCallbackMessage;
    DWORD hIcon;
    WCHAR szTip[128];
    DWORD dwState, dwStateMask;
    WCHAR szInfo[256];
    UINT uVersion;
    WCHAR szInfoTitle[64];
    DWORD dwInfoFlags;
    GUID guidItem;
    DWORD hBalloonIcon;
};
struct TrayData
{
    DWORD signature, message;
    NotifyData32 nid;
};
constexpr DWORD fieldEnd(size_t offset, size_t size) { return DWORD(offset + size); }

bool active(HWND tray) { return GetPropW(tray, DS_TRAY_ACTIVE_PROP) == reinterpret_cast<HANDLE>(self); }

void send(HWND tray, const TrayFeedRecord &record)
{
    COPYDATASTRUCT data{TrayFeedMagic, sizeof(record), const_cast<TrayFeedRecord *>(&record)};
    HWND feed = nullptr;
    // A feed that does not answer quickly is skipped; Explorer's taskbar thread must never wait long.
    for (int guard = 0; guard < 8 && (feed = FindWindowExW(HWND_MESSAGE, feed, DS_TRAY_FEED_CLASS, nullptr)); ++guard)
    {
        DWORD_PTR result = 0;
        SendMessageTimeoutW(feed, WM_COPYDATA, reinterpret_cast<WPARAM>(tray), reinterpret_cast<LPARAM>(&data),
                            SMTO_ABORTIFHUNG | SMTO_ERRORONEXIT, 150, &result);
    }
}

TrayFeedRecord recordOf(const Slot &slot, DWORD op)
{
    TrayFeedRecord record{};
    record.op = op;
    record.hwnd = slot.hwnd;
    record.uid = slot.uid;
    record.guid = slot.guid;
    record.hasGuid = slot.hasGuid;
    record.callback = slot.callback;
    record.version = slot.version;
    record.icon = DWORD(reinterpret_cast<ULONG_PTR>(slot.icon));
    record.state = slot.state;
    memcpy(record.tip, slot.tip, sizeof(record.tip));
    record.tip[127] = 0;
    return record;
}

bool alive(DWORD hwnd) { return IsWindow(reinterpret_cast<HWND>(static_cast<LONG_PTR>(static_cast<LONG>(hwnd)))) != FALSE; }

void release(HWND tray, Slot &slot)
{
    send(tray, recordOf(slot, TrayFeedDelete));
    if (slot.icon) DestroyIcon(slot.icon);
    slot = Slot{};
}

// An app that exits or crashes never sends NIM_DELETE, and Explorer drops such icons on its own
// without any Shell_NotifyIcon traffic. Without this the slot lives on, and the app's next start
// (a new window) adds a second copy of the same icon.
void prune(HWND tray)
{
    for (auto &slot : slots)
        if (slot.used && !alive(slot.hwnd)) release(tray, slot);
}

Slot *find(const NotifyData32 &nid, bool hasGuid, bool create)
{
    Slot *empty = nullptr;
    for (auto &slot : slots)
    {
        if (!slot.used) { if (!empty) empty = &slot; continue; }
        if (hasGuid ? slot.hasGuid && IsEqualGUID(slot.guid, nid.guidItem) : !slot.hasGuid && slot.hwnd == nid.hWnd && slot.uid == nid.uID)
            return &slot;
    }
    if (!create || !empty) return nullptr;
    *empty = Slot{};
    empty->used = true;
    empty->hwnd = nid.hWnd;
    empty->uid = nid.uID;
    empty->hasGuid = hasGuid;
    if (hasGuid) empty->guid = nid.guidItem;
    return empty;
}

void note(HWND tray, const COPYDATASTRUCT &copy, bool accepted)
{
    if (copy.dwData != 1 || !copy.lpData || copy.cbData < fieldEnd(offsetof(TrayData, nid) + offsetof(NotifyData32, uCallbackMessage), sizeof(UINT)))
        return;
    TrayData data{};
    memcpy(&data, copy.lpData, copy.cbData < sizeof(data) ? copy.cbData : sizeof(data));
    if (data.signature != 0x34753423) return;
    auto &nid = data.nid;
    const DWORD available = copy.cbData - DWORD(offsetof(TrayData, nid));
    const DWORD size = nid.cbSize < available ? nid.cbSize : available;
    auto has = [&](size_t offset, size_t length) { return size >= offset + length; };
    const bool hasGuid = (nid.uFlags & NIF_GUID) && has(offsetof(NotifyData32, guidItem), sizeof(GUID));
    const DWORD op = data.message;
    if (op == NIM_DELETE)
    {
        if (Slot *slot = find(nid, hasGuid, false)) release(tray, *slot);
        return;
    }
    if (op != NIM_ADD && op != NIM_MODIFY && op != NIM_SETVERSION) return;
    if (op == NIM_ADD) prune(tray);
    Slot *slot = find(nid, hasGuid, accepted && op == NIM_ADD);
    // Explorer refused the change (an unknown icon), so it shows nothing for it either.
    if (!slot || (!accepted && op != NIM_ADD)) return;
    // A GUID icon is the same icon whatever window registers it: an app that restarts re-adds it
    // from a new window, which must now receive the callbacks.
    if (hasGuid && nid.hWnd) { slot->hwnd = nid.hWnd; slot->uid = nid.uID; }
    if (op == NIM_SETVERSION)
    {
        if (has(offsetof(NotifyData32, uVersion), sizeof(UINT))) slot->version = nid.uVersion;
    }
    else
    {
        if ((nid.uFlags & NIF_MESSAGE)) slot->callback = nid.uCallbackMessage;
        if ((nid.uFlags & NIF_ICON) && has(offsetof(NotifyData32, hIcon), sizeof(DWORD)))
        {
            // Our own copy: the app may destroy its icon as soon as Shell_NotifyIcon returns.
            HICON copyOfIcon = nid.hIcon ? CopyIcon(reinterpret_cast<HICON>(static_cast<LONG_PTR>(static_cast<LONG>(nid.hIcon)))) : nullptr;
            if (slot->icon) DestroyIcon(slot->icon);
            slot->icon = copyOfIcon;
        }
        if ((nid.uFlags & NIF_TIP) && has(offsetof(NotifyData32, szTip), sizeof(nid.szTip)))
        {
            memcpy(slot->tip, nid.szTip, sizeof(slot->tip));
            slot->tip[127] = 0;
        }
        if ((nid.uFlags & NIF_STATE) && has(offsetof(NotifyData32, dwStateMask), sizeof(DWORD)))
            slot->state = (slot->state & ~nid.dwStateMask) | (nid.dwState & nid.dwStateMask);
    }
    send(tray, recordOf(*slot, TrayFeedUpdate));
}

LRESULT CALLBACK trayProc(HWND window, UINT message, WPARAM wParam, LPARAM lParam, UINT_PTR id, DWORD_PTR)
{
    if (message == WM_NCDESTROY)
    {
        RemoveWindowSubclass(window, trayProc, id);
        return DefSubclassProc(window, message, wParam, lParam);
    }
    if (message == replayMessage && replayMessage)
    {
        if (!active(window)) return DefSubclassProc(window, message, wParam, lParam);
        prune(window);
        DWORD count = 0;
        for (auto &slot : slots)
            if (slot.used) { send(window, recordOf(slot, TrayFeedUpdate)); ++count; }
        TrayFeedRecord done{};
        done.op = TrayFeedReplayDone;
        done.uid = count;
        send(window, done);
        return 1;
    }
    if (message != WM_COPYDATA || !lParam) return DefSubclassProc(window, message, wParam, lParam);
    const COPYDATASTRUCT copy = *reinterpret_cast<const COPYDATASTRUCT *>(lParam);
    // Explorer first, exactly as it would have run without us.
    const LRESULT result = DefSubclassProc(window, message, wParam, lParam);
    if (active(window)) note(window, copy, result != 0);
    return result;
}

void attach()
{
    HWND tray = FindWindowW(L"Shell_TrayWnd", nullptr);
    if (!tray || GetWindowThreadProcessId(tray, nullptr) != GetCurrentThreadId()) return;
    HMODULE pinned = nullptr;
    if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_PIN,
                            reinterpret_cast<LPCWSTR>(&attach), &pinned))
        return;
    replayMessage = RegisterWindowMessageW(DS_TRAY_REPLAY_MESSAGE);
    if (SetWindowSubclass(tray, trayProc, 0x44535452, 0)) SetPropW(tray, DS_TRAY_ACTIVE_PROP, reinterpret_cast<HANDLE>(self));
}
} // namespace

extern "C" __declspec(dllexport) LRESULT CALLBACK DesktopStudioTrayHook(int code, WPARAM wParam, LPARAM lParam)
{
    static LONG attached = 0;
    if (!InterlockedExchange(&attached, 1)) attach();
    return CallNextHookEx(nullptr, code, wParam, lParam);
}

BOOL WINAPI DllMain(HINSTANCE instance, DWORD reason, void *)
{
    if (reason == DLL_PROCESS_ATTACH)
    {
        self = instance;
        DisableThreadLibraryCalls(instance);
    }
    return TRUE;
}
