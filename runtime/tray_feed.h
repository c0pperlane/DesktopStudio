#pragma once
// Shared between Runtime.exe and DesktopStudioTray.dll (tray_hook.cpp), which runs inside Explorer.
// Explorer's taskbar receives every Shell_NotifyIcon call as WM_COPYDATA; the hook passes each one on
// unchanged and forwards a copy of the icon's resulting state to Desktop Studio's feed windows.
#include <windows.h>

#define DS_TRAY_FEED_CLASS L"DesktopStudio.TrayFeed.1"
// Shell_TrayWnd property: the hook instance that forwards (the newest one loaded wins).
#define DS_TRAY_ACTIVE_PROP L"DesktopStudio.TrayHook.Active"
// Registered message posted to Shell_TrayWnd: send every known icon to the feed windows again.
#define DS_TRAY_REPLAY_MESSAGE L"DesktopStudio.TrayHook.Replay.1"
#define DS_TRAY_HOOK_EXPORT "DesktopStudioTrayHook"

enum : DWORD { TrayFeedMagic = 0x31465344, TrayFeedUpdate = 0, TrayFeedDelete = 1, TrayFeedReplayDone = 2 };

struct TrayFeedRecord
{
    DWORD op;
    DWORD hwnd;      // The app window that receives the icon's callback message (32 significant bits).
    UINT uid;
    GUID guid;
    DWORD hasGuid;
    UINT callback;   // uCallbackMessage; 0 when the app never set one.
    UINT version;    // NIM_SETVERSION value (0, 3 or 4).
    DWORD icon;      // HICON owned by Explorer's hook copy; valid while the record is being handled.
    DWORD state;     // NIS_HIDDEN and friends.
    WCHAR tip[128];
};
