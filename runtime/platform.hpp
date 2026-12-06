#pragma once
#ifndef UNICODE
#define UNICODE
#endif
#ifndef _UNICODE
#define _UNICODE
#endif
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#define _WIN32_WINNT 0x0A00
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <shellapi.h>
#include <shlobj.h>
#include <dwmapi.h>
#include <wtsapi32.h>
#include <d2d1.h>
#include <dwrite.h>
#include <dxgi.h>
#include <pdh.h>
#include <pdhmsg.h>
#include <iphlpapi.h>
#include <mmdeviceapi.h>
#include <endpointvolume.h>
#include <algorithm>
#include <array>
#include <memory>
#include <set>
#include <cwctype>
#include <vector>
#include "json.hpp"

template <class T> void release(T *&p)
{
    if (p)
        p->Release();
    p = nullptr;
}
inline std::wstring wide(const std::string &s)
{
    if (s.empty())
        return {};
    // Lenient like Studio's decoder: an invalid byte becomes U+FFFD instead of blanking the string.
    int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), int(s.size()), nullptr, 0);
    if (n <= 0)
        return {};
    std::wstring w(n, 0);
    MultiByteToWideChar(CP_UTF8, 0, s.data(), int(s.size()), w.data(), n);
    return w;
}
inline std::string utf8(const std::wstring &s)
{
    if (s.empty())
        return {};
    int n = WideCharToMultiByte(CP_UTF8, 0, s.data(), int(s.size()), nullptr, 0, nullptr, nullptr);
    std::string b(n, 0);
    WideCharToMultiByte(CP_UTF8, 0, s.data(), int(s.size()), b.data(), n, nullptr, nullptr);
    return b;
}
inline std::wstring join(const std::wstring &a, const std::wstring &b)
{
    return a + (a.empty() || a.back() == L'\\' ? L"" : L"\\") + b;
}
inline std::wstring dirname(const std::wstring &a)
{
    auto p = a.find_last_of(L"\\/");
    return p == std::wstring::npos ? L"." : a.substr(0, p);
}
inline std::wstring filebase(const std::wstring &a)
{
    auto p = a.find_last_of(L"\\/");
    return p == std::wstring::npos ? a : a.substr(p + 1);
}
inline std::wstring binDir()
{
    std::wstring s(32768, 0);
    s.resize(GetModuleFileNameW(nullptr, s.data(), DWORD(s.size())));
    return dirname(s);
}
inline std::wstring localDir()
{
    wchar_t p[MAX_PATH];
    if (FAILED(SHGetFolderPathW(nullptr, CSIDL_LOCAL_APPDATA, nullptr, 0, p)))
        return L".";
    return join(p, L"DesktopStudio");
}
inline bool readBytes(const std::wstring &path, std::string &out, size_t limit = 1024 * 1024, DWORD *ioError = nullptr)
{
    if (ioError) *ioError = ERROR_SUCCESS;
    HANDLE f = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                           nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (f == INVALID_HANDLE_VALUE)
    {
        if (ioError) *ioError = GetLastError();
        return false;
    }
    LARGE_INTEGER size;
    bool ok = GetFileSizeEx(f, &size) && size.QuadPart >= 0 && (uint64_t)size.QuadPart <= limit;
    if (ok)
    {
        out.resize(size_t(size.QuadPart));
        DWORD n = 0;
        ok = ReadFile(f, out.data(), DWORD(out.size()), &n, nullptr) != FALSE;
        if (!ok && ioError) *ioError = GetLastError();
        ok = ok && n == out.size();
    }
    CloseHandle(f);
    return ok;
}
// durable: flush to disk before the rename (profiles and settings). Frequent hand-off files between
// the runtime and its helpers pass false, since they are rewritten moments later anyway.
inline bool writeAtomic(const std::wstring &path, const std::string &data, bool durable = true)
{
    std::wstring tmp = path + L"." + std::to_wstring(GetCurrentProcessId()) + L".tmp";
    HANDLE f =
        CreateFileW(tmp.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (f == INVALID_HANDLE_VALUE)
        return false;
    DWORD n = 0;
    bool ok = WriteFile(f, data.data(), DWORD(data.size()), &n, nullptr) && n == data.size();
    // Put the bytes on disk before the rename, so a power loss cannot leave an empty file behind.
    if (ok && durable)
        ok = FlushFileBuffers(f) != FALSE;
    CloseHandle(f);
    if (ok)
        ok = MoveFileExW(tmp.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH) !=
             FALSE;
    if (!ok)
        DeleteFileW(tmp.c_str());
    return ok;
}
// Append one dated line to a diagnostic log. Past `limit` bytes the log moves to <file>.1 (replacing
// the older history there), so the latest history is kept instead of deleted.
inline void appendLogLine(const std::wstring &file, const std::wstring &line, LONGLONG limit = 256 * 1024)
{
    if (file.empty())
        return;
    WIN32_FILE_ATTRIBUTE_DATA info{};
    if (GetFileAttributesExW(file.c_str(), GetFileExInfoStandard, &info) &&
        ((LONGLONG(info.nFileSizeHigh) << 32) | info.nFileSizeLow) > limit)
        MoveFileExW(file.c_str(), (file + L".1").c_str(), MOVEFILE_REPLACE_EXISTING);
    HANDLE out = CreateFileW(file.c_str(), FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                             nullptr, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (out == INVALID_HANDLE_VALUE)
        return;
    SYSTEMTIME now;
    GetLocalTime(&now);
    wchar_t stamp[48];
    swprintf(stamp, 48, L"%04u-%02u-%02u %02u:%02u:%02u.%03u ", now.wYear, now.wMonth, now.wDay, now.wHour,
             now.wMinute, now.wSecond, now.wMilliseconds);
    std::wstring text = stamp + line + L"\r\n";
    int n = WideCharToMultiByte(CP_UTF8, 0, text.data(), int(text.size()), nullptr, 0, nullptr, nullptr);
    std::string bytes(size_t(std::max(n, 0)), '\0');
    if (n > 0)
        WideCharToMultiByte(CP_UTF8, 0, text.data(), int(text.size()), bytes.data(), n, nullptr, nullptr);
    DWORD written = 0;
    WriteFile(out, bytes.data(), DWORD(bytes.size()), &written, nullptr);
    CloseHandle(out);
}
// Tell Explorer and every app that the work areas changed, so app bars (Windows' taskbar among
// them) recompute their reservations. wait=false never blocks the calling thread.
inline void announceWorkArea(bool wait)
{
    if (wait)
        SendMessageTimeoutW(HWND_BROADCAST, WM_SETTINGCHANGE, SPI_SETWORKAREA, 0, SMTO_ABORTIFHUNG | SMTO_NORMAL,
                            1000, nullptr);
    else
        SendNotifyMessageW(HWND_BROADCAST, WM_SETTINGCHANGE, SPI_SETWORKAREA, 0);
}
inline std::wstring wintext(HWND w)
{
    wchar_t s[1024] = {};
    GetWindowTextW(w, s, 1024);
    return s;
}
inline std::wstring classname(HWND w)
{
    wchar_t s[128] = {};
    GetClassNameW(w, s, 128);
    return s;
}
inline bool shellWindow(HWND w)
{
    auto c = classname(w);
    return c == L"Progman" || c == L"WorkerW" || c == L"Shell_TrayWnd" || c == L"Shell_SecondaryTrayWnd" ||
           c == L"SHELLDLL_DefView";
}
inline RECT bounds(HWND w)
{
    RECT r{};
    if (FAILED(DwmGetWindowAttribute(w, DWMWA_EXTENDED_FRAME_BOUNDS, &r, sizeof(r))))
        GetWindowRect(w, &r);
    return r;
}
inline bool cloaked(HWND w)
{
    DWORD c = 0;
    return SUCCEEDED(DwmGetWindowAttribute(w, DWMWA_CLOAKED, &c, sizeof(c))) && c != 0;
}
inline bool foreignWindow(HWND w)
{
    DWORD pid;
    GetWindowThreadProcessId(w, &pid);
    return pid != GetCurrentProcessId() && IsWindowVisible(w) && !IsIconic(w) && !cloaked(w) &&
           !shellWindow(w);
}
inline int widthOf(RECT r)
{
    return r.right - r.left;
}
inline int heightOf(RECT r)
{
    return r.bottom - r.top;
}
inline long at(long v, long low, long high)
{
    return std::max(low, std::min(v, high));
}
inline std::wstring quote(const std::wstring &s)
{
    std::wstring q = L"\"";
    unsigned slashes = 0;
    for (wchar_t c : s)
    {
        if (c == L'\\')
        {
            slashes++;
            continue;
        }
        q.append(slashes * (c == L'"' ? 2 : 1), L'\\');
        slashes = 0;
        if (c == L'"')
            q += L'\\';
        q += c;
    }
    q.append(slashes * 2, L'\\');
    return q + L'"';
}
inline bool launchExe(const std::wstring &file, const std::wstring &args, PROCESS_INFORMATION *out = nullptr)
{
    STARTUPINFOW si{sizeof(si)};
    PROCESS_INFORMATION pi{};
    auto line = quote(file) + L" " + args;
    bool ok = CreateProcessW(file.c_str(), line.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr,
                             nullptr, &si, &pi) != FALSE;
    if (ok)
    {
        CloseHandle(pi.hThread);
        pi.hThread = nullptr;
        if (out)
            *out = pi;
        else
            CloseHandle(pi.hProcess);
    }
    return ok;
}
// launchExe that hands the child inheritable duplicates of exactly these handles (no others), so the
// objects outlive this process for as long as the child runs.
inline bool launchExeKeeping(const std::wstring &file, const std::wstring &args, std::vector<HANDLE> keep,
                             PROCESS_INFORMATION *out = nullptr)
{
    std::vector<HANDLE> handles;
    for (HANDLE h : keep)
    {
        HANDLE copy = nullptr;
        if (h && DuplicateHandle(GetCurrentProcess(), h, GetCurrentProcess(), &copy, 0, TRUE, DUPLICATE_SAME_ACCESS))
            handles.push_back(copy);
    }
    SIZE_T size = 0;
    InitializeProcThreadAttributeList(nullptr, 1, 0, &size);
    std::vector<char> buffer(size);
    auto list = reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(buffer.data());
    bool listed = !handles.empty() && size && InitializeProcThreadAttributeList(list, 1, 0, &size);
    if (listed && !UpdateProcThreadAttribute(list, 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST, handles.data(),
                                             handles.size() * sizeof(HANDLE), nullptr, nullptr))
    {
        DeleteProcThreadAttributeList(list);
        listed = false;
    }
    STARTUPINFOEXW si{};
    si.StartupInfo.cb = sizeof(si);
    if (listed)
        si.lpAttributeList = list;
    PROCESS_INFORMATION pi{};
    auto line = quote(file) + L" " + args;
    bool ok = CreateProcessW(file.c_str(), line.data(), nullptr, nullptr, listed ? TRUE : FALSE,
                             CREATE_NO_WINDOW | (listed ? EXTENDED_STARTUPINFO_PRESENT : 0), nullptr, nullptr,
                             &si.StartupInfo, &pi) != FALSE;
    if (listed)
        DeleteProcThreadAttributeList(list);
    for (HANDLE h : handles)
        CloseHandle(h);
    if (ok)
    {
        CloseHandle(pi.hThread);
        pi.hThread = nullptr;
        if (out)
            *out = pi;
        else
            CloseHandle(pi.hProcess);
    }
    return ok;
}
inline constexpr wchar_t NativeTaskbarOwnerProp[] = L"DesktopStudio.NativeTaskbar.Owner.1";
struct Display
{
    HMONITOR handle;
    RECT monitor, work;
    unsigned dpi;
    std::wstring name;
    bool primary;
    UINT autoHideEdges = 0;
    RECT sizingWork{}; // OS work area before Desktop Studio registers its own appbars.
    int nativeTaskbarPixels=0;
    UINT nativeTaskbarEdge=UINT_MAX;
    bool nativeTaskbarOwned=false,nativeTaskbarAutoHide=false;
    // Device names of every display connected alongside this one (filled in by displays()), so a
    // widget pinned to a name Windows no longer uses can fall back to its display number.
    std::shared_ptr<const std::vector<std::wstring>> connected;
};
// Where desktop widgets are measured from: the whole monitor, or the work area before Desktop
// Studio's own bars reserve space, so turning Reserve bar edges on or off never moves them.
inline const RECT &freePlacementArea(const std::string &reference,const Display &d)
{
    return reference=="screen"?d.monitor:IsRectEmpty(&d.sizingWork)?d.work:d.sizingWork;
}
inline int nativeBarThickness(const RECT &bar,const RECT &monitor,UINT edge)
{
    const bool side=edge==ABE_LEFT || edge==ABE_RIGHT;
    const int depth=side?widthOf(bar):heightOf(bar), length=side?heightOf(bar):widthOf(bar);
    const int span=side?widthOf(monitor):heightOf(monitor), along=side?heightOf(monitor):widthOf(monitor);
    return depth>2 && depth<=span/2 && length>=along/2 ? depth:0;
}
inline UINT nativeBarSide(const RECT &bar,const RECT &monitor)
{
    if(widthOf(bar)>=heightOf(bar))
        return std::abs(bar.top-monitor.top)<std::abs(bar.bottom-monitor.bottom)?ABE_TOP:ABE_BOTTOM;
    return std::abs(bar.left-monitor.left)<std::abs(bar.right-monitor.right)?ABE_LEFT:ABE_RIGHT;
}
inline BOOL CALLBACK collectDisplay(HMONITOR m, HDC, LPRECT, LPARAM value)
{
    auto &all = *(std::vector<Display> *)value;
    MONITORINFOEXW info{};
    info.cbSize = sizeof(info);
    if (!GetMonitorInfoW(m, &info))
        return TRUE;
    unsigned x = 96, y = 96;
    using DpiFn = HRESULT(WINAPI *)(HMONITOR, int, UINT *, UINT *);
    static auto fn = (DpiFn)GetProcAddress(LoadLibraryW(L"shcore.dll"), "GetDpiForMonitor");
    if (fn)
        fn(m, 0, &x, &y);
    Display display{m, info.rcMonitor, info.rcWork, x, info.szDevice, (info.dwFlags & MONITORINFOF_PRIMARY) != 0};
    APPBARDATA bar{sizeof(bar)};
    HWND tray=display.primary?FindWindowW(L"Shell_TrayWnd",nullptr):nullptr;
    for (UINT edge : {ABE_LEFT, ABE_TOP, ABE_RIGHT, ABE_BOTTOM})
    {
        bar.uEdge = edge;
        bar.rc = info.rcMonitor;
        auto owner=reinterpret_cast<HWND>(SHAppBarMessage(ABM_GETAUTOHIDEBAREX,&bar));
        if (owner) {
            display.autoHideEdges |= 1u << edge;
            if(!display.primary && classname(owner)==L"Shell_SecondaryTrayWnd")tray=owner;
        }
    }
    const bool autoHide=(SHAppBarMessage(ABM_GETSTATE,&bar)&ABS_AUTOHIDE)!=0;
    if(display.primary){
        if(SHAppBarMessage(ABM_GETTASKBARPOS,&bar) && bar.uEdge<=ABE_BOTTOM){
            display.nativeTaskbarEdge=bar.uEdge;
            display.nativeTaskbarPixels=nativeBarThickness(bar.rc,display.monitor,bar.uEdge);
            if(autoHide)display.autoHideEdges|=1u<<bar.uEdge;
        }
    }else if(!tray){
        HWND next=nullptr;
        while((next=FindWindowExW(nullptr,next,L"Shell_SecondaryTrayWnd",nullptr))){
            if(MonitorFromWindow(next,MONITOR_DEFAULTTONEAREST)==m){tray=next;break;}
        }
    }
    RECT rect{};
    if(tray && GetWindowRect(tray,&rect)){
        if(display.nativeTaskbarEdge==UINT_MAX)display.nativeTaskbarEdge=nativeBarSide(rect,display.monitor);
        if(!display.nativeTaskbarPixels)
            display.nativeTaskbarPixels=nativeBarThickness(rect,display.monitor,display.nativeTaskbarEdge);
        if(autoHide && display.nativeTaskbarEdge<=ABE_BOTTOM)display.autoHideEdges|=1u<<display.nativeTaskbarEdge;
        display.nativeTaskbarAutoHide=(display.autoHideEdges&(1u<<display.nativeTaskbarEdge))!=0;
        display.nativeTaskbarOwned=GetPropW(tray,NativeTaskbarOwnerProp)!=nullptr;
        if(display.nativeTaskbarOwned)display.autoHideEdges&=~(1u<<display.nativeTaskbarEdge);
    }
    all.push_back(std::move(display));
    return TRUE;
}
// Record the full set of connected device names on each display (see Display::connected).
inline void linkDisplays(std::vector<Display> &all)
{
    auto names = std::make_shared<std::vector<std::wstring>>();
    for (const auto &d : all)
        names->push_back(d.name);
    for (auto &d : all)
        d.connected = names;
}
inline std::vector<Display> displays()
{
    std::vector<Display> d;
    EnumDisplayMonitors(nullptr, nullptr, collectDisplay, (LPARAM)&d);
    std::sort(d.begin(), d.end(), [](const Display &a, const Display &b) {
        if (a.primary != b.primary)
            return a.primary;
        return a.name < b.name;
    });
    if(!d.empty() && d.front().nativeTaskbarPixels>0)for(auto &m:d){
        if(!m.nativeTaskbarPixels)m.nativeTaskbarPixels=MulDiv(d.front().nativeTaskbarPixels,m.dpi,d.front().dpi);
    }
    linkDisplays(d);
    return d;
}
inline int scaled(int dip, unsigned dpi)
{
    return MulDiv(dip, dpi, 96);
}
inline HWND desktopParent()
{
    HWND w = nullptr;
    while ((w = FindWindowExW(nullptr, w, nullptr, nullptr)))
    {
        auto c = classname(w);
        if ((c == L"WorkerW" || c == L"Progman") && FindWindowExW(w, nullptr, L"SHELLDLL_DefView", nullptr))
            return w;
    }
    return nullptr;
}
inline HWND foregroundApp()
{
    auto w = GetForegroundWindow();
    return w && foreignWindow(w) ? w : nullptr;
}
inline std::wstring number(double n, int dp = 0)
{
    if (!std::isfinite(n))
        return L"\u2014";
    wchar_t b[96];
    swprintf(b, 96, dp == 1 ? L"%.1f" : L"%.0f", n);
    return b;
}
inline std::wstring bytes(double n, bool rate = false)
{
    if (n < 0 || !std::isfinite(n))
        return L"\u2014";
    const wchar_t *u[] = {L"B", L"KiB", L"MiB", L"GiB", L"TiB"};
    int i = 0;
    while (n >= 1024 && i < 4)
    {
        i++;
        n /= 1024;
    }
    return number(n, n < 10 && i ? 1 : 0) + L" " + u[i] + (rate ? L"/s" : L"");
}
// A transfer rate given in bytes per second, shown in decimal bits per second (as ISPs quote it).
inline std::wstring bitRate(double bytesPerSecond)
{
    if (bytesPerSecond < 0 || !std::isfinite(bytesPerSecond))
        return L"—";
    double n = bytesPerSecond * 8;
    const wchar_t *u[] = {L"bps", L"Kbps", L"Mbps", L"Gbps", L"Tbps"};
    int i = 0;
    while (n >= 1000 && i < 4)
    {
        i++;
        n /= 1000;
    }
    return number(n, n < 10 && i ? 1 : 0) + L" " + u[i];
}
