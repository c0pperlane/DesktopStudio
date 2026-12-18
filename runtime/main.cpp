#include "sensors.hpp"
#include <atomic>
#include <chrono>
#include "transport.hpp"
#include "shell.hpp"
#include "task_icons.hpp"
#include "tray_icons.hpp"
#include "tray_actions.hpp"
#include "tray_feed.hpp"
#include "battery_rate.hpp"
#include "connectivity.hpp"
#include "local_status.hpp"
#include "fan_sensors.hpp"
#include "composition.hpp"
#include "edge_shape.hpp"
#include "widget_joins.hpp"
#include "task_button_face.hpp"
#include <cassert>
#include <cstddef>
#include <ctime>
#include <csignal>
#include <exception>
#include <dbghelp.h> // lifecycle.hpp: minidump types (MiniDumpWriteDump is loaded at run time)
#include <wincodec.h>
#include "layered_tile.hpp"
#include <commctrl.h>
#include <windowsx.h>
#include <oleacc.h>
#include <uiautomationcore.h>
#include <uiautomationcoreapi.h>
#include "material_blur.hpp"
#include "desktop_material.hpp"
#include "desktop_material_check.hpp"
#include "hover_expansion.hpp"
#include "menu_theme.hpp"

namespace
{
constexpr wchar_t ControlClass[] = L"DesktopStudio.Runtime.Control.1";
constexpr wchar_t TileClass[] = L"DesktopStudio.Runtime.Tile.1";
constexpr wchar_t EdgeClass[] = L"DesktopStudio.Runtime.Edge.1";
constexpr UINT ShellEvent = WM_APP + 1, Remap = WM_APP + 2, Changed = WM_APP + 3, Inspect = WM_APP + 4,
               Refresh = WM_APP + 5, AppbarEvent = WM_APP + 6, UseRedirected = WM_APP + 7,
               PreviewTaskGroups = WM_APP + 8, NativeTrayChanged = WM_APP + 116, TrayIconsRefresh = WM_APP + 117;
enum
{
    TimerSample = 10,
    TimerClock,
    TimerSpectrum,
    TimerVisibility,
    TimerLayout,
    TimerProfile,
    TimerHelpers,
    TimerContentSize,
    TimerMediaRead,
    TimerIslandRetry,
    TimerHoverExpansion,
    TimerHardwareWake,
    TimerWallpaperRetry,
    TimerTray,
    TimerUpdates,
    TimerBatteryRate,
    TimerConnectivity,
    TimerLyricFrames,
    TimerMediaProgress,
    TimerKeepSurfaces,
    TimerLiveBlur,
    TimerLidFoldRetry,
    TimerKeyboard,
    TimerStorage,
    TimerDriveChange,
    TimerFanFrames
};
BatteryRateSampler batteryRate;
// Local readouts (local_status.hpp): VPN, camera/microphone in use, lock keys and language, storage.
constexpr UINT VpnChanged = WM_APP + 160;
VpnWatch vpnWatch;
MullvadWatch mullvadWatch; // Mullvad's own CLI event stream, when the app is installed.
PrivacyWatch privacyWatch;
KeyboardStatus keyboardStatus;
bool keyboardInput = false; // Raw keyboard input registered while a Lock keys widget shows.
std::vector<DriveSpace> fixedDrives;
bool fixedDrivesRead = false;
ConnectivitySampler connectivity;
// Fans (fan_sensors.hpp): read on a background thread while a Fans widget shows; it posts
// FansChanged when a reading changes.
constexpr UINT FansChanged = WM_APP + 161;
fans::Monitor fanMonitor;
fans::Snapshot fanState;
// Each fan's rotation in turns (0..1), advanced by real elapsed time while its widget animates.
std::map<std::string,double> fanPhases;
double fanFrameAt = 0;
// An installed copy also checks for updates while it runs, not only at sign-in.
// Setup.exe throttles quiet checks to 5.5 h (shorter than this 6 h timer, so no tick is skipped)
// and applies an update found mid-session only once the session has been idle for a while.
void checkForUpdates()
{
    auto setup=join(binDir(),L"Setup.exe");
    if(GetFileAttributesW(setup.c_str())!=INVALID_FILE_ATTRIBUTES)launchExe(setup,L"--check-for-updates --quiet");
}
HWND control = nullptr;
HINSTANCE instance = nullptr;
UINT shellRestart = 0;
UINT inspectorChanged = 0;
int editorPlaybackDemand = 0;
std::wstring layoutFile, home;
bool locked = false, screenOff = false, ending = false, preview = false, building = false, harness = false;
std::string lastProfile;
Profile current;
Theme configuredTheme;
bool contrast = false;
bool transparencyEffects = true;
bool materialBlurAllowed(){return !contrast && transparencyEffects;}
// High contrast keeps its full-strength system highlight regardless of the profile.
float highlightStrength(){return contrast?1.f:current.highlightOpacity/100.f;}
void useSystemTheme()
{
    current.theme = configuredTheme;
    transparencyEffects=windowsTransparencyEffects();
    HIGHCONTRASTW hc{sizeof(hc)};
    contrast = SystemParametersInfoW(SPI_GETHIGHCONTRAST, sizeof(hc), &hc, 0) &&
               bool(hc.dwFlags & HCF_HIGHCONTRASTON);
    current.systemCornerRadius=contrast?0:-1;
    if (!contrast)
        return;
    auto col = [](int id) {
        COLORREF c = GetSysColor(id);
        return unsigned((GetRValue(c) << 16) | (GetGValue(c) << 8) | GetBValue(c));
    };
    current.theme.bg = current.theme.panel = col(COLOR_WINDOW);
    current.theme.text = current.theme.muted = col(COLOR_WINDOWTEXT);
    current.theme.border = col(COLOR_HIGHLIGHT);
    current.theme.accent = current.theme.accent2 = current.theme.text;
    current.theme.radius = 0;
}
std::vector<Display> monitors;
// A tile's display, safe while a display was just removed and the tiles still await their reflow.
inline const Display &displayAt(size_t screen)
{
    static const Display none{nullptr, {0, 0, 1, 1}, {0, 0, 1, 1}, 96, L"", true};
    return monitors.empty() ? none : monitors[std::min(screen, monitors.size() - 1)];
}
// The displays whose windows a taskbar shows (see Widget::taskWindows). With "auto", windows on a
// display that has no taskbar of its own appear on the primary display's taskbar (or the first
// display with one), so moving a window to such a display never makes it vanish.
inline bool displayHasTaskbar(const Profile &p,const std::vector<Display> &screens,int index)
{
    return index>=0 && index<int(screens.size()) &&
        std::any_of(p.widgets.begin(),p.widgets.end(),[&](const Widget &w){return w.type=="tasks" && onDisplay(w,index,screens[index]);});
}
inline std::set<HMONITOR> taskDisplays(const Profile &p,const std::vector<Display> &screens,const Widget &w,int screen)
{
    std::set<HMONITOR> shown;
    if(screen<0 || screen>=int(screens.size()))return shown;
    shown.insert(screens[screen].handle);
    if(w.taskWindows=="all"){
        for(const auto &d:screens)shown.insert(d.handle);
    }else if(w.taskWindows!="display"){
        int host=-1;
        for(int i=0;i<int(screens.size());++i)
            if(displayHasTaskbar(p,screens,i) && (host<0 || (screens[i].primary && !screens[host].primary)))host=i;
        if(host==screen)
            for(int i=0;i<int(screens.size());++i)
                if(!displayHasTaskbar(p,screens,i))shown.insert(screens[i].handle);
    }
    return shown;
}
inline std::vector<std::vector<Task>> tileGroups(const std::vector<Task> &list,const Widget &w,int screen)
{
    return grouped(list,taskDisplays(current,monitors,w,screen));
}
inline std::vector<std::vector<Task>> tileGroupsOn(const std::vector<Task> &list,const Widget &w,HMONITOR display)
{
    for(int i=0;i<int(monitors.size());++i)if(monitors[i].handle==display)return tileGroups(list,w,i);
    return grouped(list,display);
}
Compositor compositor;
Sensors sensors;
Helpers helpers;
VolumeObserver volume;
#include "brightness.hpp"
#include "start_key.hpp"
StartKey startKey;
#include "osd_guard.hpp"
OsdGuard osdGuard;
#include "show_desktop.hpp"
ShowDesktopGuard showDesktopGuard;
#include "live_backdrop.hpp"
LiveBackdropWatch liveBackdropWatch;
// GUID_VIDEO_CURRENT_MONITOR_BRIGHTNESS: the current monitor's brightness level changed.
static const GUID CurrentMonitorBrightness={0x8ffee2c6,0x2d01,0x46be,{0xad,0xb9,0x39,0x8a,0xdd,0xc5,0xb4,0xff}};
HPOWERNOTIFY brightnessNotify=nullptr;
DirectoryWatch profileWatch;
ID2D1Factory *d2d = nullptr;
IDWriteFactory *dw = nullptr;
std::map<std::tuple<std::wstring, int, bool, DWRITE_TEXT_ALIGNMENT>, IDWriteTextFormat *> fonts;
const Theme &tileTheme(const Widget &w)
{
    const Theme &base=w.hasTheme && !contrast ? w.theme : current.theme;
    // A bar with its own corner radius overrides the widget style's radius for everything on it.
    const int own=ownBarRadius(current,w.surface);
    if(own<0 || base.radius==own)return base;
    w.barTheme=base;w.barTheme.radius=own;
    return w.barTheme;
}
std::vector<HWINEVENTHOOK> hooks;
std::vector<HPOWERNOTIFY> powerSubs;
std::vector<Task> tasks;
HWND lastApp = nullptr;
Task foregroundWindow{};
std::array<BYTE, 32> bands{};
std::array<BYTE, 128> wave{};
DWORD frameSequence = ~0u;
std::map<std::pair<int, std::string>, RECT> reserved;
std::vector<HWND> edges;
HANDLE taskbarConsumer = nullptr;
DWORD taskbarConsumerPid = 0;
void readTaskbarConsumer()
{
    std::string buf;
    DWORD pid = 0;
    if (readBytes(join(helpers.mediaDir, L"task-list-consumer.json"), buf, 8192))
    {
        try
        {
            pid = (DWORD)json::parse(buf).get("pid").integer();
        }
        catch (...)
        {
        }
    }
    if (pid == taskbarConsumerPid && taskbarConsumer &&
        WaitForSingleObject(taskbarConsumer, 0) == WAIT_TIMEOUT)
        return;
    if (taskbarConsumer)
    {
        CloseHandle(taskbarConsumer);
        taskbarConsumer = nullptr;
    }
    taskbarConsumerPid = 0;
    if (!pid)
        return;
    HANDLE proc = OpenProcess(SYNCHRONIZE | PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!proc)
        return;
    std::wstring path(32768, 0);
    DWORD length = DWORD(path.size());
    if (QueryFullProcessImageNameW(proc, 0, path.data(), &length) &&
        _wcsicmp(path.c_str(), join(binDir(), L"ShellSettings.exe").c_str()) == 0)
    {
        taskbarConsumer = proc;
        taskbarConsumerPid = pid;
    }
    else
        CloseHandle(proc);
}
// More Media.exe consumers besides ShellSettings' task list: media-session\consumer-<pid>.json
// {"pid":N,"visualizer":bool,"media":bool}, written by QmlHost (bin\qt\QmlHostCore.exe) while a
// QML shell reads the audio feed and removed when it exits. This keeps the visualiser/beat feed
// alive in QML exclusive mode, where no Desktop Studio widget asks for it. Files of exited
// processes are removed; other executables are ignored.
struct MediaConsumer
{
    HANDLE proc = nullptr;
    bool viz = false, media = false;
};
std::map<DWORD, MediaConsumer> mediaConsumers;
void readMediaConsumers()
{
    std::map<DWORD, MediaConsumer> next;
    const auto qmlHost = join(join(binDir(), L"qt"), L"QmlHostCore.exe");
    WIN32_FIND_DATAW fd{};
    HANDLE find = FindFirstFileW(join(helpers.mediaDir, L"consumer-*.json").c_str(), &fd);
    if (find != INVALID_HANDLE_VALUE)
    {
        do
        {
            const auto file = join(helpers.mediaDir, fd.cFileName);
            std::string buf;
            DWORD pid = 0;
            bool viz = false, media = false;
            if (readBytes(file, buf, 4096))
            {
                try
                {
                    const auto v = json::parse(buf);
                    pid = (DWORD)v.get("pid").integer();
                    viz = v.get("visualizer").flag(false);
                    media = v.get("media").flag(false);
                }
                catch (...)
                {
                }
            }
            if (!pid || next.count(pid))
                continue;
            HANDLE proc = nullptr;
            if (auto old = mediaConsumers.find(pid); old != mediaConsumers.end() && old->second.proc &&
                WaitForSingleObject(old->second.proc, 0) == WAIT_TIMEOUT)
                std::swap(proc, old->second.proc);
            else if ((proc = OpenProcess(SYNCHRONIZE | PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid)) != nullptr)
            {
                std::wstring path(32768, 0);
                DWORD length = DWORD(path.size());
                const bool ours = QueryFullProcessImageNameW(proc, 0, path.data(), &length) &&
                                  _wcsicmp(path.c_str(), qmlHost.c_str()) == 0;
                const bool alive = WaitForSingleObject(proc, 0) == WAIT_TIMEOUT;
                if (!ours || !alive)
                {
                    CloseHandle(proc);
                    proc = nullptr;
                    if (!alive)
                        DeleteFileW(file.c_str());
                    continue;
                }
            }
            else
            {
                if (GetLastError() == ERROR_INVALID_PARAMETER) // no such process
                    DeleteFileW(file.c_str());
                continue;
            }
            next[pid] = {proc, viz, media};
        } while (FindNextFileW(find, &fd));
        FindClose(find);
    }
    for (auto &[pid, c] : mediaConsumers)
        if (c.proc)
            CloseHandle(c.proc);
    mediaConsumers = std::move(next);
}
bool timers[64]{}; // Indexed by the Timer* ids above (10 and up).
int videoMs = 33;
#include "lyric_motion.hpp"
struct Tile;
struct ShellEdgePaint
{
    HWND window=nullptr,owner=nullptr;
    std::unique_ptr<Tile> surface;
    RECT local{}, body{};
    bool dirty=true, havePixels=false;
    float glow=0;
    void close();
};
struct Tile
{
    Widget w;
    TaskTileBitmaps appImages;
    size_t screen = 0;
    ULONGLONG lastCloakReset = 0; // keepSurfaces: when this window's cloak was last reset

    RECT rect{};
    D2D1_RECT_F noteBody{}; // a sticky note's text area in DIPs from rect's corner (set while drawing)
    std::wstring fingerprint, accessibleName;
    std::string appliedContent; // reload_apply.hpp: the settings this tile was last drawn for
    std::wstring lyricTrack;
    bool expandedDetail=false;
    LyricMotion lyricMotion;
    LyricReadingScroll readingScroll;
    LyricLayouts lyricLayouts;
    float lyricRestTop=-1,lyricFromTop=-1;
    float lyricScroll = 0, lyricScrollMax = 0;
    HWND hwnd = nullptr;
    Layer layer;
    LayeredTileSurface layered;
    bool dockBacking=false;
    WidgetBackdrop nativeBackdrop;
    bool nativeBlurRequested=false;
    ShellEdgePaint shellEdge;
    unsigned cornerEnds=0;
    int returnPixels=0;
    EdgePaths edgePaths;
    TaskButtonPath taskHighlight, taskHoverPath;
    RECT sharedCut{};
    bool inputUsesCoverage=false;
    int hoveredTaskCell = -1;
    std::array<RECT,3> playbackButtons{};
    float playbackRadius=8;
    POINT playbackPointer{LONG_MIN,LONG_MIN};
    int pressedPlaybackButton=-1;
    int playbackButtonAt(POINT client) const
    {
        for(size_t i=0;i<playbackButtons.size();++i){
            const auto &b=playbackButtons[i];
            if(roundedFaceContains(float(b.left),float(b.top),float(b.right),float(b.bottom),
                                   playbackRadius,client.x+.5f,client.y+.5f))return int(i);
        }
        return -1;
    }
    // Client-pixel cells of the tray row: [0] is the overflow arrow, then one per shown icon.
    std::vector<RECT> trayCells;
    std::vector<TrayIcon> trayShown;
    int trayPressCell=0;      // icon cell pressed on the tray widget (0 = none)
    bool trayIconDrag=false;  // that icon is being dragged rather than clicked
    int trayCellAt(POINT client) const
    {
        for(size_t i=0;i<trayCells.size();++i)if(PtInRect(&trayCells[i],client))return int(i);
        return -1;
    }
    // System area sections in client pixels: the status cluster and the clock.
    RECT areaCluster{},areaClock{};
    int areaSectionAt(POINT client) const
    {
        if(PtInRect(&areaCluster,client))return 1;
        if(PtInRect(&areaClock,client))return 2;
        return 0;
    }
    const char *playbackAction(POINT client) const
    {
        if(IsRectEmpty(&playbackButtons[0]) && pressedPlaybackButton<0)return "playpause";
        int button=playbackButtonAt(client);
        if(button<0 || button!=pressedPlaybackButton)return nullptr;
        return button==0?"previous":button==1?"playpause":"next";
    }
    ID2D1RenderTarget *target = nullptr;
    ID2D1HwndRenderTarget *hwndTarget = nullptr; // Non-owning alias for a redirected surface.
    ID2D1RoundedRectangleGeometry *contentMask = nullptr;
    ID2D1Layer *contentLayer = nullptr;
    ID2D1SolidColorBrush *brush = nullptr;
    ID2D1LinearGradientBrush *material = nullptr;
    ID2D1BitmapBrush *wallpaperBrush = nullptr;
    uint64_t wallpaperVersion = 0;
    unsigned materialTop = 0, materialMid = 0, materialBottom = 0;
    ID2D1BitmapBrush *sleeve = nullptr;
    std::string sleeveKey;
    int pendingAppIconSize=0;
    UINT pendingAppIconDpi=96;
    bool visible = false, hover = false, pressed = false, dragged = false;
    bool rightResize = false, handledRightDown = false;
    POINT dragStart{}, lastPointer{};
    RECT dragOrigin{};
    RECT dragPreview{};
    CardJoins joins; // touching desktop neighbours (widget_joins.hpp)
    std::vector<std::pair<std::string,RECT>> dragGroup; // joined cards following this drag, at their origins
    SIZE dragDesktopSize{};
    mutable SIZE measuredDragSize{};
    mutable RECT measuredDragArea{};
    mutable UINT measuredDragDpi=0;
    unsigned dragModifiers = 0;
    unsigned resizeAxes = 0;
    int resizeGpuCount = 0, resizeTaskCount = 0, resizeCoreCount = 0;
    float glow = 0, targetGlow = 0;
    ULONGLONG anim = 0;
    std::string reason = "start";
    uint64_t redraws = 0;
    // Screen position of the window when its wallpaper backdrop was last painted. While bars glide,
    // a tile that only slides a few pixels keeps that backdrop and repaints once the glide settles.
    POINT backdropAt{LONG_MIN,LONG_MIN};
    bool backdropStale = false;
    uint64_t slideSkips = 0;
    std::map<std::string,uint64_t> paintCauses;
    void releaseRenderTarget()
    {
        release(wallpaperBrush);
        release(contentLayer);
        release(target);
    }
    ~Tile()
    {
        shellEdge.close();
        if (hwnd && IsWindow(hwnd))
            DestroyWindow(hwnd);
        release(sleeve);
        release(material);
        release(brush);
        release(contentMask);
        releaseRenderTarget();
    }
};
void ShellEdgePaint::close()
{
    if(window && GetWindow(window,GW_OWNER)==owner)DestroyWindow(window);
    window=owner=nullptr;
    surface.reset();
    havePixels=false;
}
std::vector<std::unique_ptr<Tile>> tiles;
std::map<std::pair<size_t,std::string>,std::unique_ptr<Tile>> dockBackings;
// rect remains the layout and input anchor. Only the paint window grows into
// the extra strip occupied by the perpendicular return.
RECT tileWindowBounds(const Tile &t,RECT logical)
{
    if(t.cornerEnds && t.returnPixels){
        switch(attachedFace(current,t.w)){
        case EdgeFace::top: logical.bottom+=t.returnPixels;break;
        case EdgeFace::bottom: logical.top-=t.returnPixels;break;
        case EdgeFace::left: logical.right+=t.returnPixels;break;
        case EdgeFace::right: logical.left-=t.returnPixels;break;
        default:break;
        }
    }
    return logical;
}
RECT tileWindowBounds(const Tile &t){return tileWindowBounds(t,t.rect);}
#include "surface_hit.hpp"
bool updateCornerEnds(Tile &t,const RECT &logical)
{
    const auto &d=monitors[t.screen];
    const unsigned ends=meltCornerEnds(current,t.w,d,logical,t.dockBacking);
    const int extra=ends?meltReturnPixels(current,t.w,d,logical,t.dockBacking):0;
    if(t.cornerEnds==ends && t.returnPixels==extra)return false;
    t.cornerEnds=ends;t.returnPixels=extra;return true;
}
struct FaceMaterial { float opacity; bool blur; };
FaceMaterial tileFaceMaterial(const Tile &t)
{
    // With Windows' Transparency effects off (Settings > Personalization > Colors), every surface is
    // drawn solid like Windows' own taskbar; WM_SETTINGCHANGE re-reads the switch and rebuilds tiles.
    if(contrast || !transparencyEffects)return {100.f,false};
    const auto &theme=tileTheme(t.w);
    const float tint=float(theme.backgroundOpacity);
    if(!edgeWidget(t.w))return {tint,theme.backdropBlur};
    if(!t.dockBacking && continuousItem(current,t.w))return {tint,false};
    const bool top=t.w.surface=="top";
    const auto &bar=top?current.topBarMaterial:current.dockMaterial;
    const bool blur=bar.blur.value_or(theme.backdropBlur);
    // A bar's own opacity is absolute: desktop widget opacity no longer scales it down.
    if(bar.opacity)return {float(*bar.opacity),blur};
    // Older profiles used the look's opacity only on the shared backing, scaled by the style.
    const int preset=t.dockBacking?(top?current.topBarOpacity:current.dockOpacity):100;
    return {tint*preset/100.f,blur};
}
float materialFaceOpacity(const Tile &t)
{
    return tileFaceMaterial(t).opacity;
}
bool usesLayeredTile(const Tile &t)
{
    return t.dockBacking || ((continuousItem(current,t.w) || materialFaceOpacity(t)<100) &&
                              (t.w.through || t.layer.failed));
}
// With a frosted highlight, a hovered translucent item (or the hovered button of a running-apps
// strip) blurs what is behind it even when its surface is otherwise unblurred.
bool frostedHover(const Tile &t)
{
    if(!current.highlightBlur || t.dockBacking)return false;
    return t.w.type=="tasks"?t.hoveredTaskCell>=0:t.hover;
}
bool wantsBackdropBlur(const Tile &t)
{
    const auto material=tileFaceMaterial(t);
    return materialBlurAllowed() && material.opacity<100 && (material.blur || frostedHover(t));
}
bool hoveredTaskChip(const Tile &t,RECT &chip);
// Blur source. Desktop Blur paints a blurred copy of the wallpaper once (paintWallpaperBackdrop).
// Live-Blur lets DWM blur whatever is behind the bar, kept current by Windows as apps move
// underneath (LiveBlur in material_blur.hpp). "auto" is Live on power and Desktop on battery;
// an explicit choice holds on battery too.
inline bool liveBlurFor(const std::string &mode,bool onPower){return mode=="live" || (mode=="auto" && onPower);}
bool onMainsPower()
{
    SYSTEM_POWER_STATUS power{};
    if(!GetSystemPowerStatus(&power))return true;
    return power.ACLineStatus==1 || (power.BatteryFlag&128)!=0;
}
bool livePowerState=onMainsPower();
bool liveBlurActive(){return liveBlurFor(current.blurMode,livePowerState);}
// Host-backdrop brushes render black on 26H2, so Live-Blur uses the accent blur with a shape region.
// Desktop widgets are children of the desktop window, where only the wallpaper is behind them.
bool wantsNativeBackdropBlur(const Tile &t,HWND window)
{
    if(!liveBlurActive() || !window || harness || preview)return false;
    if(GetWindowLongPtrW(window,GWL_STYLE)&WS_CHILD)return false;
    return wantsBackdropBlur(t);
}
DesktopMaterial::Cache wallpaperCache;
template<class Fill> void paintWallpaperBackdrop(Tile &t,Fill fill)
{
    // Under Live-Blur, DWM draws the blurred background itself.
    if(!t.hwnd || !wantsBackdropBlur(t) || t.nativeBlurRequested || t.screen>=monitors.size())return;
    if(t.wallpaperVersion!=wallpaperCache.version){release(t.wallpaperBrush);t.wallpaperVersion=wallpaperCache.version;}
    const auto &d=monitors[t.screen];
    if(!t.wallpaperBrush){
        RECT desktop=d.monitor;
        for(auto &display:monitors)UnionRect(&desktop,&desktop,&display.monitor);
        auto image=wallpaperCache.get(d,desktop,control);
        if(!image)return;
        auto props=D2D1::BitmapProperties(D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM,D2D1_ALPHA_MODE_IGNORE),96,96);
        ID2D1Bitmap *bitmap=nullptr;
        if(FAILED(t.target->CreateBitmap(D2D1::SizeU(image->width,image->height),image->pixels.data(),
                  image->width*4,props,&bitmap)))return;
        t.target->CreateBitmapBrush(bitmap,&t.wallpaperBrush);
        release(bitmap);
    }
    if(!t.wallpaperBrush)return;
    POINT at{};ClientToScreen(t.hwnd,&at);
    ID2D1Bitmap *bitmap=nullptr;t.wallpaperBrush->GetBitmap(&bitmap);
    auto size=bitmap->GetPixelSize();release(bitmap);
    const float unit=96.f/d.dpi;
    auto matrix=D2D1::Matrix3x2F::Scale(widthOf(d.monitor)*unit/size.width,heightOf(d.monitor)*unit/size.height)*
                D2D1::Matrix3x2F::Translation((d.monitor.left-at.x)*unit,(d.monitor.top-at.y)*unit);
    t.wallpaperBrush->SetTransform(matrix);
    fill(t.wallpaperBrush);
}
TaskIconCache taskIcons;
TrayIconSource trayIcons;
// Live tray icons from Explorer (tray_feed.hpp); TrayFeedChanged tells the UI thread to repaint them.
TrayFeed trayFeed;
constexpr UINT TrayFeedChanged = WM_APP + 145;
void startTrayHook(DWORD delay); // after lifecycle.hpp
int trayIconPixels=24;
// While a bar icon is dragged the arrow appears even with an empty overflow, as a place to drop it.
bool trayDragging=false;
bool trayArrowVisible(){return trayIcons.overflowCount>0 || trayDragging;}
// A translucent copy of the tray icon that follows the pointer while it is dragged.
struct TrayGhost
{
    HWND window=nullptr;
    int size=0;
    void show(const TaskPixels &pixels,POINT at)
    {
        hide();
        if(!pixels || pixels->size<1)return;
        static const ATOM registered=[]{
            WNDCLASSW wc{};wc.lpfnWndProc=DefWindowProcW;wc.hInstance=GetModuleHandleW(nullptr);
            wc.lpszClassName=L"DesktopStudio.TrayGhost.1";return RegisterClassW(&wc);
        }();
        if(!registered)return;
        size=pixels->size;
        window=CreateWindowExW(WS_EX_LAYERED|WS_EX_TRANSPARENT|WS_EX_TOPMOST|WS_EX_TOOLWINDOW|WS_EX_NOACTIVATE,
                               L"DesktopStudio.TrayGhost.1",L"",WS_POPUP,at.x-size/2,at.y-size/2,size,size,
                               nullptr,nullptr,GetModuleHandleW(nullptr),nullptr);
        if(!window)return;
        HDC screen=GetDC(nullptr),memory=CreateCompatibleDC(screen);
        HBITMAP bitmap=taskMenuBitmap(*pixels);
        HGDIOBJ old=SelectObject(memory,bitmap);
        POINT origin{at.x-size/2,at.y-size/2},zero{};SIZE extent{size,size};
        BLENDFUNCTION blend{AC_SRC_OVER,0,200,AC_SRC_ALPHA};
        UpdateLayeredWindow(window,screen,&origin,&extent,memory,&zero,0,&blend,ULW_ALPHA);
        SelectObject(memory,old);DeleteObject(bitmap);DeleteDC(memory);ReleaseDC(nullptr,screen);
        ShowWindow(window,SW_SHOWNOACTIVATE);
    }
    void move(POINT at)
    {
        if(window)SetWindowPos(window,HWND_TOPMOST,at.x-size/2,at.y-size/2,0,0,SWP_NOSIZE|SWP_NOACTIVATE|SWP_SHOWWINDOW);
    }
    void hide(){if(window){DestroyWindow(window);window=nullptr;}}
    // Bar windows moved or resized during the drag may be raised above it; keep it on top.
    void raise(){if(window)SetWindowPos(window,HWND_TOPMOST,0,0,0,0,SWP_NOMOVE|SWP_NOSIZE|SWP_NOACTIVATE);}
} trayGhost;
Tile *pointerOwner = nullptr;
constexpr UINT_PTR PointerFallback = 2;
constexpr UINT_PTR LyricFrame = 3;
constexpr int DragEscape = 2;
bool dragEscapeRegistered = false;
void cancelPointer(Tile &t);
std::set<std::string> dirtySizes;
// start: when this glide began (0: the shared expansionStart), so a glide retargeted mid-flight keeps its pace.
struct HoverRect{Tile *tile;RECT from,to;double start=0;};
std::vector<HoverRect> hoverRects;
std::string expandedWidget;
// Milliseconds from a precise clock; GetTickCount64 only advances every ~15.6 ms, which made glides step.
inline double preciseMs(){return std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now().time_since_epoch()).count();}
double expansionStart=0;
#include "frame_pump.hpp"
FramePump framePump;
// Lyric line changes and reading scrolls also step once per composed frame.
FramePump lyricPump;
void startLyricFrames(HWND tile);
void targetHoverExpansion(const std::string &id,bool animate);
bool noteIsEditing(const std::string &id);
// The note whose text the editor currently shows; its card leaves the text area empty.
std::string noteEditingId;
void oneShot(UINT_PTR id, UINT ms);
void queueContentSize(const Tile &t)
{
    const bool dynamic=edgeWidget(t.w)?t.w.fitWidth || t.w.fitHeight:
        (t.w.freeFitWidth || t.w.freeFitHeight) && (t.w.type=="gpu" || t.w.type=="system" || t.w.type=="tasks" ||
        t.w.type=="activeWindow" || t.w.type=="date" || t.w.type=="uptime" || t.w.type=="brightness");
    if (t.visible && dynamic && t.w.type!="visualizer" &&
        t.w.type!="spacer" && !ending)
    {
        dirtySizes.insert(t.w.id);
        if (!pointerOwner) oneShot(TimerContentSize,16);
    }
}
void clearTaskHints(HWND owner);
void invalidate(Tile &t, const char *reason)
{
    t.reason = reason;
    if (t.visible && t.hwnd)
        InvalidateRect(t.hwnd, nullptr, FALSE);
}
// The System area combines the tray, status icons and the clock, so it follows their updates.
inline bool systemAreaFollows(const std::string &type)
{
    return type=="clock" || type=="date" || type=="tray" || type=="battery" || type=="volume" ||
           type=="wifi" || type=="bluetooth" || type=="microphone";
}
void markType(const std::string &type, const char *why)
{
    for (auto &t : tiles)
        if (t->w.type == type || (t->w.type=="systemArea" && systemAreaFollows(type)) ||
            (t->w.type=="combo" && std::find(t->w.parts.begin(),t->w.parts.end(),type)!=t->w.parts.end()))
        {
            queueContentSize(*t);
            invalidate(*t, why);
        }
}
bool anyVisible(const std::string &type)
{
    // A Combined widget counts as showing each of its parts, so their data sources stay active.
    return std::any_of(tiles.begin(), tiles.end(), [&](auto &t) { return t->visible && (t->w.type == type ||
        (t->w.type=="combo" && std::find(t->w.parts.begin(),t->w.parts.end(),type)!=t->w.parts.end())); });
}
// Local readouts (local_status.hpp): each re-reads its source and repaints only on a change.
void refreshVpn()
{
    VpnStatus next;
    {
        std::lock_guard<std::mutex> hold(trayFeed.lock);
        next=resolveVpn(trayFeed.items,vpnWatch.adapter);
    }
    // Mullvad's daemon is the authority while its stream reports; otherwise the generic readers.
    const auto mullvad=mullvadWatch.active()?mullvadWatch.current():MullvadReading{};
    if(mullvad.ok)next=mullvadStatus(mullvad,next);
    else rememberVpn(next,vpnWatch.lastApp);
    if(next!=vpnWatch.status){vpnWatch.status=std::move(next);markType("vpn","vpn status");}
}
void refreshKeyboard()
{
    auto next=readKeyboard();
    if(next!=keyboardStatus){keyboardStatus=std::move(next);markType("lockKeys","keyboard state");}
}
void refreshDrives()
{
    auto next=readFixedDrives();
    fixedDrivesRead=true;
    if(next!=fixedDrives){fixedDrives=std::move(next);markType("storage","drive space");}
}
// Raw keyboard input reaches the hidden control window only as WM_INPUT; it carries no text.
void keyboardInputSink(bool on)
{
    if(on==keyboardInput || !control)return;
    RAWINPUTDEVICE device{0x01,0x06,DWORD(on?RIDEV_INPUTSINK:RIDEV_REMOVE),on?control:nullptr};
    if(RegisterRawInputDevices(&device,1,sizeof(device)) || !on)keyboardInput=on;
}
void setTick(UINT_PTR id, bool want, UINT interval)
{
    if (timers[id] == want)
        return;
    timers[id] = want;
    // Bar glides follow the display's own refresh (60–240 Hz) instead of a coarse 16 ms timer.
    if (id == TimerHoverExpansion && framePump.run(want, control, UINT(id)))
        return;
    if (want)
        SetTimer(control, id, interval, nullptr);
    else
        KillTimer(control, id);
}
void oneShot(UINT_PTR id, UINT ms)
{
    if (!timers[id])
        setTick(id, true, ms);
}
unsigned mediaReadAttempts=0;
bool allowsWidgetAnimation(const Tile &tile)
{
    if(!current.animations || !tile.w.animate || !tile.visible || contrast)return false;
    BOOL enabled=TRUE;
    SystemParametersInfoW(SPI_GETCLIENTAREAANIMATION,0,&enabled,0);
    return enabled!=FALSE;
}
constexpr UINT_PTR WordFrame = 4;
void startLyricFrames(HWND tile)
{
    // The tile's own timer stays as a fallback should the frame thread be unavailable.
    if(!control || !lyricPump.run(true,control,TimerLyricFrames))SetTimer(tile,LyricFrame,16,nullptr);
}
ULONGLONG mediaStateTick = 0;
// Characters of the current synced line sung so far (fractional), or -1 when not following words.
// Enhanced LRC word stamps drive it when present; otherwise the line fills at a singing pace,
// finishing no later than the next line.
float lyricSungCharacters(const Widget &w,const std::wstring &line)
{
    const auto &m=helpers.mediaState;
    if(!w.lyricWords || line.empty() || m.get("lyricMode").str()!="synced" || wide(m.get("current").str())!=line)return -1;
    auto number=[&](const char *key,double fallback){const auto &v=m.get(key);return v.kind==Value::Number?v.number:fallback;};
    const double start=number("cueStart",-1),position=number("position",-1);
    if(start<0 || position<0)return -1;
    double elapsed=position+number("offsetMs",0)/1000.0;
    if(m.get("playing").flag())elapsed+=double(GetTickCount64()-mediaStateTick)/1000.0;
    const double length=double(line.size()),next=number("cueEnd",-1);
    auto paced=[&](double from,double characters){
        double end=from+.07*characters+.35;
        return next>from?std::min(next,end):end;
    };
    const auto &marks=m.get("cueMarks").array;
    if(marks.size()>=2){
        double sung=0;
        for(size_t i=0;i+1<marks.size();i+=2){
            const double offset=marks[i].number,at=marks[i+1].number;
            if(elapsed<at)break;
            const bool last=i+3>=marks.size();
            const double following=last?length:marks[i+2].number;
            const double until=last?paced(at,length-offset):marks[i+3].number;
            sung=offset+(following-offset)*std::clamp((elapsed-at)/std::max(.05,until-at),0.,1.);
        }
        return float(std::clamp(sung,0.,length));
    }
    const double end=paced(start,length);
    return float(end<=start?length:length*std::clamp((elapsed-start)/(end-start),0.,1.));
}
void followLyricWords(Tile &tile)
{
    const auto &m=helpers.mediaState;
    const auto line=wide(m.get("current").str());
    const float sung=tile.visible && m.get("playing").flag()?lyricSungCharacters(tile.w,line):-1;
    if(sung>=0 && sung<float(line.size()))SetTimer(tile.hwnd,WordFrame,50,nullptr);
    else KillTimer(tile.hwnd,WordFrame);
}
void refreshMediaState(bool retry=false)
{
    setTick(TimerMediaRead,false,0);
    if(!retry)mediaReadAttempts=0;
    if(!anyVisible("nowPlaying") && !anyVisible("lyrics") && !anyVisible("mediaProgress"))return;
    DWORD readError=ERROR_SUCCESS;
    if(helpers.load(true,&readError))
    {
        mediaStateTick=GetTickCount64();
        for(auto &tile:tiles){
            if(tile->w.type!="lyrics" || !tile->visible || !tile->hwnd)continue;
            followLyricWords(*tile);
            if(tile->lyricMotion.observe(helpers.mediaState,allowsWidgetAnimation(*tile) &&
                                         helpers.mediaState.get("playing").flag(),GetTickCount64())){
                tile->lyricFromTop=tile->lyricRestTop;
                startLyricFrames(tile->hwnd);
            }
            else if(!tile->lyricMotion.start && !tile->readingScroll.start)KillTimer(tile->hwnd,LyricFrame);
        }
        markType("lyrics","media timeline");
        markType("nowPlaying","media metadata");
        markType("mediaProgress","media metadata");
    }
    else if(mediaReadAttempts<6 || readError==ERROR_SHARING_VIOLATION || readError==ERROR_LOCK_VIOLATION)
    {
        // Releasing a reader's exclusive lock does not produce another directory notification.
        oneShot(TimerMediaRead,75u<<mediaReadAttempts);
        mediaReadAttempts=std::min(8u,mediaReadAttempts+1);
    }
}
UINT clockDelay(const SYSTEMTIME &t, bool minutes)
{
    UINT ms = 60000 - t.wSecond * 1000 - t.wMilliseconds;
    if (!minutes)
        ms += ((23 - t.wHour) * 60 + 59 - t.wMinute) * 60000;
    return std::max(1u, ms);
}
void scheduleClock()
{
    setTick(TimerClock, false, 0);
    bool minute = anyVisible("clock") || anyVisible("uptime") || anyVisible("systemArea"), date = anyVisible("date");
    if (!minute && !date)
        return;
    SYSTEMTIME t{};
    GetLocalTime(&t);
    // A visible clock that shows seconds ticks on every second instead of every minute.
    const bool seconds = std::any_of(tiles.begin(), tiles.end(), [](auto &tile) {
        return tile->visible && tile->w.type == "clock" && tile->w.clockSeconds; });
    setTick(TimerClock, true, seconds ? std::max(1u, UINT(1000 - t.wMilliseconds)) : clockDelay(t, minute));
}
void barChildrenChanged(HWND tile); // bar_accessibility.hpp: tell screen readers the items changed
void refreshTrayIcons()
{
    if(trayIcons.refresh(trayIconPixels)){
        markType("tray","tray icons");
        for(auto &t:tiles)if(t->hwnd && (t->w.type=="tray" || t->w.type=="systemArea"))barChildrenChanged(t->hwnd);
    }
}
bool galleryMode = false;
SYSTEMTIME widgetTime()
{
    SYSTEMTIME now{};
    if (galleryMode) return SYSTEMTIME{2026, 11, 6, 21, 9, 41, 0, 0};
    GetLocalTime(&now);
    return now;
}
LPCWSTR widgetLocale() { return galleryMode ? L"en-GB" : LOCALE_NAME_USER_DEFAULT; }
std::wstring clockText(bool date,const std::string &format={},bool seconds=false)
{
    SYSTEMTIME t = widgetTime();
    wchar_t txt[256]{};
    if(date){
        if(format=="iso"){
            swprintf(txt,std::size(txt),L"%04u-%02u-%02u",unsigned(t.wYear),unsigned(t.wMonth),unsigned(t.wDay));
        }else if(format=="weekday"){
            GetDateFormatEx(widgetLocale(),0,&t,L"dddd",txt,std::size(txt),nullptr);
        }else GetDateFormatEx(widgetLocale(),format=="long"?DATE_LONGDATE:DATE_SHORTDATE,&t,nullptr,txt,std::size(txt),nullptr);
        return txt;
    }
    if(format!="12h" && format!="24h"){
        GetTimeFormatEx(widgetLocale(),seconds?0:TIME_NOSECONDS,&t,nullptr,txt,std::size(txt));
        return txt;
    }
    const bool twelve=format=="12h";
    wchar_t separator[16]{};
    if(!GetLocaleInfoEx(widgetLocale(),LOCALE_STIME,separator,std::size(separator)))separator[0]=L':';
    unsigned hour=twelve?(t.wHour%12?t.wHour%12:12):t.wHour;
    if(seconds)
        swprintf(txt,std::size(txt),twelve?L"%u%ls%02u%ls%02u":L"%02u%ls%02u%ls%02u",hour,separator,unsigned(t.wMinute),separator,unsigned(t.wSecond));
    else swprintf(txt,std::size(txt),twelve?L"%u%ls%02u":L"%02u%ls%02u",hour,separator,unsigned(t.wMinute));
    if(!twelve)return txt;
    wchar_t marker[64]{},prefix[4]{};
    GetLocaleInfoEx(widgetLocale(),t.wHour<12?LOCALE_S1159:LOCALE_S2359,marker,std::size(marker));
    GetLocaleInfoEx(widgetLocale(),LOCALE_ITIMEMARKPOSN,prefix,std::size(prefix));
    std::wstring period=*marker?marker:t.wHour<12?L"AM":L"PM";
    return *prefix==L'1'?period+L" "+txt:std::wstring(txt)+L" "+period;
}
void applyTaskSnapshot(std::vector<Task> observed, HWND foreground)
{
    auto next=orderedTaskSnapshot(tasks,std::move(observed));
    std::map<HWND,const Task*> previous;
    for (const auto &t:tasks) previous.emplace(t.handle,&t);
    std::set<HMONITOR> changed;
    for (const auto &t:next)
    {
        auto old=previous.find(t.handle);
        if (old==previous.end()) changed.insert(t.monitor);
        else
        {
            const Task &was=*old->second;
            if (t.monitor!=was.monitor || t.path!=was.path || t.processId!=was.processId ||
                t.title!=was.title || t.minimized!=was.minimized)
            {
                changed.insert(t.monitor);
                changed.insert(was.monitor);
            }
            previous.erase(old);
        }
        if (foreground!=lastApp && (t.handle==foreground || t.handle==lastApp)) changed.insert(t.monitor);
    }
    for (const auto &removed:previous) changed.insert(removed.second->monitor);
    lastApp=foreground;
    if (changed.empty()) return;
    // A taskbar can show several displays' windows, so compare what each one actually shows.
    std::vector<std::pair<Tile*,bool>> affected;
    for (const auto &tile:tiles)
        if (tile->w.type=="tasks" && tile->screen<monitors.size())
        {
            const auto shown=taskDisplays(current,monitors,tile->w,int(tile->screen));
            if (std::none_of(changed.begin(),changed.end(),[&](HMONITOR m){return shown.count(m)!=0;}))continue;
            affected.push_back({tile.get(),grouped(tasks,shown).size()!=grouped(next,shown).size()});
        }
    tasks.swap(next);
    for (auto &entry:affected)
    {
        if (entry.second) queueContentSize(*entry.first);
        clearTaskHints(entry.first->hwnd);
        invalidate(*entry.first,"task windows");
        barChildrenChanged(entry.first->hwnd);
    }
}
void refreshTasks()
{
    TaskScan scan(tasks);
    if (!EnumWindows(collectTask,reinterpret_cast<LPARAM>(&scan))) return;
    auto &list=scan.windows;
    auto active=foregroundApp();
    while (active && std::none_of(list.begin(),list.end(),[&](const Task &t){return t.handle==active;}))
        active=GetWindow(active,GW_OWNER);
    applyTaskSnapshot(std::move(list), active);
}
bool updateForegroundWindow(HWND window)
{
    DWORD pid=0;
    if(window && !GetWindowThreadProcessId(window,&pid))window=nullptr;
    std::wstring title=window?wintext(window):L"";
    if(window==foregroundWindow.handle && pid==foregroundWindow.processId && title==foregroundWindow.title)return false;
    if(!window)foregroundWindow={};
    else
    {
        if(pid!=foregroundWindow.processId){
            auto process=taskProcess(pid);
            foregroundWindow.path=std::move(process.path);
            foregroundWindow.processStart=process.started;
        }
        foregroundWindow.handle=window;
        foregroundWindow.processId=pid;
        foregroundWindow.title=std::move(title);
    }
    markType("activeWindow","foreground window");
    return true;
}
// Desktop Studio's own surfaces are never "the active app": Start, the control center and the tray
// overflow (Panels.exe), the island and wallpaper hosts, the runtime's bars, and Studio's drop ghost
// and other tool windows. While one of them has the foreground, the Active window widget keeps
// showing the app the person was using. Studio's main editor window is a real app and still counts.
bool desktopStudioSurface(HWND window,DWORD pid)
{
    if(!window || !pid)return false;
    if(pid==GetCurrentProcessId())return true;
    std::wstring image;
    if(HANDLE process=OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION,FALSE,pid)){
        wchar_t path[MAX_PATH*2];DWORD size=DWORD(std::size(path));
        if(QueryFullProcessImageNameW(process,0,path,&size))image.assign(path,size);
        CloseHandle(process);
    }
    // QML shells (qml_host.hpp): bin\qt\QmlHostCore.exe draws bars and panels, like Panels.exe.
    if(!image.empty() && _wcsicmp(image.c_str(),join(join(binDir(),L"qt"),L"QmlHostCore.exe").c_str())==0)return true;
    if(image.empty() || _wcsicmp(dirname(image).c_str(),binDir().c_str())!=0)return false;
    const auto name=filebase(image);
    if(_wcsicmp(name.c_str(),L"Panels.exe")==0 || _wcsicmp(name.c_str(),L"Runtime.exe")==0)return true;
    const auto ex=GetWindowLongPtrW(window,GWL_EXSTYLE);
    return (ex&(WS_EX_TOOLWINDOW|WS_EX_NOACTIVATE))!=0 || (!(ex&WS_EX_APPWINDOW) && GetWindow(window,GW_OWNER));
}
void syncForegroundWindow()
{
    HWND window=GetForegroundWindow();
    DWORD pid=0;
    if(window)GetWindowThreadProcessId(window,&pid);
    if(pid==GetCurrentProcessId() || desktopStudioSurface(window,pid))return;
    updateForegroundWindow(window && foreignWindow(window)?window:nullptr);
}
inline bool meltCompact(const Widget &w,float width,float height);
#include "content_resize.hpp"
#include "core_grid.hpp"
const RECT &readoutFrame(const Tile &t)
{
    return t.pressed && t.dragged && t.resizeAxes?t.dragPreview:t.rect;
}
ResizeCardBody readoutBody(const Tile &t,const RECT &frame)
{
    if(t.screen>=monitors.size() || IsRectEmpty(&frame))
        return resizeCardBody(current,t.w,t.w.w,t.w.h,96);
    const auto dpi=monitors[t.screen].dpi;
    auto body=measuredCardBody(current,t.w,widthOf(frame)*96.f/dpi,heightOf(frame)*96.f/dpi,dpi);
    if(t.expandedDetail && body.h>64)body.compact=false;
    return body;
}
ResizeCardBody readoutBody(const Tile &t){return readoutBody(t,readoutFrame(t));}
int visibleCardHeight(const Tile &t)
{
    if (edgeWidget(t.w) && t.w.fitHeight && !t.expandedDetail) return 36;
    if (t.screen>=monitors.size()) return t.w.h;
    auto dpi=monitors[t.screen].dpi;
    const RECT &frame=readoutFrame(t);
    float w=widthOf(frame)*96.f/dpi,h=heightOf(frame)*96.f/dpi;
    EdgeShape shape(itemFace(current,t.w),w,h,float(tileTheme(t.w).radius),
                    surfaceEdgeStyle(current,t.w.surface)=="melt");
    if(shape.vertical())h-=2*shape.shoulder;else w-=2*shape.shoulder;
    if(!t.expandedDetail && meltItem(current,t.w) && meltCompact(t.w,w,h))return std::min(46,int(h));
    return int(h);
}
// The island grows out of the top bar on the primary display. Defined after the tiles.
std::wstring islandAnchorArgs();
int trayIconDip(const Tile &tile);
#include "island_host.hpp"
#include "wallpaper_host.hpp"
#include "lid_fold_host.hpp"
// The fans a Fans widget shows: its chosen fans, or the defaults (CPU and GPU on a desktop, every
// fan on a laptop). Samples and checks show two laptop fans.
std::vector<fans::Fan> fansFor(const Widget &w)
{
    if(galleryMode){
        std::vector<fans::Fan> sample(2);
        sample[0].id="sample:cpu";sample[0].source="sample";sample[0].role="cpu";sample[0].rpm=2350;sample[0].percent=52;
        sample[1].id="sample:gpu";sample[1].source="sample";sample[1].role="gpu";sample[1].rpm=2100;sample[1].percent=46;
        fans::assignLabels(sample);
        auto chosen=fans::shownFans(sample,w.fansShown,w.fansChosen,true);
        return chosen.empty() && w.fansChosen && !w.fansShown.empty()?sample:chosen;
    }
    return fans::shownFans(fanState.fans,w.fansShown,w.fansChosen,fanState.laptop);
}
// A fan's drawn rotation: its live phase while the widget animates, otherwise upright and still.
double fanPhaseFor(const Tile &t,const fans::Fan &f)
{
    if(!galleryMode && !allowsWidgetAnimation(t))return 0;
    auto it=fanPhases.find(f.id);
    return it==fanPhases.end()?0:it->second;
}
double fanBlurFor(const Tile &t,const fans::Fan &f)
{
    if(!galleryMode && !allowsWidgetAnimation(t))return 0;
    return fans::blurAmount(fans::motionRpm(f));
}
bool fanTileSpins(const Tile &t)
{
    if(!t.visible || t.w.type!="fans" || !allowsWidgetAnimation(t))return false;
    for(const auto &f:fansFor(t.w))if(fans::motionRpm(f)>0)return true;
    return false;
}
// Frames at ~30 fps only while a visible Fans widget may animate and one of its fans turns:
// hidden, covered by a fullscreen app, locked, Animate off or Windows animations off all stop it.
void updateFanFrames()
{
    bool want=false;
    if(!galleryMode && !harness && !locked && !screenOff)
        for(auto &t:tiles)if(fanTileSpins(*t)){want=true;break;}
    if(want && !timers[TimerFanFrames])fanFrameAt=preciseMs();
    setTick(TimerFanFrames,want,33);
}
bool needsAlbumArtwork(const Tile &t)
{
    return t.visible && t.screen<monitors.size() && (readoutDemand(t.w,readoutBody(t),0)&AlbumArt);
}
// QML shells' exclusive mode (qml_exclusive.hpp, included after qml_host.hpp).
struct QmlNativeOsd { bool volume=false, brightness=false; };
bool qmlExclusiveLayout(const Value &doc);
QmlNativeOsd qmlNativeOsd(const Value &doc, bool screenReader);
void adjustDemand(bool newlyExposedHardware=false)
{
    std::set<std::string> kinds;
    std::set<std::string> addonIds;
    bool viz = false, media = false, lyrics = false, audio = false, artwork=false, history=false;
    bool adaptersKnown=sensors.has("gpu");
    for (auto &t : tiles)
    {
        if (!t->visible)
            continue;
        auto &type = t->w.type;
        auto body=readoutBody(*t);
        if(!adaptersKnown && type=="system" && systemLineCapacity(body)>0){
            // The display-list length determines which optional rows need live counters.
            sensors.adapters();
            adaptersKnown=true;
        }
        unsigned detail=readoutDemand(t->w,body,int(sensors.gpu.size()));
        auto requested=readoutSensors(t->w,detail);
        kinds.insert(requested.begin(), requested.end());
        history|=(detail&CpuHistory)!=0;
        artwork|=(detail&AlbumArt)!=0;
        viz |= type == "visualizer";
        media |= type == "nowPlaying" || type == "mediaProgress";
        lyrics |= type == "lyrics";
        audio |= type == "volume" || type == "systemArea" ||
                 std::find(t->w.parts.begin(),t->w.parts.end(),"volume")!=t->w.parts.end();
        if (type == "addon" && !t->w.addonId.empty())
            addonIds.insert(t->w.addonId);
    }
    sensors.keepHistory=history;
    const auto previousSamples=sensors.samples;
    sensors.configure(kinds);
    // configure() takes an initial sample when counters change. When another
    // monitor already consumes them, queue one refresh after the cached paint.
    if(!sensors.active() || sensors.samples!=previousSamples)setTick(TimerHardwareWake,false,0);
    else if(newlyExposedHardware)oneShot(TimerHardwareWake,USER_TIMER_MINIMUM);
    setTick(TimerSample, sensors.active(), 1000);
    if(!harness)brightness.enable(anyVisible("brightness"),control);
    {
        const auto &start=current.doc.get("shellPanels").get("start");
        // Win+A opens Desktop Studio's control center unless switched off under Panels.
        const auto &controlPanel=current.doc.get("shellPanels").get("control");
        startKey.enable(!harness && !preview && !locked && start.get("host").str()=="studio" && start.get("windowsKey").flag(true),
                        !harness && !preview && !locked && controlPanel.get("hotkey").flag(true),control);
        // With the Dynamic Island showing volume or brightness, Windows' own pop-ups stay hidden.
        // A screen reader announces Windows' own volume and brightness pop-ups; the island's are
        // unreadable to it, so with one running Windows keeps its pop-ups (re-checked on WM_SETTINGCHANGE).
        BOOL screenReader=FALSE;
        SystemParametersInfoW(SPI_GETSCREENREADER,0,&screenReader,0);
        // Also while a QML shell replaces the layout: it shows its own pop-ups (qml_exclusive.hpp).
        const auto nativeOsd=qmlNativeOsd(current.doc,screenReader!=FALSE);
        const bool replace=!harness && !preview && !locked;
        const bool hideBrightness=replace && nativeOsd.brightness;
        if(hideBrightness && !brightnessNotify)brightnessNotify=RegisterPowerSettingNotification(control,&CurrentMonitorBrightness,DEVICE_NOTIFY_WINDOW_HANDLE);
        if(!hideBrightness && brightnessNotify){UnregisterPowerSettingNotification(brightnessNotify);brightnessNotify=nullptr;}
        osdGuard.enable(replace && nativeOsd.volume,hideBrightness,control,join(home,L"osd.log"));
        // The endpoint watcher also runs for the island's volume, not only for a volume widget.
        volume.enable(audio || osdGuard.watchingVolume(), control);
        if(!harness && !preview)showDesktopGuard.start(control);
        // Live-Blur follows windows behind the bars only while some surface uses it.
        if(!harness && !preview && !locked && !screenOff && LiveBlur::anyActive())liveBackdropWatch.start(control);
        else liveBackdropWatch.stop();
        // Keep Studio's Start menu built and hidden so the first press opens it instantly.
        // A second launch finds the ready window and exits at once, so this runs once per change.
        static auto closeResidentPanel=[](const wchar_t *suffix){
            static const UINT closeMsg=RegisterWindowMessageW(L"DesktopStudio.ClosePanel.1");
            if(!closeMsg)return;
            struct Ctx{std::wstring suffix;std::wstring panelsExe;UINT msg;} ctx{suffix,join(binDir(),L"Panels.exe"),closeMsg};
            EnumWindows([](HWND w,LPARAM lp)->BOOL{
                const auto *c=reinterpret_cast<const Ctx*>(lp);
                wchar_t title[256]{};
                if(!GetWindowTextW(w,title,256))return TRUE;
                std::wstring t=title;
                if(t.rfind(L"Desktop Studio \x00B7 ",0)!=0 || t.size()<=c->suffix.size() ||
                   t.compare(t.size()-c->suffix.size(),c->suffix.size(),c->suffix)!=0)return TRUE;
                DWORD pid=0;GetWindowThreadProcessId(w,&pid);
                if(HANDLE p=OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION,FALSE,pid)){
                    wchar_t img[MAX_PATH*2]{};DWORD sz=MAX_PATH*2;
                    bool same=QueryFullProcessImageNameW(p,0,img,&sz) && _wcsicmp(img,c->panelsExe.c_str())==0;
                    CloseHandle(p);
                    if(same)PostMessageW(w,c->msg,0,0);
                }
                return TRUE;
            },reinterpret_cast<LPARAM>(&ctx));
        };
        static bool startReady=false;
        const bool wantReady=!harness && !preview && !locked && start.get("host").str()=="studio" && start.get("keepReady").flag(true);
        if(wantReady && !startReady)
            launchExe(join(binDir(),L"Panels.exe"),L"--panel start --profile "+quote(layoutFile)+L" --parent "+std::to_wstring(GetCurrentProcessId())+L" --preload");
        else if(!wantReady && startReady)
            closeResidentPanel(L".start");
        startReady=wantReady;
        // The tray overflow is kept ready the same way, sized to the bar's icons.
        static bool trayReady=false;
        const Tile *trayTile=nullptr;
        for(auto &t:tiles)if(trayHost(t->w) && t->visible && !IsRectEmpty(&t->rect)){trayTile=t.get();break;}
        // The control center behind the System area opens instantly the same way.
        static bool controlReady=false;
        // Kept ready whenever it can be opened: Win+A or any status icon.
        const bool wantControl=!harness && !preview && !locked && !qmlExclusiveLayout(current.doc);
        if(wantControl && !controlReady)
            launchExe(join(binDir(),L"Panels.exe"),L"--panel control --profile "+quote(layoutFile)+L" --parent "+
                      std::to_wstring(GetCurrentProcessId())+L" --preload");
        else if(!wantControl && controlReady)
            closeResidentPanel(L".control");
        controlReady=wantControl;
        const bool wantTray=!harness && !preview && !locked && trayTile;
        if(wantTray && !trayReady)
            launchExe(join(binDir(),L"Panels.exe"),L"--panel tray --profile "+quote(layoutFile)+L" --parent "+
                      std::to_wstring(GetCurrentProcessId())+L" --preload --icon "+std::to_wstring(trayIconDip(*trayTile)));
        else if(!wantTray && trayReady)
            closeResidentPanel(L".tray");
        trayReady=wantTray;
    }
    int fps = std::clamp(current.doc.get("visualizerFps").integer(30), 1, 60);
    bool shellLyrics = taskbarConsumer && !locked && !screenOff;
    int inspector = locked || screenOff ? 0 : editorPlaybackDemand;
    // QML shells reading the audio feed (readMediaConsumers); the runtime's own spectrum tick
    // below still follows only its own visualizer widgets.
    bool consumerViz = false, consumerMedia = false;
    if (!locked && !screenOff)
        for (auto &[pid, c] : mediaConsumers)
            if (c.proc && WaitForSingleObject(c.proc, 0) == WAIT_TIMEOUT)
            {
                consumerViz |= c.viz;
                consumerMedia |= c.media;
            }
    helpers.demand(media || shellLyrics || inspector>0 || consumerMedia, lyrics || shellLyrics || inspector==2, viz || consumerViz, fps, addonIds, current.doc,artwork);
    if (videoMs != 1000 / fps)
        setTick(TimerSpectrum, false, 0);
    videoMs = 1000 / fps;
    setTick(TimerSpectrum, viz && helpers.media.hProcess, videoMs);
    setTick(TimerHelpers, helpers.retryNeeded(),
            helpers.mediaDemandFailures ? (200u << (helpers.mediaDemandFailures - 1)) :
                2000u << std::min(3u, std::max(helpers.mediaRestarts, helpers.addonRestarts)));
    scheduleClock();
    // Tray snapshots change rarely; a slow poll catches apps starting and exiting.
    const bool trayWanted=!galleryMode && !harness && !locked && !screenOff && (anyVisible("tray") || anyVisible("systemArea"));
    if(trayWanted && !timers[TimerTray])PostMessageW(control,TrayIconsRefresh,0,0);
    setTick(TimerTray,trayWanted,4000);
    // The battery driver is sampled only while a Battery drain widget is visible.
    const bool rateWanted=!galleryMode && !harness && !locked && !screenOff && anyVisible("batteryRate");
    if(rateWanted && !timers[TimerBatteryRate])batteryRate.sample();
    setTick(TimerBatteryRate,rateWanted,3000);
    // Progress bars move twice a second while something plays.
    setTick(TimerMediaProgress,!galleryMode && !harness && !locked && !screenOff &&
            (anyVisible("mediaProgress") || anyVisible("nowPlaying")),500);
    {
        const bool live=!galleryMode && !harness && !locked && !screenOff;
        const bool wantBt=live && (anyVisible("bluetooth") || anyVisible("systemArea"));
        const bool wantWifi=live && (anyVisible("wifi") || anyVisible("systemArea"));
        const bool wantMic=live && (anyVisible("microphone") || anyVisible("systemArea"));
        if((wantBt || wantWifi || wantMic) && !timers[TimerConnectivity])connectivity.sample(wantBt,wantWifi,wantMic);
        setTick(TimerConnectivity,wantBt || wantWifi || wantMic,4000);
        // Local readouts are event driven; only Storage keeps a slow five-minute refresh.
        if(live && anyVisible("vpn")){
            if(!vpnWatch.watching())vpnWatch.start(control,VpnChanged);
            if(!mullvadWatch.active())mullvadWatch.start(control,VpnChanged);
            refreshVpn();
        }else{vpnWatch.stop();mullvadWatch.stop();}
        if(live && anyVisible("privacy")){
            if(!privacyWatch.active()){privacyWatch.start();markType("privacy","privacy watch");}
        }else privacyWatch.stop();
        const bool wantKeys=live && anyVisible("lockKeys");
        keyboardInputSink(wantKeys);
        if(wantKeys)refreshKeyboard();
        const bool wantDrives=live && anyVisible("storage");
        if(wantDrives && !timers[TimerStorage])refreshDrives();
        setTick(TimerStorage,wantDrives,5u*60*1000);
        // Fans: sampled every 1.5 s on the monitor thread only while one shows.
        const bool wantFans=live && anyVisible("fans");
        if(wantFans && !fanMonitor.running()){fanMonitor.start(control,FansChanged);fanState=fanMonitor.latest();}
        else if(!wantFans && fanMonitor.running())fanMonitor.stop();
        updateFanFrames();
    }
}
struct ZEntry
{
    HWND window;
    RECT opaque{};
    bool squareCorners=false;
};
bool opaqueWindowSurface(HWND window)
{
    const auto style=GetWindowLongPtrW(window,GWL_EXSTYLE);
    if(style & (WS_EX_TRANSPARENT | WS_EX_NOREDIRECTIONBITMAP))return false;
    if(!(style & WS_EX_LAYERED))return true;
    // A global alpha of 255 covers what is behind it. Per-pixel and color-keyed
    // surfaces can have holes and cannot prove that the widget is covered.
    DWORD flags=0;BYTE alpha=0;COLORREF key=0;
    return GetLayeredWindowAttributes(window,&key,&alpha,&flags) && flags==LWA_ALPHA && alpha==255;
}
ZEntry windowCoverage(HWND window)
{
    ZEntry entry{window,{}};
    if (!opaqueWindowSurface(window))return entry;
    RECT rect = bounds(window);
    HRGN region = CreateRectRgn(0, 0, 0, 0);
    const int shape = GetWindowRgn(window, region);
    if (shape == SIMPLEREGION)
    {
        RECT local{}, origin{};
        GetRgnBox(region, &local);
        GetWindowRect(window, &origin);
        OffsetRect(&local, origin.left, origin.top);
        IntersectRect(&rect, &rect, &local);
    }
    DeleteObject(region);
    entry.squareCorners=IsZoomed(window) || shape==SIMPLEREGION;
    if (shape != NULLREGION && shape != COMPLEXREGION && widthOf(rect) > 0 && heightOf(rect) > 0)
        entry.opaque = rect;
    return entry;
}
BOOL CALLBACK captureZOrder(HWND window, LPARAM argument)
{
    auto &order=*reinterpret_cast<std::vector<ZEntry> *>(argument);
    order.push_back(foreignWindow(window)?windowCoverage(window):ZEntry{window,{}});
    return TRUE;
}
bool obscuredByWindows(const Tile &tile, const std::vector<ZEntry> &order)
{
    // Win+D can raise Explorer's entire desktop layer. Ignore windows behind its parent.
    HWND boundary = GetAncestor(tile.hwnd, GA_ROOT);
    std::vector<RECT> covers;
    for (const auto &entry : order)
    {
        if (entry.window == boundary)
            return fullyCovered(tile.rect, covers);
        RECT clipped{};
        if (!IntersectRect(&clipped, &entry.opaque, &tile.rect))
            continue;
        if(entry.squareCorners){
            covers.push_back(clipped);
            continue;
        }
        RECT vertical = entry.opaque, horizontal = entry.opaque;
        vertical.left += 6;
        vertical.right -= 6;
        horizontal.top += 6;
        horizontal.bottom -= 6;
        if (widthOf(vertical) > 0)
            covers.push_back(vertical);
        if (heightOf(horizontal) > 0)
            covers.push_back(horizontal);
    }
    return false;
}
RECT fullscreenRect(HWND f)
{
    if (!f)
        return {};
    auto r = windowCoverage(f).opaque;
    if(IsRectEmpty(&r))return {};
    auto m = MonitorFromWindow(f, MONITOR_DEFAULTTONULL);
    MONITORINFO mi{sizeof(mi)};
    if (!m || !GetMonitorInfoW(m, &mi))
        return {};
    auto a = mi.rcMonitor;
    if (r.left <= a.left + 1 && r.right >= a.right - 1 && r.top <= a.top + 1 && r.bottom >= a.bottom - 1)
        return r;
    return {};
}
std::vector<RECT> fullscreenOcclusionRects(const std::vector<ZEntry> &order)
{
    std::vector<RECT> rects;
    if (auto fg = fullscreenRect(foregroundApp()); !IsRectEmpty(&fg))
        rects.push_back(fg);
    for (const auto &entry : order)
    {
        if (IsRectEmpty(&entry.opaque))
            continue;
        auto m = MonitorFromWindow(entry.window, MONITOR_DEFAULTTONULL);
        MONITORINFO mi{sizeof(mi)};
        if (!m || !GetMonitorInfoW(m, &mi))
            continue;
        const auto &a = mi.rcMonitor;
        const auto &r = entry.opaque;
        if (r.left > a.left + 1 || r.right < a.right - 1 || r.top > a.top + 1 || r.bottom < a.bottom - 1)
            continue;
        // A non-foreground maximized window with a title bar is a regular maximized app, not fullscreen.
        if (IsZoomed(entry.window) && (GetWindowLongPtrW(entry.window, GWL_STYLE) & WS_CAPTION) == WS_CAPTION)
            continue;
        rects.push_back(r);
    }
    return rects;
}
bool coveredByFullscreen(RECT rect, const std::vector<RECT> &fullRects)
{
    for (const auto &full : fullRects)
    {
        RECT overlap{};
        if (IntersectRect(&overlap, &rect, &full) && EqualRect(&overlap, &rect))
            return true;
    }
    return false;
}
// A hover highlight must never outlive the pointer. WM_MOUSELEAVE is lost when a press captured
// the mouse and Start, Search or a panel opened on top of the item (the glow then showed through
// Start's acrylic), so whenever the foreground changes every lit tile checks where the pointer is.
uint64_t staleHoversCleared = 0;
void clearStaleHover(bool evenInHarness=false)
{
    if(harness && !evenInHarness)return;
    POINT cursor{};
    const bool known=GetCursorPos(&cursor)!=FALSE;
    HWND under=known?GetAncestor(WindowFromPoint(cursor),GA_ROOT):nullptr;
    for(auto &t:tiles){
        if(!t->hwnd || t->pressed || !(t->hover || t->glow>0 || t->targetGlow>0 || t->hoveredTaskCell>=0))continue;
        const bool over=known && under==GetAncestor(t->hwnd,GA_ROOT) && PtInRect(&t->rect,cursor);
        if(over)continue;
        staleHoversCleared++;
        SendMessageW(t->hwnd,WM_MOUSELEAVE,0,0);
        // Without the hover, fade straight to rest: the tile may be covered and never repaint its timer.
        if(t->glow!=t->targetGlow || t->glow>0){
            KillTimer(t->hwnd,1);
            t->glow=t->targetGlow=0;
            t->layer.fade(compositor,0,0,false);
            invalidate(*t,"stale hover cleared");
        }
    }
}
void updateHardwareReadouts();
void visibility()
{
    bool changed = false, mediaExposed = false, hardwareExposed=false;
    std::vector<ZEntry> windowOrder;
    std::vector<RECT> fullRects;
    if (!locked && !screenOff)
    {
        EnumWindows(captureZOrder, reinterpret_cast<LPARAM>(&windowOrder));
        fullRects = fullscreenOcclusionRects(windowOrder);
    }
    for(auto &[screen,back]:dockBackings)
    {
        bool show=!locked && !screenOff && !coveredByFullscreen(back->rect,fullRects);
        if(show!=back->visible){
            back->visible=show;
            SetWindowPos(back->hwnd,nullptr,0,0,0,0,SWP_NOZORDER|SWP_NOACTIVATE|SWP_NOMOVE|SWP_NOSIZE|
                         (show?SWP_SHOWWINDOW:SWP_HIDEWINDOW));
            if(show)InvalidateRect(back->hwnd,nullptr,FALSE);
        }
    }
    for (auto &t : tiles)
    {
        if (!t->hwnd)
            continue;
        bool inhibited = locked || screenOff;
        if (t->pressed)
        {
            if (!inhibited)
                continue;
            cancelPointer(*t);
        }
        bool edge = edgeWidget(t->w);
        bool fullOn = coveredByFullscreen(t->rect, fullRects);
        // Bars are part of the shell: a cloak from Show desktop is undone by keepSurfaces, not obeyed.
        const bool shell = edge || t->w.surface == "pinned";
        bool present = !inhibited && !(edge && fullOn) && (shell || !cloaked(t->hwnd));
        if (present != bool(IsWindowVisible(t->hwnd)) && (edge || inhibited || !cloaked(t->hwnd)))
            ShowWindow(t->hwnd, present ? SW_SHOWNOACTIVATE : SW_HIDE);
        bool visible = present && IsWindowVisible(t->hwnd);
        if (visible)
        {
            visible = !obscuredByWindows(*t, windowOrder);
        }
        if (visible != t->visible)
        {
            changed = true;
            t->visible = visible;
            if (visible)
            {
                hardwareExposed |= !neededSensors(widgetKinds(t->w)).empty();
                mediaExposed |= t->w.type=="nowPlaying" || t->w.type=="lyrics";
                if(t->w.type=="lyrics")t->lyricMotion.observe(helpers.mediaState,false,GetTickCount64());
                queueContentSize(*t);
                invalidate(*t, "became visible");
                if(t->redraws)UpdateWindow(t->hwnd); // Submit the cached frame before reopening providers.
            }
            else
            {
                t->hover = false;
                if(t->w.id==expandedWidget && (locked || screenOff || !noteIsEditing(expandedWidget)))
                    targetHoverExpansion("",false);
                else if(expandedWidget.empty() && !hoverRects.empty())targetHoverExpansion("",false);
                if(t->w.type=="lyrics"){KillTimer(t->hwnd,LyricFrame);KillTimer(t->hwnd,WordFrame);t->lyricMotion={};t->readingScroll={};}
                t->glow = t->targetGlow = 0;
                t->layer.fade(compositor, 0, 0, false);
                KillTimer(t->hwnd, 1);
            }
        }
    }
    if (changed){
        const auto previousSamples=sensors.samples;
        adjustDemand(hardwareExposed);
        if(hardwareExposed && sensors.samples!=previousSamples)updateHardwareReadouts();
    }
    if (mediaExposed)
        refreshMediaState();
    if (anyVisible("tasks"))
        refreshTasks();
    if (anyVisible("activeWindow"))
        syncForegroundWindow();
    clearStaleHover();
}
void dropEdges()
{
    for (HWND w : edges)
    {
        APPBARDATA d{sizeof(d)};
        d.hWnd = w;
        SHAppBarMessage(ABM_REMOVE, &d);
        DestroyWindow(w);
    }
    edges.clear();
    reserved.clear();
}

void setBandDepth(APPBARDATA &d, int depth)
{
    switch (d.uEdge)
    {
    case ABE_TOP:
        d.rc.bottom = d.rc.top + depth;
        break;
    case ABE_BOTTOM:
        d.rc.top = d.rc.bottom - depth;
        break;
    case ABE_LEFT:
        d.rc.right = d.rc.left + depth;
        break;
    case ABE_RIGHT:
        d.rc.left = d.rc.right - depth;
        break;
    }
}
void setQueriedBandDepth(APPBARDATA &band,const Profile &profile,const Display &display,
                         const std::string &surface,int visualDepth)
{
    int alreadyReserved=autoHidePaintExtension(profile,display,surface,band.rc);
    setBandDepth(band,std::max(display.nativeTaskbarOwned ? 0 : 1,visualDepth-alreadyReserved));
}
void createEdges()
{
    if (preview || !current.reserve)
        return;
    for (int mi = 0; mi < int(monitors.size()); mi++)
        for (auto surface : {"top", "dock"})
        {
            int depth = edgeBandSize(current,mi,monitors[mi],surface);
            if (!depth)
                continue;
            auto &m = monitors[mi];
            auto host =
                CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE | WS_EX_TRANSPARENT | WS_EX_LAYERED,
                                EdgeClass, L"", WS_POPUP, 0, 0, 0, 0, nullptr, nullptr, instance, nullptr);
            if (!host)
                continue;
            SetLayeredWindowAttributes(host, 0, 0, LWA_ALPHA);
            APPBARDATA d{sizeof(d)};
            d.hWnd = host;
            d.uCallbackMessage = AppbarEvent;
            if (!SHAppBarMessage(ABM_NEW, &d))
            {
                DestroyWindow(host);
                continue;
            }
            d.uEdge = surfaceSide(current,surface);
            d.rc = m.monitor;
            setBandDepth(d, depth);
            SHAppBarMessage(ABM_QUERYPOS, &d);
            setQueriedBandDepth(d,current,m,surface,depth);
            SHAppBarMessage(ABM_SETPOS, &d);
            const auto &base = IsRectEmpty(&m.sizingWork) ? m.work : m.sizingWork;
            SetPropW(host,L"DesktopStudio.WorkWidth",reinterpret_cast<HANDLE>(INT_PTR(widthOf(base))));
            SetPropW(host,L"DesktopStudio.WorkHeight",reinterpret_cast<HANDLE>(INT_PTR(heightOf(base))));
            SetPropW(host,L"DesktopStudio.WorkInsetLeft",reinterpret_cast<HANDLE>(INT_PTR(1+base.left-m.monitor.left)));
            SetPropW(host,L"DesktopStudio.WorkInsetTop",reinterpret_cast<HANDLE>(INT_PTR(1+base.top-m.monitor.top)));
            SetWindowPos(host, HWND_BOTTOM, d.rc.left, d.rc.top, widthOf(d.rc), heightOf(d.rc),
                         SWP_NOACTIVATE | SWP_SHOWWINDOW);
            reserved[{mi, surface}] = d.rc;
            edges.push_back(host);
        }
}
void freeFonts()
{
    for (auto &i : fonts)
        release(i.second);
    fonts.clear();
}
IDWriteTextFormat *font(const std::wstring &family, float size, bool bold,
                        DWRITE_TEXT_ALIGNMENT alignment = DWRITE_TEXT_ALIGNMENT_LEADING)
{
    auto k = std::make_tuple(family, int(size * 10), bold, alignment);
    auto it = fonts.find(k);
    if (it != fonts.end())
        return it->second;
    IDWriteTextFormat *f = nullptr;
    if (dw &&
        SUCCEEDED(dw->CreateTextFormat(family.c_str(), nullptr,
                                       bold ? DWRITE_FONT_WEIGHT_SEMI_BOLD : DWRITE_FONT_WEIGHT_NORMAL,
                                       DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL, size, L"", &f)))
    {
        f->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
        f->SetTextAlignment(alignment);
        f->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
        DWRITE_TRIMMING trim{DWRITE_TRIMMING_GRANULARITY_CHARACTER, 0, 0};
        IDWriteInlineObject *ell = nullptr;
        if (SUCCEEDED(dw->CreateEllipsisTrimmingSign(f, &ell)))
        {
            f->SetTrimming(&trim, ell);
            ell->Release();
        }
    }
    fonts[k] = f;
    return f;
}
D2D1_COLOR_F rgb(unsigned v)
{
    return D2D1::ColorF(v);
}
unsigned blend(unsigned a, unsigned b, float t)
{
    unsigned z = 0;
    for (unsigned s : {0u, 8u, 16u})
        z |= unsigned(((a >> s) & 255) * (1 - t) + ((b >> s) & 255) * t) << s;
    return z;
}
void textLine(Tile &t, const std::wstring &s, float left, float top, float right, float bottom, float size,
              unsigned color, bool bold = false, DWRITE_TEXT_ALIGNMENT alignment = DWRITE_TEXT_ALIGNMENT_LEADING)
{
    auto f = font(tileTheme(t.w).font, size, bold, alignment);
    if (!f || s.empty() || right <= left || bottom <= top)
        return;
    t.brush->SetColor(rgb(color));
    t.target->DrawText(s.c_str(), UINT32(s.size()), f, D2D1::RectF(left, top, right, bottom), t.brush,
                       D2D1_DRAW_TEXT_OPTIONS_CLIP);
}
// Fixed drives for the Storage widget: a fixed sample in the gallery, else the last reading.
const std::vector<DriveSpace> &shownDrives()
{
    static std::vector<DriveSpace> sample;
    if(galleryMode){
        if(sample.empty()){
            sample.resize(2);
            sample[0].root=L"C:";sample[0].system=true;sample[0].free=128.*(1ull<<30);sample[0].total=476.*(1ull<<30);
            sample[1].root=L"D:";sample[1].label=L"Data";sample[1].free=800.*(1ull<<30);sample[1].total=931.*(1ull<<30);
        }
        return sample;
    }
    if(!fixedDrivesRead){fixedDrives=readFixedDrives();fixedDrivesRead=true;}
    return fixedDrives;
}
struct Content
{
    std::wstring label, main, sub;
    double fraction = NAN;
    // Optional: the accessible name when it should say more than label, main and sub; a click hint
    // ("click to disconnect", also in the tooltip); and the bar's one-line value.
    std::wstring spoken, hint, compact;
};
std::wstring activeApplicationName(const Task &window)
{
    if(window.path.find_first_of(L"/\\")==std::wstring::npos)
        return window.handle?L"Application":L"Desktop";
    auto name=filebase(window.path);
    if(name.size()>4 && !_wcsicmp(name.c_str()+name.size()-4,L".exe"))name.resize(name.size()-4);
    return name.empty()?L"Application":name;
}
bool titleIncludesApp(const std::wstring &title,const std::wstring &app)
{
    if(title.size()<app.size())return false;
    size_t at=title.size()-app.size();
    if(_wcsicmp(title.c_str()+at,app.c_str()))return false;
    if(at==0)return true;
    for(auto sep:{L" - ",L" – ",L" — ",L" · ",L" | "})
        if(at>=3 && title.compare(at-3,3,sep)==0)return true;
    return false;
}
Task widgetIconSource(const Widget &w)
{
    if(w.type=="activeWindow")return foregroundWindow;
    Task launcher{};launcher.path=w.path;return launcher;
}
std::wstring waitingTrackText(const Value &m)
{
    const auto state=m.get("trackState").str();
    const auto status=m.get("status").str();
    if (m.kind==Value::Null && helpers.needMedia && !helpers.media.hProcess && helpers.mediaRestarts>=3)
        return L"Media helper unavailable";
    if (state=="connecting" || m.kind==Value::Null || (state.empty() && status=="Connecting"))
        return L"Connecting to player…";
    if (state=="reading" || (state.empty() && status=="Connected"))
        return L"Reading track…";
    if (state=="empty" || status.empty() || status=="No media session" || status=="Off")
        return L"No active track";
    return wide(status);
}
inline std::wstring compactValue(const Widget &w, const Content &c);
Content content(const Widget &w)
{
    Content c;
    const auto &type = w.type;
    if (type == "clock")
    {
        c.label = L"Time";
        c.main = clockText(false,w.clockFormat,w.clockSeconds);
    }
    else if (type == "date")
    {
        c.label = L"Date";
        c.main = clockText(true,w.dateFormat);
    }
    else if (type == "activeWindow")
    {
        c.label = L"Active window";
        auto app=activeApplicationName(foregroundWindow);
        c.main=w.activeText=="app" || foregroundWindow.title.empty()?app:foregroundWindow.title;
        if(w.activeText=="both" && !titleIncludesApp(c.main,app))c.sub=app;
    }
    else if(type=="note"){
        c.label=L"Sticky note";c.main=w.noteText.empty()?L"Click to write":noteDisplayText(w.noteText.substr(0,w.noteText.find_first_of(L"\r\n")));
    }else if(type=="tray"){c.label=L"Notification area";c.main=L"System tray";}
    else if(type=="systemArea"){
        Widget clock=w;clock.type="clock";
        c.label=L"System area";c.main=content(clock).main;
        c.sub=wifiCaption(galleryMode?WifiStatus{true,true,L"Home network",80}:connectivity.wifi);
    }
    else if(type=="uptime"){
        auto minutes=GetTickCount64()/60000;
        c.label=L"System uptime";
        c.main=(minutes>=1440?std::to_wstring(minutes/1440)+L"d ":L"")+std::to_wstring(minutes/60%24)+L"h "+std::to_wstring(minutes%60)+L"m";
    }
    else if(type=="notifications" || type=="brightness" || type=="startMenu")
    {
        c.label=type=="notifications"?L"Notification center":type=="brightness"?L"Brightness":L"Start menu";
        c.main=type=="notifications"?L"Notifications":type=="brightness"?L"Brightness":L"Start";
        if(type=="brightness" && brightness.value>=0){c.fraction=brightness.value/100.;if(w.brightnessShowPercent)c.main=std::to_wstring(brightness.value)+L"%";}
    }
    else if (type == "launcher")
    {
        c.label = L"Launcher";
        c.main = !w.caption.empty() ? w.caption : w.path.empty() ? L"Start" : filebase(w.path);
    }
    else if (type == "cpu" || type == "cores")
    {
        c.label = type == "cores" ? (w.logical ? L"Logical processors" : L"Physical cores") : L"CPU";
        c.main = number(sensors.cpu) + L"%";
        c.fraction = sensors.cpu / 100.;
        c.sub = type=="cores" && w.logical ? std::to_wstring(sensors.threads.size())+L" logical processors"
                                         : std::to_wstring(sensors.cores.size())+L" cores";
    }
    else if (type == "memory")
    {
        const bool available=w.memoryValue=="available",percent=w.memoryValue=="percent";
        c.label=available?L"Available memory":percent?L"Memory in use":L"Memory";
        if(std::isfinite(sensors.memTotal) && sensors.memTotal>0 && std::isfinite(sensors.mem)){
            const double used=std::clamp(sensors.mem,0.,sensors.memTotal);
            double amount=available?sensors.memTotal-used:used;
            c.fraction=amount/sensors.memTotal;
            c.main=percent?number(100*c.fraction)+L"%":bytes(amount);
            c.sub=percent?bytes(used)+L" / "+bytes(sensors.memTotal):L"of "+bytes(sensors.memTotal);
        }else c.main=L"\u2014";
    }
    else if (type == "system")
    {
        c.label = L"System";
        c.main = L"CPU  " + number(sensors.cpu) + L"%";
        c.sub = L"Memory  " + bytes(sensors.mem) + L" / " + bytes(sensors.memTotal);
        c.fraction = sensors.cpu / 100.;
    }
    else if (type == "network")
    {
        c.label = L"Network";
        auto rate=[&](double n){return w.networkUnits=="bits"?bitRate(n):bytes(n,true);};
        c.main = L"\u2193 " + rate(sensors.down);
        c.sub = L"\u2191 " + rate(sensors.up);
        if(w.networkValue=="send")std::swap(c.main,c.sub);
    }
    else if (type == "disk")
    {
        c.label = L"Disk activity";
        c.main = bytes(sensors.disk, true);
    }
    else if (type == "gpu")
    {
        c.label = L"Graphics";
        if (sensors.gpu.empty())
            c.main = L"Unavailable";
        else
        {
            c.main = number(sensors.gpu[0].load) + L"%  " + sensors.gpu[0].name;
            if(w.gpuShowMemory)c.sub = bytes(sensors.gpu[0].used) + L" / " + bytes(sensors.gpu[0].total);
        }
    }
    else if (type == "battery")
    {
        c.label = L"Battery";
        SYSTEM_POWER_STATUS s{};
        if (GetSystemPowerStatus(&s) && s.BatteryLifePercent <= 100)
        {
            c.main = std::to_wstring(s.BatteryLifePercent) + L"%";
            c.sub = batteryPowerState(s);
            // Optional detail line: Windows' own estimate of the time left, or nothing.
            if (w.batterySubtitle == "none")
                c.sub.clear();
            else if (w.batterySubtitle == "time" && s.ACLineStatus != 1 && s.BatteryLifeTime != DWORD(-1))
            {
                const DWORD minutes = std::max<DWORD>(1, s.BatteryLifeTime / 60);
                c.sub = (minutes >= 60 ? std::to_wstring(minutes / 60) + L" h " : L"") + std::to_wstring(minutes % 60) + L" min left";
            }
            c.fraction = s.BatteryLifePercent / 100.;
        }
        else
            c.main = L"Unavailable";
    }
    else if (type == "bluetooth")
    {
        const auto &b=galleryMode?BluetoothStatus{true,true,{L"Headphones"}}:connectivity.bluetooth;
        c.label = L"Bluetooth";
        c.main = bluetoothCaption(b);
        c.sub = !b.present?L"No adapter or switched off":b.connected.empty()?L"No devices connected":
                std::to_wstring(b.connected.size())+(b.connected.size()==1?L" device connected":L" devices connected");
    }
    else if (type == "wifi")
    {
        const auto &f=galleryMode?WifiStatus{true,true,L"Home network",78}:connectivity.wifi;
        c.label = L"Wi-Fi";
        c.main = wifiCaption(f);
        if(f.signal>=0){c.sub=L"Signal "+std::to_wstring(f.signal)+L"%";c.fraction=f.signal/100.;}
    }
    else if (type == "microphone")
    {
        const auto &m=galleryMode?MicrophoneStatus{true,false,80}:connectivity.microphone;
        c.label = L"Microphone";
        c.main = microphoneCaption(m);
        if(m.level>=0)c.fraction=m.muted?0:m.level/100.;
    }
    else if (type == "vpn")
    {
        VpnStatus sample;sample.state=VpnState::connected;sample.app=L"Mullvad VPN";sample.location=L"Frankfurt, Germany";
        sample.source=L"mullvad";
        const auto &v=galleryMode?sample:vpnWatch.status;
        c.label = L"VPN";
        c.main = vpnCaption(v);
        c.sub = !v.location.empty()?v.location:v.app;
        c.hint = vpnClickHint(v,w.vpnClick);
        if(v.source==L"mullvad")c.spoken = vpnSpokenName(v,c.hint);
        c.compact = vpnCompact(v);
    }
    else if (type == "privacy")
    {
        PrivacyStatus sample;sample.microphone={L"Teams"};
        const auto &p=galleryMode?sample:privacyWatch.status;
        c.label = L"Camera and microphone";
        c.main = privacyCaption(p);
        c.sub = privacyDetail(p);
        c.compact = privacyCompact(p); // "Mic · Teams"
    }
    else if (type == "lockKeys")
    {
        KeyboardStatus sample;sample.num=true;sample.code=L"ENG";sample.tag=L"ENG UK";sample.name=L"English (United Kingdom)";
        sample.layoutName=L"United Kingdom";
        if(!galleryMode && !keyboardStatus.layout)keyboardStatus=readKeyboard();
        const auto &k=galleryMode?sample:keyboardStatus;
        c.label = L"Keyboard";
        c.main = keyboardCaption(k,w.keyboardShow);
        c.sub = keyboardDetail(k);
        c.compact = keyboardCompact(k,w.keyboardShow); // "ENG UK · Caps"
    }
    else if (type == "storage")
    {
        const auto &drives=shownDrives();
        c.label = L"Storage";
        if(drives.empty())c.main=L"No fixed drives";
        else if(w.storageDrive=="all" && drives.size()>1){
            // Every drive together; the tall tile lists them one per row (widget_visuals.hpp).
            double free=0,total=0;
            for(const auto &d:drives){free+=d.free;total+=d.total;}
            c.main = bytes(free)+L" free";
            c.sub = L"of "+bytes(total)+L" · "+std::to_wstring(drives.size())+L" drives";
            c.fraction = total>0?1-free/total:NAN;
        }else{
            // The Windows drive, or the one drive letter chosen.
            const DriveSpace *d=&drives.front();
            if(w.storageDrive.size()==1){
                d=nullptr;
                for(const auto &x:drives)if(!x.root.empty() && towupper(x.root[0])==wchar_t(w.storageDrive[0]))d=&x;
            }
            if(!d){c.main=std::wstring(1,wchar_t(w.storageDrive[0]))+L": not connected";c.fraction=NAN;}
            else{
                c.main = d->root+L" "+bytes(d->free)+L" free";
                c.sub = L"of "+bytes(d->total)+(d->label.empty()?L"":L" · "+d->label);
                c.fraction = d->total>0?1-d->free/d->total:NAN;
            }
        }
    }
    else if (type == "fans")
    {
        c.label = L"Fans";
        const auto shown = fansFor(w);
        const auto separator = fans::thousandsSeparator();
        if (!galleryMode && !fanState.ready)
            c.main = L"Reading fans\u2026";
        else if (shown.empty())
        {
            c.main = fanState.fans.empty() ? L"No fan sensors" : L"No fans chosen";
            c.sub = fanState.fans.empty() ? fans::monitorHint() : L"Choose the fans shown in Studio";
            c.spoken = L"Fans, " + c.main + L". " + c.sub;
        }
        else
        {
            c.main = fans::compactText(shown, separator);
            c.spoken = fans::spokenName(shown, separator);
            if (shown.size() == 1 && std::isfinite(shown[0].percent))
                c.fraction = shown[0].percent / 100.;
        }
    }
    else if (type == "batteryRate")
    {
        // Charge or discharge rate in watts, with the time left to empty or to full.
        c.label = L"Battery drain";
        const auto &b = batteryRate.current;
        auto duration=[](int seconds){
            int minutes=std::max(1,seconds/60);
            return (minutes>=60?std::to_wstring(minutes/60)+L" h ":L"")+std::to_wstring(minutes%60)+L" min";
        };
        auto watts=[](double w){
            wchar_t text[32];swprintf(text,32,L"%ls%.1f W",w<0?L"−":L"+",std::abs(w));return std::wstring(text);
        };
        if(!b.present)c.main=L"No battery";
        else if(!b.known){
            // No rate yet: still say what Windows says about the power state.
            c.main=b.onAc || b.charging?batteryPowerState(b.onAc,b.charging,b.percent):L"Measuring…";
        }
        else if(b.watts<=-.05){
            c.main=watts(b.watts);
            c.sub=b.secondsLeft>0?duration(b.secondsLeft)+L" left":batteryPowerState(b.onAc,b.charging,b.percent);
        }else if(b.watts>=.05 || b.charging){
            // A battery that reports charging is charging, even while the measured rate is a trickle.
            c.main=watts(std::max(0.,b.watts));
            c.sub=b.secondsLeft>0 && b.watts>=.05?L"Full in "+duration(b.secondsLeft):L"Charging";
        }else{
            c.main=L"0.0 W";
            c.sub=b.onAc?batteryPowerState(b.onAc,b.charging,b.percent):L"Idle";
        }
        if(b.percent>=0)c.fraction=b.percent/100.;
    }
    else if (type == "volume")
    {
        c.label = L"Volume";
        c.main = volume.get();
        c.sub = L"Scroll to adjust";
    }
    else if (type == "lyrics")
    {
        const auto &m = helpers.mediaState;
        const auto mode = m.get("lyricMode").str();
        c.label = L"Lyrics";
        if (m.get("title").str().empty() && (mode.empty() || mode=="waiting"))
        {
            c.main=waitingTrackText(m);
            return c;
        }
        c.main = wide(m.get("current").str());
        if(w.lyricContext!="current")c.sub = wide(m.get("next").str());
        if (mode == "plain" || mode == "no-timeline")
        {
            c.label = mode == "plain" ? L"Untimed lyrics" : L"Lyrics · No player timing";
            auto body = m.get("plainLyrics").str();
            auto start = body.find_first_not_of("\r\n");
            if (start != std::string::npos)
                c.main = wide(body.substr(start, body.find_first_of("\r\n", start) - start));
        }
        if (c.main.empty())
            c.main = wide(m.get("lyricGap").str());
        if (c.main.empty())
            c.main = wide(m.get("lyricStatus").str(m.get("title").str().empty() ? "Waiting for a track" : "Waiting for lyrics"));
    }
    else if (type == "nowPlaying")
    {
        auto &m = helpers.mediaState;
        c.label = L"Now playing";
        c.main = wide(m.get("title").str());
        if (c.main.empty())
        {
            c.main = waitingTrackText(m);
        }
        else
        {
            if(!m.get("playing").flag(true))c.label=L"Paused";
            auto artist=wide(m.get("artist").str()),album=wide(m.get("album").str());
            if(w.mediaSubtitle=="artist" || w.mediaSubtitle=="artist-album")c.sub=artist;
            if((w.mediaSubtitle=="album" || w.mediaSubtitle=="artist-album") && !album.empty() &&
               _wcsicmp(album.c_str(),c.sub.c_str())!=0)c.sub+=(c.sub.empty()?L"":L" · ")+album;
        }
    }
    else if (type == "combo")
    {
        // Each part's short reading, joined by the separator (a middle dot by default).
        c.label = L"Combined";
        for (size_t i = 0; i < w.parts.size(); ++i)
        {
            Widget part = w;
            part.type = w.parts[i];
            auto value = compactValue(part, content(part));
            if (value.empty()) continue;
            if (!c.main.empty()) c.main += w.separator;
            c.main += value;
            if (int(i) == w.iconPart) c.fraction = content(part).fraction;
        }
    }
    else if (type == "mediaProgress")
    {
        auto &m = helpers.mediaState;
        c.label = m.get("playing").flag(true) ? L"Playing" : L"Paused";
        auto title = wide(m.get("title").str()), artist = wide(m.get("artist").str());
        c.sub = title.empty() ? L"" : title + (artist.empty() ? L"" : L" · " + artist);
        auto number=[&](const char *key){const auto &v=m.get(key);return v.kind==Value::Number?v.number:-1.;};
        const double position=number("position"),duration=number("duration");
        if(title.empty())c.main=L"Nothing playing";
        else if(position>=0 && duration>0){
            auto clock=[](double s){int t=int(std::max(0.,s));return std::to_wstring(t/60)+L":"+(t%60<10?L"0":L"")+std::to_wstring(t%60);};
            c.main=clock(position)+L" / "+clock(duration);
            c.fraction=std::clamp(position/duration,0.,1.);
        }else c.main=title;
    }
    else if (type == "addon")
    {
        auto &data = helpers.addonState.get(w.addonId);
        c.label = wide(data.get("label").str(w.addonId));
        c.main = wide(data.get("text").str("Loading\u2026"));
        if (data.get("max").number > 0 && data.get("value").kind == Value::Number)
            c.fraction = data.get("value").number / data.get("max").number;
    }
    else if (type != "spacer" && type != "visualizer" && type != "tasks")
    {
        c.label = L"Widget";
        c.main = wide(type);
    }
    return c;
}

#include "bar_sizing.hpp"

std::wstring sampleSignature(const Tile &t)
{
    auto c = content(t.w);
    if(t.w.type=="network")
        return t.w.networkValue=="both" || visibleCardHeight(t)>=84 ? c.main+L"\n"+c.sub : c.main;
    if(t.w.type=="cores" && visibleCardHeight(t)<=46)return c.main;
    if(t.w.type=="gpu"){
        auto body=readoutBody(t);
        if(body.compact || !ReadoutRows::gpuFits(body.h,body.pad,0,t.w.gpuShowMemory))return c.main;
        std::wstring key;
        for(int i=0;i<int(sensors.gpu.size()) && ReadoutRows::gpuFits(body.h,body.pad,i,t.w.gpuShowMemory);++i){
            const auto &g=sensors.gpu[i];
            key+=g.name+number(g.load);
            if(t.w.gpuShowMemory)key+=bytes(g.used)+bytes(g.total);
        }
        return key;
    }
    std::wstring key = c.main + L"\n" + c.sub + L"\n" + number(c.fraction * 100);
    if (t.w.type == "cores")
    {
        auto &items = t.w.logical ? sensors.threads : sensors.cores;
        for (double n : items)
            key += L"," + number(n);
    }
    else if (t.w.type == "cpu" && t.w.cpuChart=="history" && visibleCardHeight(t) > 100)
    {
        for (double n : sensors.history)
            key += L"," + number(n);
    }
    else if (t.w.type=="system")
    {
        int lines=systemLineCapacity(readoutBody(t)),gpus=int(sensors.gpu.size());
        for(int i=0;i<std::min(lines,gpus);++i)key+=sensors.gpu[i].name+number(sensors.gpu[i].load);
        if(lines>gpus)key+=bytes(sensors.disk,true);
        if(lines>gpus+1)key+=bytes(sensors.down,true)+bytes(sensors.up,true);
        if(t.w.systemCores!="off"){
            const auto &values=systemCoreValues(t.w);
            const auto body=readoutBody(t);
            if(!body.compact && SystemCoreStrip(body.w,body.pad,gpus,int(values.size())).fits(body.h,body.pad))
                for(double value:values)key+=L","+number(value);
        }
    }
    return key;
}
void measured(Tile &t, const char *why)
{
    if (!t.visible)
        return;
    auto signature = sampleSignature(t);
    if (t.fingerprint != signature)
    {
        t.fingerprint = std::move(signature);
        queueContentSize(t);
        invalidate(t, why);
    }
}
void updateHardwareReadouts()
{
    for(auto &tile:tiles)
        if(tile->visible && !neededSensors(widgetKinds(tile->w)).empty())measured(*tile,"hardware sample");
}
// Hover text for the local readouts (VPN, camera/microphone, keyboard, storage): one shared
// tooltip window, one tool per widget window, updated only when the text changes.
std::map<HWND,std::wstring> tileTipTexts;
HWND tileTips=nullptr;
void setTileTip(HWND tile,const std::wstring &text)
{
    if(!tile || harness || galleryMode)return;
    auto known=tileTipTexts.find(tile);
    if(known!=tileTipTexts.end() && known->second==text)return;
    if(!tileTips){
        tileTips=CreateWindowExW(WS_EX_TOPMOST|WS_EX_TOOLWINDOW,TOOLTIPS_CLASSW,nullptr,WS_POPUP|TTS_ALWAYSTIP|TTS_NOPREFIX,
                                 CW_USEDEFAULT,CW_USEDEFAULT,CW_USEDEFAULT,CW_USEDEFAULT,control,nullptr,instance,nullptr);
        if(!tileTips)return;
        SendMessageW(tileTips,TTM_SETMAXTIPWIDTH,0,420);
    }
    // Forget windows that are gone (tiles are rebuilt when the profile changes).
    for(auto it=tileTipTexts.begin();it!=tileTipTexts.end();)it=IsWindow(it->first)?std::next(it):tileTipTexts.erase(it);
    TTTOOLINFOW tool{};
    tool.cbSize=sizeof(tool);tool.uFlags=TTF_IDISHWND|TTF_SUBCLASS;tool.hwnd=tile;tool.uId=reinterpret_cast<UINT_PTR>(tile);
    std::wstring copy=text;tool.lpszText=copy.data();
    const bool added=tileTipTexts.count(tile)!=0;
    if(added)SendMessageW(tileTips,TTM_UPDATETIPTEXTW,0,reinterpret_cast<LPARAM>(&tool));
    else if(!SendMessageW(tileTips,TTM_ADDTOOLW,0,reinterpret_cast<LPARAM>(&tool)))return;
    tileTipTexts[tile]=text;
}
inline bool localReadout(const std::string &type){return type=="vpn" || type=="privacy" || type=="lockKeys" || type=="storage";}
#include "album_art.hpp"
#include "widget_joins_draw.hpp"
#include "widget_visuals.hpp"
#include "widget_gallery.hpp"
int tileRadius(const Tile &t, int width, int height)
{
    int radius = scaled(tileTheme(t.w).radius, monitors[t.screen].dpi);
    return itemFace(current, t.w) == EdgeFace::floating ? std::min(radius, std::min(width, height) / 2)
                                                            : radius;
}
void shapeTile(HWND window, int width, int height, int radius, bool alphaSurface)
{
    if (radius <= 0)
    {
        SetWindowRgn(window, nullptr, FALSE);
        return;
    }
    // A Win32 region has binary coverage. Leave room for the translucent perimeter of the D2D curve.
    // On ordinary redirected HWNDs the region itself supplies the visible outer shape.
    int fringe = alphaSurface ? 2 : 0;
    HRGN shape = CreateRoundRectRgn(-fringe, -fringe, width + 1 + fringe, height + 1 + fringe,
                                    2 * radius, 2 * radius);
    if (shape && alphaSurface)
    {
        HRGN client = CreateRectRgn(0, 0, width, height);
        if (client)
        {
            CombineRgn(shape, shape, client, RGN_AND);
            DeleteObject(client);
        }
    }
    if (shape && !SetWindowRgn(window, shape, FALSE))
        DeleteObject(shape);
}
#include "shell_edge_paint.hpp"
HRGN tileFaceRegion(const Tile &t,RECT logical,bool coverage,bool interior=false)
{
    const int width=widthOf(logical),height=heightOf(logical);
    const float scale=monitors[t.screen].dpi/96.f;
    const float radius=tileTheme(t.w).radius*scale;
    const auto face=attachedFace(current,t.w);
    HRGN region=nullptr;
    if(face==EdgeFace::floating){
        const float r=std::clamp(radius,0.f,std::min(width,height)*.5f);
        region=CreateRectRgn(0,0,width,height);
        if(!region)return nullptr;
        HRGN cut=CreateRectRgn(0,0,0,0);
        if(!cut){DeleteObject(region);return nullptr;}
        // Joined cards keep square corners where a neighbour covers them (widget_joins.hpp).
        const auto square=joinedSquareCorners(t.joins,float(width),float(height),r);
        for(int y=0;y<int(std::ceil(r));++y){
            const int inset=interior?roundedInteriorInset(r,y):roundedPixelInset(r,y,coverage);
            if(inset<=0)break;
            for(int row:{y,height-1-y}){
                const bool top=row==y;
                if(!square[top?0:3]){SetRectRgn(cut,0,row,inset,row+1);CombineRgn(region,region,cut,RGN_DIFF);}
                if(!square[top?1:2]){SetRectRgn(cut,width-inset,row,width,row+1);CombineRgn(region,region,cut,RGN_DIFF);}
            }
        }
        DeleteObject(cut);
    }else{
        EdgeShape shape(face,float(width),float(height),radius,surfaceEdgeStyle(current,t.w.surface)=="melt",
                        scale,t.dockBacking,t.cornerEnds,float(t.returnPixels));
        region=interior?shape.interiorRegion():shape.region(coverage);
    }
    if(region && !IsRectEmpty(&t.shellEdge.local)){
        HRGN excluded=CreateRectRgnIndirect(&t.shellEdge.local);
        if(!excluded){DeleteObject(region);return nullptr;}
        CombineRgn(region,region,excluded,RGN_DIFF);DeleteObject(excluded);
    }
    return region;
}
// The blur mask holds only pixels the outline covers completely. A pixel the curve
// crosses is partly transparent; blurring behind it shows tinted backdrop outside the stroke.
HRGN tileBlurRegion(const Tile &t,RECT logical){return tileFaceRegion(t,logical,false,true);}
void applyTileShape(Tile &t, HWND window, RECT logical, int radius, bool alphaSurface)
{
    const int width=widthOf(logical),height=heightOf(logical);
    configureShellEdgePaint(t,logical);
    auto &hot=t.shellEdge.local;
    const bool shared=continuousItem(current,t.w);
    t.inputUsesCoverage=!shared && (alphaSurface || usesLayeredTile(t));
    const bool nativeBlur=wantsNativeBackdropBlur(t,window);
    t.nativeBlurRequested=nativeBlur;
    bool blurred=false;
    if(nativeBlur){
        HRGN mask=tileBlurRegion(t,logical);
        // A frosted hover on an unblurred strip blurs only the hovered button.
        RECT chip{};
        if(mask && !tileFaceMaterial(t).blur && t.w.type=="tasks" && hoveredTaskChip(t,chip)){
            if(HRGN only=CreateRectRgnIndirect(&chip)){CombineRgn(mask,mask,only,RGN_AND);DeleteObject(only);}
        }
        blurred=mask && t.nativeBackdrop.update(window,mask);
        if(!blurred)t.nativeBackdrop.close();
        if(mask)DeleteObject(mask);
    }else t.nativeBackdrop.close();
    if(shared){
        t.sharedCut=sharedClipBounds(t,logical);
        HRGN region=nullptr;
        if(!IsRectEmpty(&t.sharedCut)){
            const Tile &back=*sharedBarFor(t);
            region=tileFaceRegion(back,back.rect,false);
            if(region){
                auto actual=tileWindowBounds(back);
                OffsetRgn(region,actual.left-logical.left,actual.top-logical.top);
                HRGN slot=CreateRectRgn(0,0,width,height);
                if(slot){CombineRgn(region,region,slot,RGN_AND);DeleteObject(slot);}
            }
        }
        if(!IsRectEmpty(&hot)){
            if(!region)region=CreateRectRgn(0,0,width,height);
            HRGN excluded=CreateRectRgnIndirect(&hot);
            if(region && excluded)CombineRgn(region,region,excluded,RGN_DIFF);
            if(excluded)DeleteObject(excluded);
        }
        if(!SetWindowRgn(window,region,FALSE) && region) DeleteObject(region);
        return;
    }
    // Win32 must pass exterior pixels through to windows in other processes.
    // HTTRANSPARENT only continues hit testing within our own thread.
    if(!t.w.through){
        // DWM composites pixels outside a native blur mask onto black. Keep the visible
        // region to the same fully covered pixels so no dark rim shows beyond the stroke.
        if(HRGN mask=tileFaceRegion(t,logical,t.inputUsesCoverage,blurred)){
            if(SetWindowRgn(window,mask,FALSE))return;
            DeleteObject(mask);
        }
    }
    auto face = attachedFace(current, t.w);
    if (face == EdgeFace::floating)
    {
        shapeTile(window, width, height, radius, alphaSurface);
        return;
    }
    float scale=monitors[t.screen].dpi/96.f;
    EdgeShape outline(face,float(width),float(height),t.cornerEnds?tileTheme(t.w).radius*scale:float(radius),
                      surfaceEdgeStyle(current,t.w.surface)=="melt",scale,t.dockBacking,t.cornerEnds,float(t.returnPixels));
    auto region = outline.region(alphaSurface);
    if(region && !IsRectEmpty(&hot)){
        HRGN excluded=CreateRectRgnIndirect(&hot);
        if(excluded){CombineRgn(region,region,excluded,RGN_DIFF);DeleteObject(excluded);}
    }
    if (region && !SetWindowRgn(window, region, FALSE))
        DeleteObject(region);
}
// Starts or ends a frosted hover by re-applying the tile's native blur mask.
void refreshFrost(Tile &t)
{
    if(!current.highlightBlur || !t.hwnd || !t.visible || IsRectEmpty(&t.rect))return;
    invalidate(t,"frosted hover");
}
// A tile being dragged is drawn "lifted": slightly see-through, so the drop target shows through.
constexpr BYTE LiftedLayeredAlpha = 222;
bool tileLifted(const Tile &t)
{
    return pointerOwner == &t && t.pressed && t.dragged && !t.resizeAxes && t.trayPressCell <= 0;
}
// A removed or reset GPU device (TDR, driver update, some resumes) is not a capability failure:
// every swap chain and visual belongs to the dead device, so all tiles are rebuilt on a new one
// instead of each tile falling back to the software path for the rest of the session.
constexpr UINT GraphicsReset = WM_APP + 141;
bool graphicsResetPending = false;
uint64_t graphicsResets = 0;
bool graphicsDeviceLost(HRESULT hr)
{
    if (hr == DXGI_ERROR_DEVICE_REMOVED || hr == DXGI_ERROR_DEVICE_RESET || hr == DXGI_ERROR_DEVICE_HUNG ||
        hr == DXGI_ERROR_DRIVER_INTERNAL_ERROR)
        return true;
    return compositor.device && compositor.device->GetDeviceRemovedReason() != S_OK;
}
void requestGraphicsReset()
{
    if (graphicsResetPending || !control || ending) return;
    graphicsResetPending = true;
    PostMessageW(control, GraphicsReset, 0, 0);
}
void finishRetiring(bool all);
void reflow(bool resetEdges);
void resetGraphics()
{
    graphicsResetPending = false;
    graphicsResets++;
    // Drop every swap chain and render target before closing the D3D11 device so zero COM
    // references remain on a disconnecting discrete GPU.
    finishRetiring(true);
    for (auto &t : tiles)
    {
        t->layer.close();
        t->hwndTarget = nullptr;
        release(t->sleeve);
        t->sleeveKey.clear();
        t->appImages.clear();
        release(t->material);
        release(t->brush);
        t->releaseRenderTarget();
    }
    for (auto &[key, back] : dockBackings)
    {
        back->layer.close();
        back->hwndTarget = nullptr;
        release(back->sleeve);
        back->sleeveKey.clear();
        back->appImages.clear();
        release(back->material);
        release(back->brush);
        back->releaseRenderTarget();
    }
    compositor.close();
    // reflow() recreates every tile (and its Layer, whose failed flag starts clear) on a new device.
    if (building || ending) oneShot(TimerLayout, 50);
    else reflow(false);
}
void paintKeyboardFocus(Tile &t, ID2D1RenderTarget *target);
void paint(Tile &t)
{
    PAINTSTRUCT ps{};
    BeginPaint(t.hwnd, &ps);
    RECT client{};
    GetClientRect(t.hwnd, &client);
    if (!t.visible || !d2d || !dw || widthOf(client) < 1 || heightOf(client) < 1 || graphicsResetPending)
    {
        EndPaint(t.hwnd, &ps);
        return;
    }
    unsigned dpi = displayAt(t.screen).dpi;
    if (!t.target)
    {
        D2D1_RENDER_TARGET_PROPERTIES prop = D2D1::RenderTargetProperties();
        prop.dpiX = prop.dpiY = float(dpi);
        auto hp = D2D1::HwndRenderTargetProperties(t.hwnd, D2D1::SizeU(widthOf(client), heightOf(client)),
                                                   D2D1_PRESENT_OPTIONS_RETAIN_CONTENTS);
        int width = widthOf(client), height = heightOf(client);
        if(usesLayeredTile(t))
            t.layered.create(d2d,width,height,dpi,&t.target);
        else if (HRESULT created = t.layer.create(compositor, d2d, t.hwnd, width, height, dpi, tileTheme(t.w).radius, &t.target,
                                  !continuousItem(current,t.w) && itemFace(current,t.w)==EdgeFace::floating &&
                                  materialFaceOpacity(t)==100); FAILED(created))
        {
            if (graphicsDeviceLost(created))
            {
                t.layer.failed = false;
                EndPaint(t.hwnd, &ps);
                requestGraphicsReset();
                return;
            }
            if (GetWindowLongPtrW(t.hwnd, GWL_EXSTYLE) & WS_EX_NOREDIRECTIONBITMAP)
            {
                // WS_EX_NOREDIRECTIONBITMAP is fixed at window creation. Replace this HWND after WM_PAINT.
                t.layer.failed = true;
                EndPaint(t.hwnd, &ps);
                PostMessageW(t.hwnd, UseRedirected, 0, 0);
                return;
            }
            ID2D1HwndRenderTarget *fallback = nullptr;
            d2d->CreateHwndRenderTarget(prop, hp, &fallback);
            t.target = fallback;
            t.hwndTarget = fallback;
        }
        if (!t.target || FAILED(t.target->CreateSolidColorBrush(rgb(0), &t.brush)))
        {
            t.hwndTarget=nullptr;
            t.releaseRenderTarget();
            EndPaint(t.hwnd, &ps);
            return;
        }
    }
    t.redraws++;
    if(t.paintCauses.size()<48 || t.paintCauses.count(t.reason))t.paintCauses[t.reason]++;
    {RECT placed{};GetWindowRect(t.hwnd,&placed);t.backdropAt={placed.left,placed.top};t.backdropStale=false;}
    auto size = t.target->GetSize();
    auto tr = t.target;
    tr->BeginDraw();
    // Win32 skips input on fully transparent pixels in layered windows. The
    // software fallback keeps a one-alpha hit mask for draggable foreground items.
    bool hitMask=usesLayeredTile(t) && !t.w.through;
    tr->Clear(D2D1::ColorF(0,hitMask?1.f/255:0.f));
    Card(t,size.width,size.height).draw();
    paintKeyboardFocus(t,tr);
    HRESULT hr = tr->EndDraw();
    if(SUCCEEDED(hr) && usesLayeredTile(t))
        hr=t.layered.present(t.hwnd,tileLifted(t)?LiftedLayeredAlpha:255);
    if (SUCCEEDED(hr) && t.layer.chain)
        hr = t.layer.chain->Present(0, 0);
    if(SUCCEEDED(hr))paintShellEdge(t);
    if (FAILED(hr))
    {
        // A lost device rebuilds every tile on a new one; only a real failure falls back for good.
        const bool lost = t.layer.chain && graphicsDeviceLost(hr);
        t.layer.close();
        t.layer.failed = !lost;
        t.hwndTarget=nullptr;
        release(t.sleeve);
        t.sleeveKey.clear();
        t.appImages.clear();
        release(t.material);
        release(t.brush);
        t.releaseRenderTarget();
        if(lost)requestGraphicsReset();
        else if(usesLayeredTile(t) && (GetWindowLongPtrW(t.hwnd,GWL_EXSTYLE)&WS_EX_NOREDIRECTIONBITMAP))
            PostMessageW(t.hwnd,UseRedirected,0,0);
        else InvalidateRect(t.hwnd, nullptr, FALSE);
    }
    EndPaint(t.hwnd, &ps);
}
void openStudio();
#include "tray.hpp"
#include "native_taskbar.hpp"
RuntimeTray tray;
NativeTaskbarLease nativeTaskbar;
#include "hidden_taskbar_space.hpp"
HiddenTaskbarSpace hiddenTaskbarSpace;
#include "lifecycle.hpp"
#include "qml_host.hpp" // QML shells: one supervised QmlHost.exe per enabled shell (qmlShellHosts)
#include "qml_exclusive.hpp" // while a QML shell is on, an empty layout replaces layout.json (qmlExclusive)

constexpr UINT_PTR GpuSettleTimer = 0x5D03;
#ifndef DBT_DEVNODES_CHANGED
#define DBT_DEVNODES_CHANGED 0x0007
#endif
#ifndef DBT_DEVICEARRIVAL
#define DBT_DEVICEARRIVAL 0x8000
#endif
#ifndef DBT_DEVICEQUERYREMOVE
#define DBT_DEVICEQUERYREMOVE 0x8001
#endif
#ifndef DBT_DEVICEREMOVEPENDING
#define DBT_DEVICEREMOVEPENDING 0x8003
#endif
#ifndef DBT_DEVICEREMOVECOMPLETE
#define DBT_DEVICEREMOVECOMPLETE 0x8004
#endif
#ifndef DBT_DEVTYP_VOLUME
#define DBT_DEVTYP_VOLUME 0x00000002
#endif
#ifndef DBT_DEVTYP_DEVICEINTERFACE
#define DBT_DEVTYP_DEVICEINTERFACE 0x00000005
#endif
struct DsDevBroadcastHdr
{
    DWORD dbch_size;
    DWORD dbch_devicetype;
    DWORD dbch_reserved;
};
struct DsDevBroadcastDeviceInterfaceW
{
    DWORD dbcc_size;
    DWORD dbcc_devicetype;
    DWORD dbcc_reserved;
    GUID dbcc_classguid;
    wchar_t dbcc_name[1];
};
const GUID DisplayAdapterInterfaceGuid = {0x5b45201d, 0xf2f2, 0x4f3b, {0x85, 0xbb, 0x30, 0xff, 0x1f, 0x95, 0x35, 0x99}};
HDEVNOTIFY gpuDeviceNotify = nullptr;

void notifyPanelsGpuSwitch()
{
    if (harness || preview)
        return;
    static const UINT gpuMsg = RegisterWindowMessageW(L"DesktopStudio.GpuSwitch.1");
    if (!gpuMsg)
        return;
    struct Ctx
    {
        std::wstring panelsExe;
        UINT msg;
    } ctx{join(binDir(), L"Panels.exe"), gpuMsg};
    EnumWindows(
        [](HWND w, LPARAM lp) -> BOOL {
            const auto *c = reinterpret_cast<const Ctx *>(lp);
            wchar_t title[256]{};
            if (!GetWindowTextW(w, title, 256))
                return TRUE;
            std::wstring t = title;
            if (t.rfind(L"Desktop Studio \x00B7 ", 0) != 0)
                return TRUE;
            DWORD pid = 0;
            GetWindowThreadProcessId(w, &pid);
            if (HANDLE p = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid))
            {
                wchar_t img[MAX_PATH * 2]{};
                DWORD sz = MAX_PATH * 2;
                bool same = QueryFullProcessImageNameW(p, 0, img, &sz) && _wcsicmp(img, c->panelsExe.c_str()) == 0;
                CloseHandle(p);
                if (same)
                    PostMessageW(w, c->msg, 0, 0);
            }
            return TRUE;
        },
        reinterpret_cast<LPARAM>(&ctx));
}

void syncRuntimeGpuSidecar()
{
    if (harness || preview)
        return;
    const std::wstring sidecar = join(home, L"gpu-mode.json");
    bool managedPref = false;
    bool prevForceIgpu = false;
    bool havePrevFpsCap = false;
    std::string prevMode;
    std::string prevFpsCap = "auto";
    std::string raw;
    if (readBytes(sidecar, raw, 65536))
    {
        try
        {
            auto parsed = json::parse(raw);
            prevMode = parsed.get("gpuMode").str();
            managedPref = parsed.get("managedGpuPref").flag(false);
            prevForceIgpu = parsed.get("forceIgpu").flag(false);
            auto fcIt = parsed.object.find("qmlFpsCap");
            if (fcIt != parsed.object.end())
            {
                havePrevFpsCap = true;
                if (fcIt->second.kind == Value::String)
                    prevFpsCap = fcIt->second.string;
                else if (fcIt->second.kind == Value::Number)
                    prevFpsCap = std::to_string(fcIt->second.integer());
            }
        }
        catch (...)
        {
        }
    }
    const bool effectiveDgpu = (current.gpuMode == "dgpu") && !compositor.forceIgpuFallback;
    // Never write UserGpuPreferences for QmlHostCore.exe or Runtime.exe (both pin exact DXGI LUIDs
    // directly and must not poison DXGI EnumAdapterByGpuPreference). Clean up stale entries cleanly.
    HKEY key = nullptr;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, L"Software\\Microsoft\\DirectX\\UserGpuPreferences", 0,
                      KEY_QUERY_VALUE | KEY_SET_VALUE, &key) == ERROR_SUCCESS)
    {
        for (const auto &exe : {join(join(binDir(), L"qt"), L"QmlHostCore.exe"),
                                join(binDir(), L"QmlHostCore.exe"),
                                join(binDir(), L"Runtime.exe")})
        {
            wchar_t existing[256]{};
            DWORD cb = sizeof(existing), type = 0;
            LONG q = RegQueryValueExW(key, exe.c_str(), nullptr, &type, reinterpret_cast<BYTE *>(existing), &cb);
            if (q == ERROR_SUCCESS &&
                (managedPref || wcscmp(existing, L"GpuPreference=1;") == 0 || wcscmp(existing, L"GpuPreference=2;") == 0))
            {
                RegDeleteValueW(key, exe.c_str());
            }
        }
        const std::wstring panelsExe = join(binDir(), L"Panels.exe");
        if (GetFileAttributesW(panelsExe.c_str()) != INVALID_FILE_ATTRIBUTES)
        {
            const wchar_t *desired = effectiveDgpu ? L"GpuPreference=2;" : L"GpuPreference=1;";
            wchar_t existing[256]{};
            DWORD cb = sizeof(existing), type = 0;
            LONG q = RegQueryValueExW(key, panelsExe.c_str(), nullptr, &type, reinterpret_cast<BYTE *>(existing), &cb);
            if (q == ERROR_FILE_NOT_FOUND || managedPref || wcscmp(existing, L"GpuPreference=1;") == 0 ||
                wcscmp(existing, L"GpuPreference=2;") == 0)
            {
                RegSetValueExW(key, panelsExe.c_str(), 0, REG_SZ, reinterpret_cast<const BYTE *>(desired),
                               DWORD((wcslen(desired) + 1) * sizeof(wchar_t)));
                managedPref = true;
            }
        }
        RegCloseKey(key);
    }
    if (prevMode != current.gpuMode || prevForceIgpu != compositor.forceIgpuFallback ||
        !havePrevFpsCap || prevFpsCap != current.qmlFpsCap)
    {
        Value out;
        out["gpuMode"] = current.gpuMode;
        out["managedGpuPref"] = managedPref;
        if (current.qmlFpsCap == "auto")
            out["qmlFpsCap"] = "auto";
        else
            out["qmlFpsCap"] = double(std::stoi(current.qmlFpsCap));
        if (compositor.forceIgpuFallback)
            out["forceIgpu"] = true;
        writeAtomic(sidecar, json::dump(out), false);
    }

    // Mirror desktopSwitchAnimation into desktop-switch-animation.json so QmlHost shells follow it live.
    const std::wstring dsSidecar = join(home, L"desktop-switch-animation.json");
    bool havePrevDs = false, prevDsAnim = true;
    std::string rawDs;
    if (readBytes(dsSidecar, rawDs, 16384))
    {
        try
        {
            auto parsedDs = json::parse(rawDs);
            if (parsedDs.object.find("desktopSwitchAnimation") != parsedDs.object.end())
            {
                havePrevDs = true;
                prevDsAnim = parsedDs.get("desktopSwitchAnimation").flag(true);
            }
        }
        catch (...) {}
    }
    if (!havePrevDs || prevDsAnim != current.desktopSwitchAnimation)
    {
        Value outDs;
        outDs["desktopSwitchAnimation"] = current.desktopSwitchAnimation;
        writeAtomic(dsSidecar, json::dump(outDs), false);
    }
}

// Immediately evacuates all D3D11/DXGI resources off the discrete GPU onto the iGPU before
// Windows PnP or OEM Smart iGPU Mode closes processes holding dGPU handles.
void releaseDiscreteGpuNow(const wchar_t *why)
{
    const bool wasDiscrete = compositor.isDiscrete;
    const bool changedFallback = !compositor.forceIgpuFallback;
    compositor.preferDiscrete = (current.gpuMode == "dgpu");
    compositor.forceIgpuFallback = true;
    syncRuntimeGpuSidecar();
    if (control && !harness)
        SetTimer(control, GpuSettleTimer, 5500, nullptr);
    if (wasDiscrete || (compositor.device && !compositor.healthy()))
    {
        if (!harness)
            lifecycle::log(std::wstring(L"gpu: releasing dGPU and transferring to iGPU (") + why + L")");
        resetGraphics();
        notifyPanelsGpuSwitch();
    }
    else if (changedFallback && !harness)
    {
        islandProcess.sync();
        wallpaperProcess.sync();
        notifyPanelsGpuSwitch();
    }
}

void reconcileGpuAfterChange(const wchar_t *why)
{
    if (ending)
        return;
    compositor.forceIgpuFallback = false;
    compositor.preferDiscrete = (current.gpuMode == "dgpu");
    syncRuntimeGpuSidecar();
    if (compositor.wantsSwitch(compositor.preferDiscrete))
    {
        if (!harness)
            lifecycle::log(std::wstring(L"gpu: transferring compute adapter (") + why + L", gpuMode=" + wide(current.gpuMode) + L")");
        resetGraphics();
        notifyPanelsGpuSwitch();
    }
    else if (!harness)
    {
        islandProcess.sync();
        wallpaperProcess.sync();
    }
}
// Loads the tray hook into Explorer on a worker (it waits for Explorer's taskbar thread). A new hook
// instance knows no icons yet, so apps are asked to announce theirs as after an Explorer restart.
DWORD WINAPI trayHookWorker(void *delay)
{
    Sleep(DWORD(reinterpret_cast<ULONG_PTR>(delay)));
    wchar_t temp[MAX_PATH]{};
    GetTempPathW(MAX_PATH,temp);
    std::wstring why;
    const auto before=trayFeed.replays;
    const int result=TrayFeed::inject(join(binDir(),L"DesktopStudioTray.dll"),std::wstring(temp)+L"DesktopStudioTrayHook",why);
    if(result<0)lifecycle::log(L"tray: live icons unavailable ("+why+L"); using Windows' snapshots");
    else if(result==1){
        lifecycle::log(L"tray: live icons on; asked "+std::to_wstring(TrayFeed::announceTaskbar())+L" windows to announce their icons");
        // announceTaskbar skips our own windows, and our icon was added before this hook loaded:
        // add it again so the feed (QML shells' tray, the bars' tray) knows Desktop Studio's own icon.
        static const UINT reannounce=RegisterWindowMessageW(L"DesktopStudio.Tray.Reannounce.1");
        if(control)PostMessageW(control,reannounce,0,0);
    }
    else if(!TrayFeed::requestReplay() || !trayFeed.waitForReplay(before,2000))lifecycle::log(L"tray: the live icon hook did not answer");
    return 0;
}
void startTrayHook(DWORD delay)
{
    if(!trayFeed.window)return;
    if(HANDLE worker=CreateThread(nullptr,0,trayHookWorker,reinterpret_cast<void*>(ULONG_PTR(delay)),0,nullptr))CloseHandle(worker);
}
#include "health_marker.hpp"
bool nativeTrayMessagePending=false;
void syncInspectorDemand()
{
    int requested=tray.inspectorDemand();
    if(requested==editorPlaybackDemand || ending)return;
    editorPlaybackDemand=requested;
    adjustDemand();
}
void openStudio()
{
    if (!tray.activateEditor())
        launchExe(join(binDir(), L"Studio.exe"), L"--profile " + quote(layoutFile));
}
#include "task_menu.hpp"
#include "task_app_menu.hpp"
bool hoveredTaskChip(const Tile &t,RECT &chip)
{
    if(t.hoveredTaskCell<0 || t.screen>=monitors.size())return false;
    TaskButtonLayout layout(t,int(tileGroups(tasks,t.w,t.screen).size()));
    chip=layout.cell(t.hoveredTaskCell);
    return !IsRectEmpty(&chip);
}
void menuTasks(Tile &t, POINT p, bool all)
{
    auto gs = tileGroups(tasks, t.w, t.screen);
    if (gs.empty())
        return;
    std::vector<Task> choices;
    RECT anchor{p.x,p.y,p.x+1,p.y+1};
    if (!all)
    {
        TaskButtonLayout layout(t,int(gs.size()));
        const auto window=tileWindowBounds(t);
        int index=layout.hit({p.x-window.left,p.y-window.top},int(gs.size()));
        if (index==-2) return;
        anchor=layout.cell(index<0?layout.grid.shown-1:index);
        OffsetRect(&anchor,window.left,window.top);
        if (index>=0) choices = gs[index];
    }
    if (choices.empty())
        for (auto &group:gs)choices.insert(choices.end(),group.begin(),group.end());
    if (!all && choices.size() == 1)
    {
        toggleTask(choices[0].handle);
        return;
    }
    if(openTaskMenu)return;
    const auto &display=monitors[t.screen];
    TaskWindowMenu picker(t.w,choices,lastApp,display.dpi,widthOf(display.monitor));
    if(!picker.menu)return;
    UINT flags=TPM_RETURNCMD|TPM_RIGHTBUTTON|TPM_WORKAREA;
    if(!all && edgeWidget(t.w)){
        auto side=surfaceSide(current,t.w.surface);
        p={anchor.left,anchor.bottom};
        if(side==ABE_BOTTOM){p.y=anchor.top;flags|=TPM_BOTTOMALIGN;}
        if(side==ABE_LEFT){p={anchor.right,anchor.top};}
        if(side==ABE_RIGHT){p={anchor.left,anchor.top};flags|=TPM_RIGHTALIGN;}
    }
    TPMPARAMS params{sizeof(params),anchor};
    openTaskMenu=&picker;
    int command=TrackPopupMenuEx(picker.menu,flags,p.x,p.y,t.hwnd,&params);
    openTaskMenu=nullptr;
    if(command>0 && size_t(command)<=choices.size()){
        const auto &picked=choices[command-1];
        if(std::any_of(tasks.begin(),tasks.end(),[&](const Task &task){
            return task.handle==picked.handle && _wcsicmp(task.path.c_str(),picked.path.c_str())==0;
        }))toggleTask(picked.handle);
    }
}
// The bar's tray icon size in DIP, so the overflow flyout shows its icons at the same size.
int trayIconDip(const Tile &tile)
{
    const float scale=tile.screen<monitors.size()?monitors[tile.screen].dpi/96.f:1.f;
    TrayRow row(widthOf(tile.rect)/scale,heightOf(tile.rect)/scale,0);
    return int(row.icon);
}
// Panels open from the edge of their button that faces the middle of its display,
// so a panel above a bottom dock (or below a top bar) or beside a vertical dock never covers the bar itself.
POINT panelAnchor(const Tile &tile)
{
    POINT point{(tile.rect.left+tile.rect.right)/2,(tile.rect.top+tile.rect.bottom)/2};
    if(verticalDock(current,tile.w.surface)){
        point.x=current.dockEdge=="left"?tile.rect.right:tile.rect.left;
        return point;
    }
    if(tile.screen<monitors.size()){
        const RECT &area=monitors[tile.screen].monitor;
        point.y=point.y>=(area.top+area.bottom)/2?tile.rect.top:tile.rect.bottom;
    }
    return point;
}
void openShellPanel(const std::string &name,Tile &tile)
{
    if(name=="tray" || name=="control" || current.doc.get("shellPanels").get(name).get("host").str()=="studio"){
        POINT point=panelAnchor(tile);
        // Start, the tray overflow and the control center toggle like Windows: a press while open closes them.
        launchExe(join(binDir(),L"Panels.exe"),L"--panel "+wide(name)+L" --profile "+quote(layoutFile)+
                  L" --x "+std::to_wstring(point.x)+L" --y "+std::to_wstring(point.y)+L" --parent "+std::to_wstring(GetCurrentProcessId())+
                  (name=="start"?L" --toggle --activate":name=="tray"?L" --toggle --icon "+std::to_wstring(trayIconDip(tile)):
                   name=="control"?L" --toggle --activate":L""));
        return;
    }
    if(name=="start"){DefWindowProcW(tile.hwnd,WM_SYSCOMMAND,SC_TASKLIST,0);return;}
    WORD key=name=="notifications"?'N':'A';
    INPUT keys[4]{};int count=0;
    auto press=[&](WORD vk,bool up){auto &keyInput=keys[count++];keyInput.type=INPUT_KEYBOARD;
        keyInput.ki.wVk=vk;keyInput.ki.dwFlags=up?KEYEVENTF_KEYUP:0;};
    bool held=(GetAsyncKeyState(VK_LWIN)|GetAsyncKeyState(VK_RWIN))&0x8000;
    if(!held)press(VK_LWIN,false);
    press(key,false);press(key,true);
    if(!held)press(VK_LWIN,true);
    SendInput(count,keys,sizeof(INPUT));
}
bool quickSettingsReplaced()
{
    return current.doc.get("shellPanels").get("control").get("fromIcons").flag(true);
}
HMONITOR activeTargetMonitor()
{
    HWND foreground=GetForegroundWindow();
    if(foreground)return MonitorFromWindow(foreground,MONITOR_DEFAULTTOPRIMARY);
    POINT cursor{};
    GetCursorPos(&cursor);
    return MonitorFromPoint(cursor,MONITOR_DEFAULTTOPRIMARY);
}
// Win+A opens the control center beside a System area, battery or volume item on the display with the
// foreground window (or cursor), or at the bottom right of that display's work area, like Windows' quick settings.
void openControlFromKey()
{
    HMONITOR monitor=activeTargetMonitor();
    Tile *anchor=nullptr;
    for(auto &t:tiles){
        const auto &k=t->w.type;
        const bool fits=k=="systemArea" || k=="battery" || k=="batteryRate" || k=="volume" || k=="wifi" || k=="combo";
        if(!fits || !t->visible || !t->hwnd)continue;
        const bool here=t->screen<monitors.size() && monitors[t->screen].handle==monitor;
        if(here || !anchor)anchor=t.get();
        if(here && k=="systemArea")break;
    }
    if(anchor && anchor->screen<monitors.size() && monitors[anchor->screen].handle==monitor){openShellPanel("control",*anchor);return;}
    MONITORINFO info{sizeof(info)};GetMonitorInfoW(monitor,&info);
    POINT point{info.rcWork.right-8,info.rcWork.bottom-8};
    launchExe(join(binDir(),L"Panels.exe"),L"--panel control --profile "+quote(layoutFile)+L" --x "+std::to_wstring(point.x)+
              L" --y "+std::to_wstring(point.y)+L" --parent "+std::to_wstring(GetCurrentProcessId())+L" --toggle --activate");
}
POINT resolveStartAnchor(HMONITOR monitor,const RECT &workRect,const std::vector<Display> &ds,const std::vector<std::unique_ptr<Tile>> &tileList)
{
    const Tile *anchor=nullptr;
    for(const auto &t:tileList){
        const bool start=t->w.type=="startMenu" || (t->w.type=="launcher" && t->w.path.empty());
        if(!start || !t->visible || !t->hwnd)continue;
        if(t->screen<ds.size() && ds[t->screen].handle==monitor){anchor=t.get();break;}
    }
    if(anchor && anchor->screen<ds.size() && ds[anchor->screen].handle==monitor)return panelAnchor(*anchor);
    return {(workRect.left+workRect.right)/2,workRect.bottom-8};
}
// The Windows key opens Studio's Start near a visible Start or empty Launcher widget on the
// display with the foreground window (or cursor), or above the bottom center of that display's work area.
// A second press closes it again.
void openStartFromKey()
{
    if(current.doc.get("shellPanels").get("start").get("host").str()!="studio")return;
    HMONITOR monitor=activeTargetMonitor();
    MONITORINFO info{sizeof(info)};
    if(!GetMonitorInfoW(monitor,&info))return;
    POINT point=resolveStartAnchor(monitor,info.rcWork,monitors,tiles);
    launchExe(join(binDir(),L"Panels.exe"),L"--panel start --profile "+quote(layoutFile)+L" --x "+std::to_wstring(point.x)+
              L" --y "+std::to_wstring(point.y)+L" --parent "+std::to_wstring(GetCurrentProcessId())+L" --activate --toggle");
}
void noteHoverEditorClosed(const std::string &id)
{
    if(expandedWidget!=id)return;
    POINT cursor{};
    for(auto &tile:tiles)if(tile->w.id==id && tile->visible && GetCursorPos(&cursor) && PtInRect(&tile->rect,cursor))
        return;
    targetHoverExpansion("",false);
}
#include "note_editor.hpp"
// Panels.exe invokes the matching notification-area button through UI Automation.
// When no button matches, it opens the tray list at the same anchor instead.
void openTrayIcon(Tile &tile,const TrayIcon &icon)
{
    POINT point=panelAnchor(tile);
    launchExe(join(binDir(),L"Panels.exe"),L"--panel tray --tray-invoke --exe "+quote(icon.path)+L" --tip "+quote(icon.tip)+
              L" --profile "+quote(layoutFile)+L" --x "+std::to_wstring(point.x)+L" --y "+std::to_wstring(point.y)+
              L" --parent "+std::to_wstring(GetCurrentProcessId()));
}
// Menus opened from a bar or widget take its light or dark look.
int trackTileMenu(const Tile &t,HMENU menu,UINT flags,POINT p,const TPMPARAMS *exclude=nullptr)
{
    return MenuTheme::track(menu,flags,p,t.hwnd,MenuTheme::darkSurface(tileTheme(t.w).bg),contrast,exclude);
}
// Windows exposes no button we can match (the app has no tooltip, for example), so its own
// menu is out of reach. Offer what we can do rather than opening the overflow list.
void trayIconFallbackMenu(Tile &t,const TrayIcon &icon,POINT p)
{
    auto names=trayButtonCandidates(icon.path,icon.tip);
    const std::wstring label=names.empty()?trayBaseName(icon.path):names.front();
    HMENU menu=CreatePopupMenu();
    AppendMenuW(menu,MF_STRING,1,(L"Open "+label).c_str());
    AppendMenuW(menu,MF_STRING,2,L"Move to hidden icons");
    AppendMenuW(menu,MF_SEPARATOR,0,nullptr);
    AppendMenuW(menu,MF_STRING,3,L"Show hidden icons");
    HWND owner=t.hwnd;
    int chosen=trackTileMenu(t,menu,TPM_RETURNCMD|TPM_RIGHTBUTTON|(surfaceSide(current,t.w.surface)==ABE_BOTTOM?TPM_BOTTOMALIGN:0),p);
    DestroyMenu(menu);
    if(!IsWindow(owner) || GetWindowLongPtrW(owner,GWLP_USERDATA)!=reinterpret_cast<LONG_PTR>(&t))return;
    if(chosen==1 && !activateTrayApp(icon.path))openTrayIcon(t,icon);
    if(chosen==2 && TrayIconSource::writeOverride(trayIcons.overridesPath,icon.path,false))refreshTrayIcons();
    if(chosen==3)openShellPanel("tray",t);
}
// Pressing a tray icon on the bar drives Explorer's notification area through UI Automation, which
// can take seconds (it may first have to open Windows' overflow flyout). That work runs on a worker
// thread in the multithreaded apartment; the result comes back as TrayActionDone, and only then
// does the fallback (the app's window, our menu, or the overflow list) run on the UI thread.
constexpr UINT TrayActionDone = WM_APP + 142;
struct TrayActionJob
{
    std::string widget;
    TrayIcon icon;
    bool context=false;
    POINT at{};
    bool done=false;
    std::wstring why; // Why Explorer's button could not be used, for the log.
};
bool trayActionRunning=false;
uint64_t trayActionsStarted=0;
DWORD WINAPI trayActionWorker(void *raw)
{
    auto *job=static_cast<TrayActionJob*>(raw);
    HRESULT com=CoInitializeEx(nullptr,COINIT_MULTITHREADED);
    // With the live feed, press the icon exactly as Explorer would: the app's own callback message.
    if(job->icon.liveCallback){
        const auto before=trayVisibleWindows();
        job->done=trayDeliverClick(job->icon.liveWindow,job->icon.liveId,job->icon.liveCallback,job->icon.liveVersion,job->context,job->at);
        if(job->done && job->context)raiseTrayMenu(job->icon.path,before);
        if(!job->done)job->why=L"the app refused its callback message; ";
    }
    if(!job->done){
        std::wstring why;
        job->done=trayButtonAction(trayButtonCandidates(job->icon.path,job->icon.tip),job->context,nullptr,job->icon.path,&why);
        job->why+=why;
    }
    if(!job->done && !job->context)job->done=activateTrayApp(job->icon.path);
    if(SUCCEEDED(com))CoUninitialize();
    if(!control || !PostMessageW(control,TrayActionDone,0,reinterpret_cast<LPARAM>(job)))delete job;
    return 0;
}
// Returns false only when no worker could be started (the caller then falls back at once).
bool startTrayAction(const Tile &t,const TrayIcon &icon,bool context,POINT at)
{
    // One press at a time: a second click while Explorer is still answering is ignored.
    if(trayActionRunning)return true;
    auto *job=new TrayActionJob{t.w.id,icon,context,at};
    job->icon.pixels.reset();
    HANDLE worker=CreateThread(nullptr,0,trayActionWorker,job,0,nullptr);
    if(!worker){delete job;return false;}
    CloseHandle(worker);
    trayActionRunning=true;
    trayActionsStarted++;
    return true;
}
void finishTrayAction(TrayActionJob *raw)
{
    std::unique_ptr<TrayActionJob> job(raw);
    trayActionRunning=false;
    if(job->done || ending)return;
    lifecycle::log(L"tray: "+std::wstring(job->context?L"menu":L"click")+L" for "+trayBaseName(job->icon.path)+
                   L" fell back ("+(job->why.empty()?std::wstring(L"no reason given"):job->why)+L")");
    for(auto &tile:tiles){
        if(tile->w.id!=job->widget || !tile->hwnd)continue;
        if(job->context)trayIconFallbackMenu(*tile,job->icon,job->at);
        else openTrayIcon(*tile,job->icon);
        return;
    }
}
void activate(Tile &t, POINT p)
{
    if(t.w.type=="combo" && !t.w.parts.empty()){
        // A Combined widget acts like the part that provides its icon (Volume opens volume, and so on).
        const auto saved=t.w.type;
        t.w.type=t.w.parts[size_t(std::clamp(t.w.iconPart,0,int(t.w.parts.size())-1))];
        activate(t,p);
        t.w.type=saved;
        return;
    }
    auto type = t.w.type;
    if (type == "tasks")
        menuTasks(t, p, false);
    else if (type == "launcher")
    {
        if (t.w.path.empty())
            openShellPanel("start",t);
        else
            ShellExecuteW(nullptr, L"open", t.w.path.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
    }
    else if(type=="note")editNote(t);
    else if(type=="tray" || type=="systemArea"){
        POINT client=p;ScreenToClient(t.hwnd,&client);
        int cell=t.trayCellAt(client);
        if(cell>0 && size_t(cell-1)<t.trayShown.size()){
            // Press the app's own tray button directly; the list is the fallback.
            const auto &icon=t.trayShown[size_t(cell-1)];
            // Press the app's own button; failing that, open the app itself; the list is the last resort.
            // UI Automation runs on a worker so the bars keep painting while Explorer answers.
            if(!startTrayAction(t,icon,false,p))openTrayIcon(t,icon);
        }
        else if(type=="tray" || cell==0)openShellPanel("tray",t);
        // Like Windows: the status icons open the control center, the clock the notifications.
        else if(t.areaSectionAt(client)==2)openShellPanel("notifications",t);
        else openShellPanel("control",t);
    }
    else if(type=="startMenu")openShellPanel("start",t);
    // Like Windows' quick settings: the status icons open the control center (switchable under Panels).
    else if(type=="bluetooth" || type=="wifi" || (quickSettingsReplaced() &&
            (type=="battery" || type=="batteryRate" || type=="volume" || type=="brightness" || type=="network")))
        openShellPanel("control",t);
    else if(type=="microphone"){
        toggleMicrophone();
        connectivity.sample(false,false,true);
        markType("microphone","microphone toggled");markType("systemArea","microphone toggled");
    }
    else if(type=="vpn"){
        // With Mullvad: toggle the tunnel (default), open its app, or nothing (the widget's vpnClick option).
        // Otherwise open the VPN client's own tray menu, pressed as Explorer would; without one, Windows' VPN page.
        refreshVpn();
        const auto &status=vpnWatch.status;
        const bool mullvad=status.source==L"mullvad" && mullvadWatch.active();
        if(t.w.vpnClick=="none"){}
        else if(mullvad && t.w.vpnClick=="toggle"){
            mullvadWatch.toggle(status.state==VpnState::disconnected);
            refreshVpn(); // "Connecting…" at once; the CLI runs on a worker.
        }
        else if(mullvad && t.w.vpnClick=="app" && mullvadWatch.openApp()){}
        else if(!status.icon.liveCallback || !startTrayAction(t,status.icon,true,p))
            ShellExecuteW(nullptr,L"open",L"ms-settings:network-vpn",nullptr,nullptr,SW_SHOWNORMAL);
    }
    else if(type=="privacy")
        ShellExecuteW(nullptr,L"open",privacyWatch.status.camera.empty() && !privacyWatch.status.microphone.empty()?
                      L"ms-settings:privacy-microphone":L"ms-settings:privacy-webcam",nullptr,nullptr,SW_SHOWNORMAL);
    else if(type=="lockKeys")
        ShellExecuteW(nullptr,L"open",L"ms-settings:keyboard",nullptr,nullptr,SW_SHOWNORMAL);
    else if(type=="storage")
        ShellExecuteW(nullptr,L"open",L"ms-settings:storagesense",nullptr,nullptr,SW_SHOWNORMAL);
    else if(type=="notifications" || type=="brightness" || type=="volume")openShellPanel(type,t);
    else if (type == "addon" && !t.w.addonId.empty())
        helpers.activateAddon(t.w.addonId, t.w.id);
    else if(type=="nowPlaying"){
        ScreenToClient(t.hwnd,&p);
        if(const char *action=t.playbackAction(p))helpers.command(action);
    }
    else if (type == "lyrics" || type == "mediaProgress")
        helpers.command("playpause");
    else if (type == "clock" || type == "date")
        ShellExecuteW(nullptr, L"open", L"ms-settings:dateandtime", nullptr, nullptr, SW_SHOWNORMAL);
}
void moveTileWindow(Tile &t, POINT origin);

void orderEdgeDrop(std::vector<Value> &widgets, const Tile &moving, size_t screen, const std::string &surface,
                   const std::string &group, LONG along)
{
    // The last peer in the row is the insertion anchor when the cursor passes every midpoint.
    const Tile *anchor = nullptr;
    bool before = false;
    for (const auto &peer : tiles)
    {
        if (peer.get() == &moving || peer->screen != screen || peer->w.surface != surface || peer->w.group != group)
            continue;
        anchor = peer.get();
        before = along < (verticalDock(current, surface) ? peer->rect.top + heightOf(peer->rect) / 2
                                                         : peer->rect.left + widthOf(peer->rect) / 2);
        if (before)
            break;
    }
    if (!anchor)
        return;
    auto findId = [&](const std::string &id) {
        return std::find_if(widgets.begin(), widgets.end(), [&](const Value &w) { return w.get("id").str() == id; });
    };
    auto source = findId(moving.w.id), slot = findId(anchor->w.id);
    if (source == widgets.end() || slot == widgets.end())
        return;
    if (!before)
        ++slot;
    if (source < slot)
        std::rotate(source, source + 1, slot);
    else if (slot < source)
        std::rotate(slot, source, source + 1);
}
#include "drag_snap_guides.hpp"
#include "widget_joins_live.hpp"
enum DragModifiers : unsigned { BypassSnap = 1, KeepDesktop = 2, DetachCard = 4 };
unsigned dragModifierKeys()
{
    if (harness) return 0;
    return ((GetAsyncKeyState(VK_MENU) & 0x8000) ? BypassSnap : 0u) |
           ((GetAsyncKeyState(VK_SHIFT) & 0x8000) ? KeepDesktop : 0u) |
           ((GetAsyncKeyState(VK_CONTROL) & 0x8000) ? DetachCard : 0u);
}

struct DropSite
{
    int screen;
    std::string surface, group;
};

// While a bar widget is reordered live (bar_reorder.hpp) its neighbours slide aside; drops are
// hit-tested against where the bar items were when the drag began, and anywhere in a bar's row
// counts as that bar.
const RECT &barDragRect(const Tile &tile);
bool barReorderRow(const Tile &moving, size_t screen, POINT p, std::string &surface);
DropSite dragDropSite(const Tile &t, POINT p, unsigned modifiers)
{
    auto mon = MonitorFromPoint(p, MONITOR_DEFAULTTONEAREST);
    auto it = std::find_if(monitors.begin(), monitors.end(), [&](auto &m) { return m.handle == mon; });
    if (it == monitors.end())
        return {-1, {}, {}};
    auto &d = *it;
    auto i = int(it - monitors.begin());
    if ((modifiers & KeepDesktop) && !edgeWidget(t.w))
        return {i, t.w.surface, {}};
    int threshold = scaled(48, d.dpi);
    const auto topArea = edgeArea(current, i, d, "top", reserved);
    const auto dockArea = edgeArea(current, i, d, "dock", reserved);
    bool side = verticalDock(current, "dock");
    bool nearDock = side ? (p.y >= dockArea.top && p.y < dockArea.bottom &&
                            (current.dockEdge == "left"
                                 ? (p.x - dockArea.left < threshold || p.x - d.work.left < threshold)
                                 : (dockArea.right - p.x < threshold || d.work.right - p.x < threshold)))
                         : (dockArea.bottom - p.y < threshold || d.work.bottom - p.y < threshold);
    auto onBacking=[&](const char *surface){
        auto backing=dockBackings.find({size_t(i),surface});
        return backing!=dockBackings.end() && PtInRect(&backing->second->rect,p);
    };
    std::string row;
    std::string target = onBacking("top") ? "top"
                         : onBacking("dock") ? "dock"
                         : barReorderRow(t, size_t(i), p, row) ? row
                         : p.y - topArea.top < threshold ? "top"
                         : nearDock                    ? "dock"
                         : edgeWidget(t.w)             ? "desktop"
                                                       : t.w.surface;
    const bool alongSide = verticalDock(current, target);
    RECT area = target == "dock" ? dockArea : topArea;
    int along = alongSide ? p.y - area.top : p.x - area.left;
    int span = alongSide ? heightOf(area) : widthOf(area);
    std::string group = along < span / 3 ? "left" : along > span * 2 / 3 ? "right" : "center";
    for (auto &other : tiles)
        if (&t != other.get() && other->screen == size_t(i) && edgeWidget(other->w) &&
            PtInRect(&barDragRect(*other), p))
        {
            target = other->w.surface;
            group = other->w.group;
            break;
        }
    return {i, target, group};
}

struct FreeDrop
{
    POINT logical;
    RECT rect, area;
    POINT guides;
    std::string reference;
};

#include "desktop_resize.hpp"

FreeDrop freeDrop(const Tile &t, POINT pointer, const Display &d, unsigned modifiers)
{
    const auto &reference = current.dragSnap.enabled ? current.dragSnap.reference : t.w.positionReference;
    const RECT area = freePlacementArea(reference, d);
    SIZE size=t.dragDesktopSize;
    if(t.w.freeFitWidth || t.w.freeFitHeight || t.w.freeWidthPercent || t.w.freeHeightPercent){
        if(t.measuredDragDpi!=d.dpi || !EqualRect(&t.measuredDragArea,&area)){
            Widget free=t.w;free.surface="desktop";free.positionReference=reference;
            if(edgeWidget(t.w)){free.w=size.cx;free.h=size.cy;}
            measureFreeCard(current,free,d);
            t.measuredDragSize=freeSize(free,area,d.dpi);t.measuredDragArea=area;t.measuredDragDpi=d.dpi;
        }
        size=t.measuredDragSize;
    }
    const int width = std::min(widthOf(area), scaled(size.cx, d.dpi));
    const int height = std::min(heightOf(area), scaled(size.cy, d.dpi));
    const int grabX = MulDiv(t.dragStart.x-t.dragOrigin.left, width, std::max(1,widthOf(t.dragOrigin)));
    const int grabY = MulDiv(t.dragStart.y-t.dragOrigin.top, height, std::max(1,heightOf(t.dragOrigin)));
    const double toDip = 96. / d.dpi;
    const bool bypass = (modifiers & BypassSnap) != 0;
    std::vector<std::pair<int,int>> siblingX,siblingY;
    // Neighbours beside or above/below the card where it is held take priority (drag_snap_math.hpp).
    std::vector<bool> nearX,nearY;
    const LONG heldLeft=pointer.x-grabX,heldTop=pointer.y-grabY;
    const int reach=scaled(joinNeighbourReach,d.dpi);
    if(current.dragSnap.enabled && !bypass){
        for(const auto &other:tiles){
            if(other.get()==&t || other->dockBacking || edgeWidget(other->w) || other->screen>=monitors.size() ||
               monitors[other->screen].handle!=d.handle)continue;
            // Joined cards moving with this one are not targets; torn off (Ctrl), they are.
            if(!(modifiers&DetachCard) && inDragGroup(t,*other))continue;
            const auto &r=other->rect;
            siblingX.emplace_back(r.left-area.left,r.right-area.left);
            siblingY.emplace_back(r.top-area.top,r.bottom-area.top);
            nearX.push_back(crossGap(heldTop,heldTop+height,r.top,r.bottom)<=reach);
            nearY.push_back(crossGap(heldLeft,heldLeft+width,r.left,r.right)<=reach);
        }
    }
    // With the "work" reference each side measures from the inner edge of the bar on it (drag_snap_math.hpp).
    BarInsets insets;
    if(current.dragSnap.enabled && !bypass && reference!="screen"){
        std::vector<std::pair<std::string,RECT>> bands;
        for(const std::string surface:{"top","dock"}){
            RECT band{};bool any=false;
            for(const auto &other:tiles){
                if(other.get()==&t || other->w.surface!=surface || !(edgeWidget(other->w) || other->dockBacking) ||
                   other->screen>=monitors.size() || monitors[other->screen].handle!=d.handle || IsRectEmpty(&other->rect))continue;
                if(other->hwnd && !IsWindowVisible(other->hwnd))continue;
                if(any)UnionRect(&band,&band,&other->rect);else{band=other->rect;any=true;}
            }
            if(any)bands.emplace_back(surface=="top"?surface:current.dockEdge,band);
        }
        insets=barInsetsFrom(area,bands);
    }
    auto x = dragAxis((pointer.x-area.left-grabX)*toDip,size.cx,widthOf(area),d.dpi,current.dragSnap,bypass,siblingX,nearX,insets.left,insets.right);
    auto y = dragAxis((pointer.y-area.top-grabY)*toDip,size.cy,heightOf(area),d.dpi,current.dragSnap,bypass,siblingY,nearY,insets.top,insets.bottom);
    LONG left = area.left+x.pixel, top = area.top+y.pixel;
    return {{x.dip,y.dip}, {left,top,left+width,top+height}, area, {x.guide,y.guide}, reference};
}

bool barReorderSave(std::vector<Value> &widgets, Value &record, const Tile &t, size_t screen, const std::string &surface);
bool saveDrop(Tile &t, POINT p, unsigned modifiers)
{
    const auto site = t.resizeAxes ? DropSite{int(t.screen), t.w.surface, {}} : dragDropSite(t,p,modifiers);
    if (site.screen < 0) return false;
    const int i = site.screen;
    const auto &d = monitors[i];
    const auto &target = site.surface;
    const auto &group = site.group;
    std::string latest;
    try
    {
        if (!readBytes(layoutFile, latest))
            return false;
        if (latest != lastProfile)
        {
            PostMessageW(control, Changed, 0, 0);
            return false;
        }
        auto doc = current.doc;
        for (auto &v : doc["widgets"].array)
        {
            if (v.get("id").str() != t.w.id)
                continue;
            bool toEdge = target == "top" || target == "dock";
            if (!(t.w.allMonitors && toEdge && target == t.w.surface))
            {
                v["monitor"] = i;
                v["monitorDevice"] = utf8(d.name);
            }
            if (toEdge != edgeWidget(t.w))
            {
                const std::string from = toEdge ? "desktop" : "bar", to = toEdge ? "bar" : "desktop";
                v[from + "Width"] = t.w.w;
                v[from + "Height"] = t.w.h;
                bool clock = t.w.type == "clock";
                v["width"] = v.get(to + "Width").integer(toEdge ? (clock ? 108 : 176) : (clock ? 352 : 256));
                v["height"] = v.get(to + "Height").integer(toEdge ? 36 : (clock ? 152 : 112));
            }
            v["surface"] = target;
            FreeDrop placement{};
            std::vector<GroupMove> groupMoves;
            if (t.resizeAxes)
            {
                const auto size = desktopResize(t,p,modifiers);
                const bool x=(t.resizeAxes & ResizeWidth) && p.x!=t.dragStart.x;
                const bool y=(t.resizeAxes & ResizeHeight) && p.y!=t.dragStart.y;
                if(!x && !y)return false;
                if(x){v["width"]=size.width;if(v.object.count("widthMode"))v["widthMode"]="fixed";}
                if(y){v["height"]=size.height;if(v.object.count("heightMode"))v["heightMode"]="fixed";}
                placement.logical={size.x,size.y};
                placement.rect=size.rect;
                placement.reference=t.w.positionReference;
                v["x"]=size.x;
                v["y"]=size.y;
            }
            else if (toEdge)
            {
                v["group"] = group;
                // A live bar reorder saves the slot its preview showed (bar_reorder.hpp).
                if (!barReorderSave(doc["widgets"].array, v, t, size_t(i), target))
                    orderEdgeDrop(doc["widgets"].array, t, i, target, group,
                                  verticalDock(current, target) ? p.y : p.x);
            }
            else
            {
                placement = freeDrop(t,p,d,modifiers);
                v["x"] = int(placement.logical.x);
                v["y"] = int(placement.logical.y);
                v["positionReference"] = placement.reference;
                // Joined cards dragged along are stored at the same offset (widget_joins_live.hpp).
                if (target == t.w.surface && t.screen == size_t(i) && !(modifiers & DetachCard))
                    groupMoves = joinedGroupDrop(t, doc, d, placement.logical, placement.area, placement.reference);
            }
            auto updated = json::dump(doc);
            if (updated == lastProfile || !writeAtomic(layoutFile, updated))
                return false;
            // Same-monitor edits reuse the HWND, the render target and the last preview frame.
            if (!toEdge && target == t.w.surface && t.screen == size_t(i))
            {
                if(t.resizeAxes){
                    t.w.w=v.get("width").integer(t.w.w);
                    t.w.h=v.get("height").integer(t.w.h);
                    if((t.resizeAxes & ResizeWidth) && p.x!=t.dragStart.x){t.w.freeFitWidth=false;t.w.freeWidthPercent=0;}
                    if((t.resizeAxes & ResizeHeight) && p.y!=t.dragStart.y){t.w.freeFitHeight=false;t.w.freeHeightPercent=0;}
                    if(t.w.freeFitHeight)measureFreeCard(current,t.w,d);
                }
                t.w.x = v.get("x").integer();
                t.w.y = v.get("y").integer();
                t.w.positionReference = placement.reference;
                t.w.monitor = i;
                t.w.monitorDevice = d.name;
                auto widget = std::find_if(current.widgets.begin(), current.widgets.end(),
                    [&](const Widget &w) { return w.id == t.w.id; });
                if (widget != current.widgets.end())
                    *widget = t.w;
                current.doc = std::move(doc);
                lastProfile = std::move(updated);
                t.rect = placement.rect;
                moveTileWindow(t, {t.rect.left, t.rect.top});
                commitJoinedGroupDrop(groupMoves);
                if(t.resizeAxes) adjustDemand();
                if (!harness)
                    oneShot(TimerVisibility, 65);
            }
            PostMessageW(control, Changed, 0, 0);
            return true;
        }
    }
    catch (...)
    {
    }
    return false;
}

POINT pointerPosition(HWND w, LPARAM lp)
{
    POINT point{short(LOWORD(lp)), short(HIWORD(lp))};
    ClientToScreen(w, &point);
    return point;
}
void resizeTileTarget(Tile &t,int width,int height);
bool positionTileWindow(Tile &t,RECT logical,bool offscreen,bool commit)
{
    logical=seamlessRect(t,logical);
    const RECT previous = IsRectEmpty(&t.dragPreview) ? t.rect : t.dragPreview;
    auto oldBounds=tileWindowBounds(t,previous);
    bool reshape=updateCornerEnds(t,logical) || widthOf(logical)!=widthOf(previous) || heightOf(logical)!=heightOf(previous);
    reshape|=updateCardJoins(t,logical);
    reshape|=t.nativeBlurRequested!=wantsNativeBackdropBlur(t,t.hwnd);
    auto cut=sharedClipBounds(t,logical);
    reshape|=!EqualRect(&cut,&t.sharedCut);
    const auto hot=shellEdgeLocal(t,logical);
    reshape|=!EqualRect(&hot,&t.shellEdge.local);
    if(commit && !reshape && EqualRect(&t.rect,&logical))return false;
    auto bounds=tileWindowBounds(t,logical);
    if(commit)t.rect=logical;
    bool resize=widthOf(bounds)!=widthOf(oldBounds) || heightOf(bounds)!=heightOf(oldBounds);
    POINT origin{offscreen?-30000L:bounds.left,offscreen?-30000L:bounds.top};
    if(GetWindowLongPtrW(t.hwnd,GWL_STYLE)&WS_CHILD)
        ScreenToClient(GetParent(t.hwnd), &origin);
    SetWindowPos(t.hwnd,nullptr,origin.x,origin.y,widthOf(bounds),heightOf(bounds),
                 SWP_NOZORDER|SWP_NOACTIVATE|SWP_NOOWNERZORDER|(resize?0:SWP_NOSIZE));
    if(resize)resizeTileTarget(t,widthOf(bounds),heightOf(bounds));
    if(reshape){
        auto width=widthOf(logical),height=heightOf(logical);
        applyTileShape(t,t.hwnd,logical,tileRadius(t,width,height),
                       (GetWindowLongPtrW(t.hwnd,GWL_EXSTYLE)&WS_EX_NOREDIRECTIONBITMAP)!=0);
        invalidate(t,"surface geometry");
    }
    refreshNeighbourJoins(&t,logical);
    return true;
}
void moveTileWindow(Tile &t,POINT origin)
{
    RECT logical{origin.x,origin.y,origin.x+widthOf(t.rect),origin.y+heightOf(t.rect)};
    positionTileWindow(t,logical,false,false);
}
#include "bar_reorder.hpp"
void expansionFrame(bool finish=false)
{
    if(hoverRects.empty()){setTick(TimerHoverExpansion,false,0);return;}
    const double now=preciseMs();
    float progress=1.f;
    for(auto &move:hoverRects){
        float own=finish?1.f:std::clamp(float(now-(move.start?move.start:expansionStart))/190.f,0.f,1.f);
        if(&move==&hoverRects.front() || own<progress)progress=own;
        // Cubic ease-out: quick to respond, long gentle settle.
        float eased=1-(1-own)*(1-own)*(1-own);
        auto coordinate=[&](LONG a,LONG b){return LONG(std::lround(a+(b-a)*eased));};
        RECT box{coordinate(move.from.left,move.to.left),coordinate(move.from.top,move.to.top),
                 coordinate(move.from.right,move.to.right),coordinate(move.from.bottom,move.to.bottom)};
        positionTileWindow(*move.tile,box,harness,true);
    }
    trayGhost.raise();
    if(progress>=1){
        hoverRects.clear();setTick(TimerHoverExpansion,false,0);
        for(auto &t:tiles)if(t->backdropStale && t->visible)invalidate(*t,"wallpaper position after glide");
        for(auto &t:tiles)if(t->expandedDetail && t->w.id!=expandedWidget){
            t->expandedDetail=false;invalidate(*t,"collapsed hover card");
        }
        adjustDemand();
        if(expandedWidget.empty() && !dirtySizes.empty())oneShot(TimerContentSize,16);
    }
}
void targetHoverExpansion(const std::string &id,bool animate)
{
    if(building || ending)return;
    if(id==expandedWidget && (animate || hoverRects.empty()))return;
    auto layout=arrange(current,monitors,reserved);
    expandedWidget=!id.empty() && expandedPlacement(layout,current,monitors,reserved,id)?id:"";
    hoverRects.clear();
    auto target=[&](Tile &tile,RECT box){
        if(!EqualRect(&tile.rect,&box))hoverRects.push_back({&tile,tile.rect,box});
    };
    for(auto &[key,back]:dockBackings)
        target(*back,continuousBand(current,int(key.first),monitors[key.first],reserved,layout,key.second));
    for(auto &entry:layout){
        auto item=std::find_if(tiles.begin(),tiles.end(),[&](auto &t){return t->w.id==entry.w->id;});
        if(item==tiles.end())continue;
        auto &t=**item;
        if(t.w.id==expandedWidget){t.expandedDetail=true;invalidate(t,"expanded hover card");}
        else if(EqualRect(&t.rect,&entry.rect))t.expandedDetail=false;
        target(t,entry.rect);
    }
    expansionStart=preciseMs();
    if(animate && !hoverRects.empty())setTick(TimerHoverExpansion,true,16);
    else expansionFrame(true);
}
void beginPointer(Tile &t, POINT p,bool rightButton=false)
{
    if(t.w.through || t.dockBacking || locked || screenOff || t.screen>=monitors.size()) return;
    if(t.w.type=="nowPlaying"){
        POINT client=p;ScreenToClient(t.hwnd,&client);
        t.pressedPlaybackButton=t.playbackButtonAt(client);
    }
    if (pointerOwner)
        cancelPointer(*pointerOwner);
    if (!GetWindowRect(t.hwnd, &t.dragOrigin))
        return;
    auto bounds=tileWindowBounds(t);
    t.dragOrigin.left+=t.rect.left-bounds.left;t.dragOrigin.top+=t.rect.top-bounds.top;
    t.dragOrigin.right=t.dragOrigin.left+widthOf(t.rect);t.dragOrigin.bottom=t.dragOrigin.top+heightOf(t.rect);
    t.resizeAxes=desktopResizeGrip(t,p,t.dragOrigin,rightButton);
    if(rightButton && !t.resizeAxes)return;
    t.rightResize=rightButton;
    if(t.resizeAxes){
        t.resizeGpuCount=int(sensors.gpu.size());
        if(!t.resizeGpuCount && !sensors.has("gpu") && (t.w.type=="gpu" || t.w.type=="system")){
            Sensors inventory;
            inventory.adapters();
            t.resizeGpuCount=int(inventory.gpu.size());
        }
        t.resizeTaskCount=t.w.type=="tasks"?int(tileGroups(tasks,t.w,t.screen).size()):0;
        if(t.w.type=="cores"){
            if(sensors.coreMap.empty())sensors.topology();
            t.resizeCoreCount=int(t.w.logical?sensors.threads.size():sensors.coreMap.size());
            if(t.w.logical && !t.resizeCoreCount)
                for(const auto &core:sensors.coreMap)t.resizeCoreCount+=int(core.size());
        }
    }
    const auto &originDisplay=monitors[t.screen];
    t.measuredDragDpi=0;
    t.dragDesktopSize=freeSize(t.w,freePlacementArea(t.w.positionReference,originDisplay),originDisplay.dpi);
    if (edgeWidget(t.w))
    {
        const bool clock = t.w.type == "clock";
        t.dragDesktopSize = {clock ? 352 : 256, clock ? 152 : 112};
        for (const auto &record : current.doc.get("widgets").array)
            if (record.get("id").str() == t.w.id)
            {
                t.dragDesktopSize.cx = std::clamp(record.get("desktopWidth").integer(t.dragDesktopSize.cx),16,8192);
                t.dragDesktopSize.cy = std::clamp(record.get("desktopHeight").integer(t.dragDesktopSize.cy),16,4320);
                break;
            }
    }
    t.dragPreview = t.dragOrigin;
    t.dragModifiers = 0;
    pointerOwner = &t;
    t.dragStart = t.lastPointer = p;
    t.pressed = true;
    t.dragged = false;
    // Pressing a tray icon starts an icon press (click or drag to the overflow), not a widget move.
    t.trayPressCell=0;t.trayIconDrag=false;
    if(trayHost(t.w) && !rightButton && !t.resizeAxes){
        POINT client=p;ScreenToClient(t.hwnd,&client);
        int cell=t.trayCellAt(client);
        if(cell>0)t.trayPressCell=cell;
    }
    if (!harness)
    {
        SetCapture(t.hwnd);
        // A non-activating window may only receive captured mouse input inside the foreground window.
        SetTimer(t.hwnd, PointerFallback, 32, nullptr);
    }
}
bool resizeChangesDemand(const Tile &t,const RECT &from,const RECT &to)
{
    if(!t.visible || !t.resizeAxes || !t.dragged)return false;
    const auto &type=t.w.type;
    if(type!="system" && type!="gpu" && type!="cpu" && type!="nowPlaying")return false;
    return readoutDemand(t.w,readoutBody(t,from),t.resizeGpuCount)!=
           readoutDemand(t.w,readoutBody(t,to),t.resizeGpuCount);
}
void updateContentPlacement(bool duringDrag=false);
// After a tray icon drag the arrow hides again if the overflow is still empty.
void endTrayDrag(Tile &t)
{
    if(!trayDragging)return;
    trayDragging=false;
    dirtySizes.insert(t.w.id);oneShot(TimerContentSize,16);
    invalidate(t,"tray icon drag ended");
}
// Picking a widget up eases it to the lifted look (and back on drop or cancel). With Windows
// animations off or high contrast on, the change is immediate.
uint64_t dragLifts = 0;
void liftTile(Tile &t,bool on)
{
    if(!t.hwnd)return;
    if(on)dragLifts++;
    const bool animate=allowsWidgetAnimation(t);
    if(t.layer.lift(compositor,on,animate)){
        // The highlight overlay also brightens while the tile is held.
        t.layer.fade(compositor,on?1.f:t.glow,on?1.f:t.targetGlow,false,on?std::min(2.f,highlightStrength()*1.8f):highlightStrength());
        if(!on)t.glow=t.targetGlow;
        return;
    }
    // Layered and redirected tiles present their alpha on the next paint.
    invalidate(t,on?"drag lift":"drag drop");
}
void trackPointer(Tile &t, POINT p, unsigned modifiers = dragModifierKeys())
{
    if (!t.pressed || (t.lastPointer.x == p.x && t.lastPointer.y == p.y && t.dragModifiers == modifiers))
        return;
    const bool wasLifted=tileLifted(t);
    t.lastPointer = p;
    t.dragModifiers = modifiers;
    if(t.trayPressCell>0){
        // A tray icon is dragged on its own; the widget stays where it is.
        auto dpi=monitors[t.screen].dpi;
        if(!t.trayIconDrag && (std::abs(p.x-t.dragStart.x)>GetSystemMetricsForDpi(SM_CXDRAG,dpi) ||
                               std::abs(p.y-t.dragStart.y)>GetSystemMetricsForDpi(SM_CYDRAG,dpi))){
            t.trayIconDrag=true;
            SetCursor(LoadCursor(nullptr,IDC_HAND));
            if(!harness && size_t(t.trayPressCell-1)<t.trayShown.size())trayGhost.show(t.trayShown[size_t(t.trayPressCell-1)].pixels,p);
            // Reveal the arrow as a drop target when the overflow is empty (the bar grows by one cell).
            const bool hadArrow=trayArrowVisible();
            trayDragging=true;
            if(!hadArrow){dirtySizes.insert(t.w.id);updateContentPlacement(true);trayGhost.raise();}
            invalidate(t,"tray icon drag");
        }
        if(t.trayIconDrag)trayGhost.move(p);
        return;
    }
    if(!t.w.allowDrag)return;
    LONG dx = p.x - t.dragStart.x, dy = p.y - t.dragStart.y;
    if (!t.dragged)
    {
        auto dpi = monitors[t.screen].dpi;
        if (std::abs(dx) <= GetSystemMetricsForDpi(SM_CXDRAG, dpi) &&
            std::abs(dy) <= GetSystemMetricsForDpi(SM_CYDRAG, dpi))
            return;
        if(!expandedWidget.empty() || !hoverRects.empty()){
            targetHoverExpansion("",false);
            t.dragOrigin=t.dragPreview=t.rect;
        }
        t.dragged = true;
        if(!t.resizeAxes)beginJoinedDrag(t);
        if (!harness)
        {
            dragEscapeRegistered = RegisterHotKey(control, DragEscape, MOD_NOREPEAT, VK_ESCAPE) != FALSE;
            SetCursor(LoadCursor(nullptr, pointerDragCursor(t.resizeAxes)));
        }
        if(!wasLifted && tileLifted(t))liftTile(t,true);
    }
    if(t.resizeAxes){
        auto desired=desktopResize(t,p,modifiers).rect;
        if(!EqualRect(&desired,&t.dragPreview)){
            bool refresh=resizeChangesDemand(t,t.dragPreview,desired);
            positionTileWindow(t,desired,false,false);
            t.dragPreview=desired;
            // A snapped preview has already changed the visible rows before mouse-up.
            if(refresh)adjustDemand();
        }
        return;
    }
    const auto site = dragDropSite(t,p,modifiers);
    RECT desired = t.dragOrigin;
    if (barReorderTrack(t,p,site,desired))
    {
        // Reordered live along a bar: neighbours open the gap (bar_reorder.hpp).
        if (!harness) hideDragSnapGuides();
    }
    else if (site.screen >= 0 && site.surface != "top" && site.surface != "dock")
    {
        const auto &display = monitors[site.screen];
        const auto placement = freeDrop(t,p,display,modifiers);
        desired = placement.rect;
        if (!harness)
            showDragSnapGuides(placement.area,placement.guides.x,placement.guides.y,display.dpi);
    }
    else
    {
        if (!harness) hideDragSnapGuides();
        auto backing=dockBackings.find({t.screen,t.w.surface});
        if(continuousItem(current,t.w) && backing!=dockBackings.end() && PtInRect(&backing->second->rect,p)){
            if(verticalDock(current,t.w.surface))dx=0;else dy=0;
        }
        OffsetRect(&desired,dx,dy);
    }
    // Joined cards follow on the same display and surface unless Ctrl tears this one off.
    const bool together=site.screen==int(t.screen) && site.surface==t.w.surface && !(modifiers&DetachCard);
    moveDraggedGroup(t,desired,together);
}
void releasePointer(Tile &t)
{
    const bool lifted=tileLifted(t);
    t.pressed = t.dragged = false;
    pointerOwner = nullptr;
    if(lifted)liftTile(t,false);
    if (!dirtySizes.empty() && !building && !ending) oneShot(TimerContentSize,16);
    if (!harness)
    {
        hideDragSnapGuides();
        KillTimer(t.hwnd, PointerFallback);
        if (dragEscapeRegistered)
            UnregisterHotKey(control, DragEscape);
        dragEscapeRegistered = false;
        if (GetCapture() == t.hwnd)
            ReleaseCapture();
    }
}
void cancelPointer(Tile &t)
{
    if (!t.pressed)
        return;
    t.trayPressCell=0;t.trayIconDrag=false;trayGhost.hide();
    bool moved = t.dragged;
    if(trayDragging){trayDragging=false;dirtySizes.insert(t.w.id);oneShot(TimerContentSize,16);}
    bool restoreDemand=!ending && !building && !locked && !screenOff && resizeChangesDemand(t,t.dragPreview,t.rect);
    releasePointer(t);
    if(restoreDemand)adjustDemand();
    if (moved && !ending && !building && !barReorderCancel(t))
        moveTileWindow(t, {t.dragOrigin.left, t.dragOrigin.top});
    barReorder.clear();
    SetRectEmpty(&t.dragPreview);
    if (!ending && !building) endJoinedDrag(t);
    else t.dragGroup.clear();
}

bool dropOnTrayPanel(POINT screen)
{
    // The overflow flyout is Panels.exe's "tray" panel, titled "Desktop Studio · <profile key>.tray".
    HWND root=GetAncestor(WindowFromPoint(screen),GA_ROOT);
    wchar_t title[256]{};
    if(!root || !GetWindowTextW(root,title,256))return false;
    std::wstring text=title;
    return text.rfind(L"Desktop Studio",0)==0 && text.size()>5 && text.compare(text.size()-5,5,L".tray")==0;
}
void finishTrayIconPress(Tile &t,POINT p)
{
    const int pressed=t.trayPressCell;
    const bool dragged=t.trayIconDrag;
    t.trayPressCell=0;t.trayIconDrag=false;
    trayGhost.hide();
    releasePointer(t);
    endTrayDrag(t);
    if(pressed<1 || size_t(pressed-1)>=t.trayShown.size())return;
    const auto icon=t.trayShown[size_t(pressed-1)];
    POINT client=p;ScreenToClient(t.hwnd,&client);
    const int target=t.trayCellAt(client);
    if(!dragged){
        if(target==pressed)activate(t,p);
        return;
    }
    // Dropped on the ^ arrow or into the open overflow flyout: hide the icon in the overflow.
    if(target==0 || dropOnTrayPanel(p)){
        if(TrayIconSource::writeOverride(trayIcons.overridesPath,icon.path,false))refreshTrayIcons();
        return;
    }
    // Dropped on another icon on the bar: move it to that place.
    if(target>0 && target!=pressed && size_t(target-1)<t.trayShown.size()){
        std::vector<std::wstring> current;
        for(auto &shown:trayIcons.icons)current.push_back(trayBaseName(shown.path));
        if(TrayIconSource::writeOrder(trayIcons.overridesPath,current,icon.path,t.trayShown[size_t(target-1)].path))refreshTrayIcons();
    }
}
void finishPointer(Tile &t, POINT p, unsigned modifiers = dragModifierKeys())
{
    if(t.trayPressCell>0){finishTrayIconPress(t,p);return;}
    trackPointer(t, p, modifiers);
    bool moved = t.dragged;
    bool restoreDemand=resizeChangesDemand(t,t.dragPreview,t.rect);
    releasePointer(t);
    if (!moved)
    {
        SetRectEmpty(&t.dragPreview);
        POINT client=p;ScreenToClient(t.hwnd,&client);
        if(!t.resizeAxes && !t.rightResize && tileContainsClient(t,client))activate(t,p);
        return;
    }
    if (!saveDrop(t, p, modifiers)){
        if(restoreDemand)adjustDemand();
        if(!barReorderCancel(t))moveTileWindow(t, {t.dragOrigin.left, t.dragOrigin.top});
    }
    else barReorderSettle(t);
    barReorder.clear();
    SetRectEmpty(&t.dragPreview);
    // Members the drop did not store go back to where they were.
    endJoinedDrag(t);
}
void updatePin(const Tile &tile, const Task *app)
{
    std::string bytes;
    if (!readBytes(layoutFile, bytes))
        return;
    try
    {
        auto doc = profileFrom(bytes).doc;
        auto &widgets = doc["widgets"].array;
        if (!app)
        {
            widgets.erase(
                std::remove_if(widgets.begin(), widgets.end(),
                               [&](const Value &item) { return item.get("id").str() == tile.w.id; }),
                widgets.end());
        }
        else
        {
            const auto path = utf8(app->path);
            for (const auto &item : widgets)
                if (item.get("surface").str() == "dock" &&
                    item.get("monitor").integer() == int(tile.screen) &&
                    _wcsicmp(wide(item.get("path").str()).c_str(), app->path.c_str()) == 0)
                    return;
            Value launcher;
            launcher["id"] = "pinned-" + std::to_string(GetTickCount64());
            launcher["type"] = "launcher";
            launcher["surface"] = "dock";
            launcher["group"] = tile.w.group;
            launcher["monitor"] = int(tile.screen);
            launcher["monitorDevice"] = utf8(monitors[tile.screen].name);
            for(const char *mode:{"widthMode","heightMode","barWidthMode","barHeightMode"})launcher[mode]="content";
            launcher["width"] = 92;
            launcher["height"] = 32;
            launcher["path"] = path;
            auto name = filebase(app->path);
            auto suffix = name.find_last_of(L'.');
            launcher["label"] = utf8(name.substr(0, suffix));
            widgets.push_back(std::move(launcher));
        }
        if (writeAtomic(layoutFile, json::dump(doc)))
            PostMessageW(control, Changed, 0, 0);
    }
    catch (...)
    {
    }
}
// Sets one field of one widget in the saved profile; the directory watch then reloads it.
bool setWidgetValue(const std::string &id,const char *key,bool value)
{
    try{
        std::string latest;
        if(!readBytes(layoutFile,latest))return false;
        auto doc=json::parse(latest);
        for(auto &widget:doc["widgets"].array){
            if(widget.get("id").str()!=id)continue;
            widget[key]=value;
            if(!writeAtomic(layoutFile,json::dump(doc)))return false;
            PostMessageW(control,Changed,0,0);
            return true;
        }
    }catch(...){}
    return false;
}
bool setDragAllowed(const std::string &id,bool allowed){return setWidgetValue(id,"allowDrag",allowed);}
// Commands every widget's menu offers (ids 10–13 and 6), after its own items.
enum WidgetMenuCommand { MenuLock=10, MenuEdit=11, MenuFront=12, MenuHide=13, MenuCloseAll=6 };
void appendWidgetCommands(HMENU menu,const Tile &t)
{
    AppendMenuW(menu,MF_STRING,MenuEdit,L"Edit in Desktop Studio");
    // Locked widgets stay where they are: no dragging and no resizing.
    AppendMenuW(menu,MF_STRING|(t.w.allowDrag?MF_UNCHECKED:MF_CHECKED),MenuLock,L"Lock position");
    if(t.w.surface=="desktop" && t.hwnd && (GetWindowLongPtrW(t.hwnd,GWL_STYLE)&WS_CHILD))
        AppendMenuW(menu,MF_STRING,MenuFront,L"Bring to front");
    AppendMenuW(menu,MF_STRING,MenuHide,L"Hide this widget");
    AppendMenuW(menu,MF_SEPARATOR,0,nullptr);
    AppendMenuW(menu,MF_STRING,MenuCloseAll,L"Close desktop widgets");
}
// Studio has no way yet to open on a given widget, so "Edit" opens (or raises) the editor;
// --select names the widget for an editor that supports it.
void editWidgetInStudio(const Tile &t)
{
    if(tray.activateEditor())return;
    launchExe(join(binDir(),L"Studio.exe"),L"--profile "+quote(layoutFile)+L" --select "+quote(wide(t.w.id)));
}
bool runWidgetCommand(Tile &t,int command)
{
    switch(command){
    case MenuLock:setDragAllowed(t.w.id,!t.w.allowDrag);return true;
    case MenuEdit:editWidgetInStudio(t);return true;
    case MenuFront:
        // Above the other desktop widgets (and below windows, as desktop widgets always are).
        if(t.hwnd && (GetWindowLongPtrW(t.hwnd,GWL_STYLE)&WS_CHILD))
            SetWindowPos(t.hwnd,HWND_TOP,0,0,0,0,SWP_NOMOVE|SWP_NOSIZE|SWP_NOACTIVATE);
        return true;
    case MenuHide:setWidgetValue(t.w.id,"enabled",false);return true;
    case MenuCloseAll:PostMessageW(control,WM_CLOSE,0,0);return true;
    }
    return false;
}
void tileMenu(Tile &t, POINT p)
{
    if(trayHost(t.w)){
        // Right-clicking a tray icon opens that app's own menu, as on the Windows taskbar.
        POINT client=p;ScreenToClient(t.hwnd,&client);
        int cell=t.trayCellAt(client);
        if(cell>0 && size_t(cell-1)<t.trayShown.size()){
            const auto icon=t.trayShown[size_t(cell-1)];
            // The app's own menu is opened from a worker; trayIconFallbackMenu follows if no button matched.
            if(!startTrayAction(t,icon,true,p))trayIconFallbackMenu(t,icon,p);
            return;
        }
    }
    HWND owner=t.hwnd;
    if(t.w.type=="tasks" && t.screen<monitors.size()){
        // Right-clicking an app button opens that app's own menu, as on the Windows taskbar.
        auto gs=tileGroups(tasks,t.w,t.screen);
        TaskButtonLayout layout(t,int(gs.size()));
        const auto window=tileWindowBounds(t);
        const int index=layout.hit({p.x-window.left,p.y-window.top},int(gs.size()));
        if(index>=0 && size_t(index)<gs.size()){
            const auto group=gs[size_t(index)];
            const Task app=group.front();
            const bool launch=taskAppLaunchable(app);
            const std::string pinned=launch?pinnedLauncherFor(current,t.screen,app.path):std::string();
            const bool minimized=std::all_of(group.begin(),group.end(),[](const Task &w){return IsIconic(w.handle)!=FALSE;});
            auto menu=CreatePopupMenu();
            if(launch){
                AppendMenuW(menu,MF_STRING,20,taskAppName(app).c_str());
                AppendMenuW(menu,MF_SEPARATOR,0,nullptr);
            }
            if(group.size()>1)AppendMenuW(menu,MF_STRING,21,(L"Show "+std::to_wstring(group.size())+L" windows").c_str());
            AppendMenuW(menu,MF_STRING,22,minimized?(group.size()>1?L"Restore all windows":L"Restore"):
                                                   (group.size()>1?L"Minimize all windows":L"Minimize"));
            if(launch){
                AppendMenuW(menu,MF_STRING,23,pinned.empty()?L"Pin to dock":L"Unpin from dock");
                AppendMenuW(menu,MF_STRING,24,L"Open file location");
            }
            auto more=CreatePopupMenu();
            AppendMenuW(more,MF_STRING,2,L"All running windows");
            AppendMenuW(more,MF_SEPARATOR,0,nullptr);
            appendWidgetCommands(more,t);
            AppendMenuW(menu,MF_POPUP,reinterpret_cast<UINT_PTR>(more),L"Desktop Studio");
            AppendMenuW(menu,MF_SEPARATOR,0,nullptr);
            AppendMenuW(menu,MF_STRING,25,group.size()>1?L"Close all windows":L"Close window");
            UINT flags=TPM_RETURNCMD|TPM_RIGHTBUTTON;
            if(edgeWidget(t.w) && surfaceSide(current,t.w.surface)==ABE_BOTTOM)flags|=TPM_BOTTOMALIGN;
            int c=trackTileMenu(t,menu,flags,p);
            DestroyMenu(menu);
            if(!IsWindow(owner) || GetWindowLongPtrW(owner,GWLP_USERDATA)!=reinterpret_cast<LONG_PTR>(&t))return;
            if(runWidgetCommand(t,c))return;
            switch(c){
            case 20:ShellExecuteW(nullptr,L"open",app.path.c_str(),nullptr,nullptr,SW_SHOWNORMAL);break;
            case 21:menuTasks(t,p,false);break;
            case 22:
                for(const auto &w:group)ShowWindowAsync(w.handle,minimized?SW_RESTORE:SW_MINIMIZE);
                if(minimized)SetForegroundWindow(group.front().handle);
                break;
            case 23:
                if(pinned.empty())updatePin(t,&app);
                else for(auto &other:tiles)if(other->w.id==pinned){updatePin(*other,nullptr);break;}
                break;
            case 24:showTaskFileLocation(app);break;
            case 25:closeTaskWindows(group);break;
            case 2:menuTasks(t,p,true);break;
            }
            return;
        }
    }
    auto m = CreatePopupMenu();
    std::vector<Task> pinnable;
    if (t.w.type == "tasks")
    {
        HMENU pins = CreatePopupMenu();
        for (auto &group : tileGroups(tasks, t.w, t.screen))
        {
            auto &app = group.front();
            if (GetFileAttributesW(app.path.c_str()) == INVALID_FILE_ATTRIBUTES ||
                _wcsicmp(filebase(app.path).c_str(), L"ApplicationFrameHost.exe") == 0)
                continue;
            pinnable.push_back(app);
            AppendMenuW(pins, MF_STRING, 1000 + pinnable.size() - 1, app.title.c_str());
        }
        if (!pinnable.empty())
            AppendMenuW(m, MF_POPUP, reinterpret_cast<UINT_PTR>(pins), L"Pin app to this dock");
        else
            DestroyMenu(pins);
    }
    if (t.w.type == "launcher" && t.w.surface == "dock" && !t.w.path.empty())
        AppendMenuW(m, MF_STRING, 7, L"Unpin from dock");
    if (t.w.type == "tasks")
        AppendMenuW(m, MF_STRING, 2, L"All running windows");
    if (t.w.type == "volume")
        AppendMenuW(m, MF_STRING, 9, L"Mute or unmute");
    if (t.w.type == "volume")
        AppendMenuW(m, MF_STRING, 3, L"Sound and output devices");
    if (t.w.type == "nowPlaying" || t.w.type == "lyrics")
    {
        AppendMenuW(m, MF_STRING, 14, L"Play or pause");
        AppendMenuW(m, MF_STRING, 4, L"Previous track");
        AppendMenuW(m, MF_STRING, 5, L"Next track");
        AppendMenuW(m, MF_STRING, 8, L"Reconnect player");
    }
    if (t.w.type == "clock" || t.w.type == "date")
        AppendMenuW(m, MF_STRING, 15, L"Date and time settings");
    if (GetMenuItemCount(m) > 0)
        AppendMenuW(m, MF_SEPARATOR, 0, nullptr);
    appendWidgetCommands(m, t);
    UINT menuFlags = TPM_RETURNCMD | TPM_RIGHTBUTTON;
    if (edgeWidget(t.w) && surfaceSide(current, t.w.surface) == ABE_BOTTOM) menuFlags |= TPM_BOTTOMALIGN;
    int c = trackTileMenu(t, m, menuFlags, p);
    DestroyMenu(m);
    if(!IsWindow(owner) || GetWindowLongPtrW(owner,GWLP_USERDATA)!=reinterpret_cast<LONG_PTR>(&t))return;
    if(runWidgetCommand(t,c))return;
    if (c == 14)
        helpers.command("playpause");
    if (c == 15)
        ShellExecuteW(nullptr, L"open", L"ms-settings:dateandtime", nullptr, nullptr, SW_SHOWNORMAL);
    if (c == 2)
        menuTasks(t, p, true);
    if (c == 3)
        ShellExecuteW(nullptr, L"open", L"ms-settings:sound", nullptr, nullptr, SW_SHOWNORMAL);
    if(c==9)volume.toggle();
    if (c == 4 || c == 5)
        helpers.command(c == 4 ? "previous" : "next");
    if (c == 6)
        PostMessageW(control, WM_CLOSE, 0, 0);
    if (c == 7)
        updatePin(t, nullptr);
    if (c == 8)
    {
        helpers.reconnectPlayer();
        adjustDemand();
    }
    if (c >= 1000 && size_t(c - 1000) < pinnable.size())
        updatePin(t, &pinnable[c - 1000]);
}
void finishRightResize(Tile &t,POINT p)
{
    trackPointer(t,p);
    const bool moved=t.dragged;
    finishPointer(t,p);
    if(!moved && !harness)tileMenu(t,p);
}
void hover(Tile &t, bool on)
{
    if (t.hover == on)
        return;
    t.hover = on;
    if(t.w.type!="tasks")refreshFrost(t);
    const bool animate=allowsWidgetAnimation(t);
    if(t.w.hoverExpansion!="off" && t.visible && !pointerOwner && !building && !ending){
        if(on)targetHoverExpansion(t.w.id,animate);
        else if(expandedWidget==t.w.id && !noteIsEditing(t.w.id))targetHoverExpansion("",animate);
    }
    if(t.w.type=="tasks" || t.w.type=="nowPlaying")return;
    t.targetGlow = on ? 1.f : 0.f;
    if (t.layer.fade(compositor, t.glow, t.targetGlow, animate, highlightStrength()))
    {
        t.glow = t.targetGlow;
        t.reason = "compositor hover";
        return;
    }
    if (animate)
    {
        t.anim = GetTickCount64();
        SetTimer(t.hwnd, 1, 16, nullptr);
    }
    else
    {
        t.glow = t.targetGlow;
        invalidate(t, "pointer");
    }
}
#include "bar_accessibility.hpp"
void barChildrenChanged(HWND tile){BarAccess::childrenChanged(tile);}
void useRedirectedWindow(Tile &t);
LRESULT CALLBACK tileProc(HWND w, UINT msg, WPARAM wp, LPARAM lp)
{
    auto *t = (Tile *)GetWindowLongPtrW(w, GWLP_USERDATA);
    if (msg == WM_NCCREATE)
    {
        t = (Tile *)((CREATESTRUCTW *)lp)->lpCreateParams;
        t->hwnd = w;
        SetWindowLongPtrW(w, GWLP_USERDATA, (LONG_PTR)t);
    }
    if (!t)
        return DefWindowProcW(w, msg, wp, lp);
    switch (msg)
    {
    case WM_SYSCOMMAND:
        // Bars and pinned widgets cannot be minimized, by Show desktop or anything else.
        if ((wp & 0xFFF0) == SC_MINIMIZE && (edgeWidget(t->w) || t->w.surface == "pinned" || t->dockBacking)) return 0;
        break;
    case WM_SIZE:
        if (wp == SIZE_MINIMIZED && (edgeWidget(t->w) || t->w.surface == "pinned" || t->dockBacking))
            PostMessageW(control, ShowDesktopGuard::KeepSurfaces, 0, 0);
        break;
    case WM_MEASUREITEM:
        if(openTaskMenu && lp && openTaskMenu->measure(*reinterpret_cast<MEASUREITEMSTRUCT*>(lp)))return TRUE;
        break;
    case WM_DRAWITEM:
        if(openTaskMenu && lp && openTaskMenu->paint(*reinterpret_cast<DRAWITEMSTRUCT*>(lp)))return TRUE;
        break;
    case WM_MENUCHAR:
        if(openTaskMenu && openTaskMenu->menu==reinterpret_cast<HMENU>(lp))return openTaskMenu->findInitial(LOWORD(wp));
        break;
    case WM_ERASEBKGND:
        return 1;
    case WM_PAINT:
        paint(*t);
        return 0;
    case UseRedirected:
        useRedirectedWindow(*t);
        return 0;
    case WM_MOUSEACTIVATE:
        return MA_NOACTIVATE;
    case WM_DPICHANGED:
    case WM_DPICHANGED_AFTERPARENT:
        // A drag crossing monitors applies the destination DPI on drop.
        if (!harness && !building && !ending && !t->pressed)
            oneShot(TimerLayout, 80);
        return 0;
    case WM_NCHITTEST: {
        POINT p{GET_X_LPARAM(lp),GET_Y_LPARAM(lp)};
        ScreenToClient(w,&p);
        if(!tileContainsClient(*t,p))return HTTRANSPARENT;
        break;
    }
    case WM_SETCURSOR: {
        POINT point{};
        const unsigned axes=t->pressed?t->resizeAxes:
            (LOWORD(lp)==HTCLIENT && GetCursorPos(&point)?desktopResizeGrip(*t,point,t->rect):0);
        if ((axes || t->dragged) && !harness)
        {
            SetCursor(LoadCursor(nullptr, pointerDragCursor(axes)));
            return TRUE;
        }
        break;
    }
    case WM_MOUSEMOVE: {
        const POINT local{GET_X_LPARAM(lp),GET_Y_LPARAM(lp)};
        if(!tileContainsClient(*t,local)){
            if(t->hover)SendMessageW(w,WM_MOUSELEAVE,0,0);
            if(t->pressed)trackPointer(*t,pointerPosition(w,lp));
            return 0;
        }
        if(t->w.type=="tasks")taskHints.move(*t,wp,lp);
        if(t->w.type=="nowPlaying"){
            auto previous=t->playbackButtonAt(t->playbackPointer);
            t->playbackPointer={GET_X_LPARAM(lp),GET_Y_LPARAM(lp)};
            if(previous!=t->playbackButtonAt(t->playbackPointer))invalidate(*t,"playback button hover");
        }
        if(trayHost(t->w)){
            auto previous=t->trayCellAt(t->playbackPointer);
            const int section=t->areaSectionAt(t->playbackPointer);
            t->playbackPointer={GET_X_LPARAM(lp),GET_Y_LPARAM(lp)};
            if(previous!=t->trayCellAt(t->playbackPointer) || section!=t->areaSectionAt(t->playbackPointer))invalidate(*t,"tray icon hover");
        }
        if (!t->hover)
        {
            TRACKMOUSEEVENT tr{sizeof(tr), TME_LEAVE, w, 0};
            TrackMouseEvent(&tr);
            hover(*t, true);
        }
        if (t->pressed)
            trackPointer(*t, pointerPosition(w, lp));
        return 0;
    }
    case WM_MOUSELEAVE:
        if(t->w.type=="nowPlaying"){
            bool wasOverButton=t->playbackButtonAt(t->playbackPointer)>=0;
            t->playbackPointer={LONG_MIN,LONG_MIN};
            if(wasOverButton)invalidate(*t,"playback button leave");
        }
        if(trayHost(t->w)){
            bool wasOverCell=t->trayCellAt(t->playbackPointer)>=0 || t->areaSectionAt(t->playbackPointer)!=0;
            t->playbackPointer={LONG_MIN,LONG_MIN};
            if(wasOverCell)invalidate(*t,"tray icon leave");
        }
        clearTaskHints(w);
        hover(*t, false);
        return 0;
    case WM_LBUTTONDOWN:
        clearTaskHints(w);
        beginPointer(*t, pointerPosition(w, lp));
        return 0;
    case WM_LBUTTONUP:
        if (t->pressed && !t->rightResize)
            finishPointer(*t, pointerPosition(w, lp));
        return 0;
    case WM_RBUTTONDOWN:
        clearTaskHints(w);
        beginPointer(*t,pointerPosition(w,lp),true);
        t->handledRightDown=t->pressed && t->rightResize;
        if(t->handledRightDown)return 0;
        break;
    case WM_RBUTTONUP:
        if(t->handledRightDown){
            t->handledRightDown=false;
            if(t->pressed && t->rightResize)finishRightResize(*t,pointerPosition(w,lp));
            return 0;
        }
        break;
    case WM_CANCELMODE:
    case WM_CAPTURECHANGED:
        cancelPointer(*t);
        return 0;
    case WM_GETOBJECT: {
        LRESULT answered=0;
        if(BarAccess::answer(w,wp,lp,answered))return answered;
        break;
    }
    case BarAccess::InvokeItem:
    case BarAccess::MenuItem:
        invokeTileItem(*t,int(INT_PTR(wp)),msg==BarAccess::MenuItem);
        return 0;
    case WM_KILLFOCUS:
        barKeys.lost(w);
        break;
    case WM_ACTIVATE:
        if(LOWORD(wp)==WA_INACTIVE)barKeys.lost(w);
        break;
    case WM_SYSKEYDOWN:
        if(barKeys.key(w,msg,wp))return 0;
        break;
    case WM_KEYDOWN:
        if (wp == VK_ESCAPE && t->pressed)
        {
            cancelPointer(*t);
            return 0;
        }
        if(barKeys.key(w,msg,wp))return 0;
        break;
    case WM_MOUSEWHEEL:
        if (t->w.type == "volume")
            volume.adjust(GET_WHEEL_DELTA_WPARAM(wp) / WHEEL_DELTA);
        else if(t->w.type=="brightness")brightness.adjust(GET_WHEEL_DELTA_WPARAM(wp));
        else if (t->w.type == "lyrics" && t->lyricScrollMax > 0)
        {
            float target=std::clamp(t->lyricScroll-GET_WHEEL_DELTA_WPARAM(wp)*(42.f/WHEEL_DELTA),0.f,t->lyricScrollMax);
            if(target==t->lyricScroll)return 0;
            const auto now=GetTickCount64();
            t->readingScroll.begin(t->readingScroll.at(t->lyricScroll,now),allowsWidgetAnimation(*t)?now:0);
            t->lyricScroll=target;
            if(t->readingScroll.start)startLyricFrames(w);
            invalidate(*t, "reading lyrics");
        }
        return 0;
    case WM_CONTEXTMENU: {
        clearTaskHints(w);
        POINT p;
        GetCursorPos(&p);
        tileMenu(*t, p);
        return 0;
    }
    case WM_TIMER:
        if(wp==WordFrame){
            followLyricWords(*t);
            invalidate(*t,"lyric word progress");
            return 0;
        }
        if(wp==LyricFrame){
            const auto now=GetTickCount64();
            if(!t->visible || !t->lyricMotion.remaining(now)){t->lyricMotion.start=0;t->lyricMotion.departing.clear();}
            if(!t->visible || !t->readingScroll.active(now))t->readingScroll.start=0;
            if(!t->lyricMotion.start && !t->readingScroll.start)KillTimer(w,LyricFrame);
            invalidate(*t,"lyric line transition");
            return 0;
        }
        if (wp == PointerFallback && t->pressed)
        {
            POINT p{};
            if ((GetAsyncKeyState(VK_ESCAPE) & 0x8000) || !GetCursorPos(&p))
                cancelPointer(*t);
            else if (GetAsyncKeyState(bool(GetSystemMetrics(SM_SWAPBUTTON))!=t->rightResize ? VK_RBUTTON : VK_LBUTTON) & 0x8000)
                trackPointer(*t, p);
            else
            {
                trackPointer(*t, p);
                if(t->rightResize)
                    finishRightResize(*t,p);
                else if (t->dragged)
                    finishPointer(*t, p);
                else
                    cancelPointer(*t);
            }
            return 0;
        }
        if (wp == 1)
        {
            auto now = GetTickCount64();
            float d = std::min(1.f, float(now - t->anim) / 90.f);
            t->anim = now;
            t->glow += std::clamp(t->targetGlow - t->glow, -d, d);
            if (std::abs(t->glow - t->targetGlow) < .01f)
            {
                t->glow = t->targetGlow;
                KillTimer(w, 1);
            }
            invalidate(*t, "hover transition");
        }
        return 0;
    case WM_WINDOWPOSCHANGED:
        t->nativeBackdrop.sync(w);
        moveShellEdgePaint(*t);
        if(wantsBackdropBlur(*t) && !t->nativeBlurRequested && !(reinterpret_cast<WINDOWPOS*>(lp)->flags&SWP_NOMOVE)){
            RECT placed{};GetWindowRect(w,&placed);
            const LONG slack=LONG(std::lround(6*displayAt(t->screen).dpi/96.f));
            const bool slid=!hoverRects.empty() && t->backdropAt.x!=LONG_MIN &&
                std::abs(placed.left-t->backdropAt.x)<=slack && std::abs(placed.top-t->backdropAt.y)<=slack;
            if(slid){t->backdropStale=true;t->slideSkips++;}
            else invalidate(*t,"wallpaper position");
        }
        clearTaskHints(w);
        break;
    case WM_NCDESTROY:
        barKeys.lost(w);
        BarAccess::forget(w);
        ShowDesktopGuard::unregisterAppBar(w);
        t->nativeBackdrop.close();
        t->nativeBlurRequested=false;
        clearTaskHints(w);
        if (t->pressed)
            releasePointer(*t);
        t->hwnd = nullptr;
        SetWindowLongPtrW(w, GWLP_USERDATA, 0);
        break;
    }
    return DefWindowProcW(w, msg, wp, lp);
}

void tileWindow(Tile &t, bool reveal = true)
{
    bool desktop = t.w.surface == "desktop" && !preview && !harness;
    HWND parent = desktop ? desktopParent() : nullptr;
    bool child = parent != nullptr;
    auto backing = dockBackings.find({t.screen,t.w.surface});
    if (!t.dockBacking && continuousItem(current, t.w) && backing != dockBackings.end())
        parent = backing->second->hwnd;
    bool top = edgeWidget(t.w) || t.w.surface == "pinned";
    updateCornerEnds(t,t.rect);
    auto r=tileWindowBounds(t);
    POINT p{harness ? -30000 : r.left, harness ? -30000 : r.top};
    if (child)
        ScreenToClient(parent, &p);
    bool softwareLayer=usesLayeredTile(t);
    bool alphaSurface = !softwareLayer && !t.w.through && !t.layer.failed;
    auto ex = DWORD(WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW | (top ? WS_EX_TOPMOST : 0) |
                    (softwareLayer || t.w.through ? WS_EX_LAYERED : 0) | (t.w.through ? WS_EX_TRANSPARENT : 0) |
                    (alphaSurface ? WS_EX_NOREDIRECTIONBITMAP : 0));
    HWND w = CreateWindowExW(ex, TileClass, wide(t.w.id).c_str(), child ? WS_CHILD : WS_POPUP, p.x, p.y,
                             widthOf(r), heightOf(r), parent, nullptr, instance, &t);
    if (!w)
        return;
    if (t.w.through && !softwareLayer)
        SetLayeredWindowAttributes(w, 0, 255, LWA_ALPHA);
    applyTileShape(t,w,t.rect,tileRadius(t,widthOf(t.rect),heightOf(t.rect)),alphaSurface);
    // Registered like the taskbar (no space is reserved), so Show desktop leaves bars in place.
    if (top && !child && !harness && !preview)
        ShowDesktopGuard::registerAppBar(w);
    // Panels read this to keep clear of the bars: 1 = top bar, 2 = dock or taskbar.
    if (!child && (t.w.surface == "top" || t.w.surface == "dock"))
        SetPropW(w, L"DesktopStudio.Surface", reinterpret_cast<HANDLE>(INT_PTR(t.w.surface == "top" ? 1 : 2)));
    if (harness || !reveal)
        return;
    SetWindowPos(w,
                 child     ? HWND_TOP
                 : top     ? HWND_TOPMOST
                 : desktop ? HWND_BOTTOM
                           : HWND_TOP,
                 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_SHOWWINDOW);
}
void useRedirectedWindow(Tile &t)
{
    HWND old = t.hwnd;
    if (!t.layer.failed || !(GetWindowLongPtrW(old, GWL_EXSTYLE) & WS_EX_NOREDIRECTIONBITMAP))
        return;
    if (t.pressed)
        cancelPointer(t);
    bool visible = IsWindowVisible(old);
    SetWindowLongPtrW(old, GWLP_USERDATA, 0);
    t.hwnd = nullptr;
    tileWindow(t, visible);
    if (!t.hwnd)
    {
        t.hwnd = old;
        SetWindowLongPtrW(old, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(&t));
        return;
    }
    DestroyWindow(old);
    t.accessibleName.clear();
    t.hover = false;
    t.glow = t.targetGlow = 0;
    invalidate(t, "switched render target");
}
void refreshMonitors(bool preserveSizingWork)
{
    auto next=displays();
    for (auto &d:next)
    {
        d.sizingWork=d.work;
        if (preserveSizingWork)
            for (const auto &previous:monitors)
                if (previous.name==d.name && !IsRectEmpty(&previous.sizingWork)) d.sizingWork=previous.sizingWork;
    }
    monitors=std::move(next);
}
void syncDockBackings(const std::vector<Placed> &placement)
{
    // Backings of displays that are gone would otherwise keep a stale display index.
    for(auto it=dockBackings.begin();it!=dockBackings.end();)
        it=it->first.first>=monitors.size()?dockBackings.erase(it):std::next(it);
    for(size_t i=0;i<monitors.size();++i)for(const std::string surface:{"top","dock"}){
        auto key=std::make_pair(i,surface);
        RECT band=continuousBand(current,int(i),monitors[i],reserved,placement,surface);
        if(IsRectEmpty(&band)){dockBackings.erase(key);continue;}
        auto &back=dockBackings[key];
        if(!back){
            back=std::make_unique<Tile>();
            back->dockBacking=true;back->w.surface=surface;back->w.type="spacer";
            back->w.id=surface=="top"?"Desktop Studio top bar background":"Desktop Studio taskbar background";back->w.through=true;
            back->screen=i;back->rect=band;
            tileWindow(*back,false);
            back->visible=harness;
            if(!back->hwnd){dockBackings.erase(key);continue;}
            for(auto &t:tiles)
                if(t->screen==i && t->w.surface==surface && continuousItem(current,t->w) && t->hwnd)
                    SetWindowLongPtrW(t->hwnd,GWLP_HWNDPARENT,reinterpret_cast<LONG_PTR>(back->hwnd));
        }else{
            positionTileWindow(*back,band,harness,true);
        }
    }
}
// Describe the top bar surface at the middle of the target display: the shared bar background, or
// the item that spans the middle. The island grows downward out of its lower edge in its fill.
std::wstring islandBarAnchorForMonitor(size_t i,const std::vector<Display> &ds)
{
    if(i>=ds.size())return {};
    const auto &d=ds[i];
    const LONG middle=d.monitor.left+widthOf(d.monitor)/2;
    const Tile *anchor=nullptr;
    auto backing=dockBackings.find({i,std::string("top")});
    if(backing!=dockBackings.end() && backing->second->hwnd)anchor=backing->second.get();
    else for(auto &t:tiles)
        if(t->screen==i && t->w.surface=="top" && t->hwnd && t->rect.left<=middle && t->rect.right>middle){anchor=t.get();break;}
    if(!anchor || IsRectEmpty(&anchor->rect))return {};
    const auto &theme=tileTheme(anchor->w);
    wchar_t text[160];
    swprintf(text,160,L" --anchor %ld,%ld,%ld,%ld --anchor-fill %06X --anchor-opacity %d --anchor-blur %d",
             anchor->rect.left,anchor->rect.top,anchor->rect.right,anchor->rect.bottom,theme.bg&0xffffff,
             int(std::lround(materialFaceOpacity(*anchor))),wantsBackdropBlur(*anchor)?1:0);
    return text;
}
std::wstring islandAnchorArgsFor(const Profile &p,const std::vector<Display> &ds)
{
    if(p.islandMonitor=="all"){
        std::wstring args=L" --monitor all";
        int idx=resolveIslandMonitorIndex(ds,"primary");
        if(idx>=0)args+=islandBarAnchorForMonitor(size_t(idx),ds);
        return args;
    }
    if(p.islandMonitor.empty() || p.islandMonitor=="primary"){
        int idx=resolveIslandMonitorIndex(ds,"primary");
        return idx>=0?islandBarAnchorForMonitor(size_t(idx),ds):std::wstring{};
    }
    int idx=resolveIslandMonitorIndex(ds,p.islandMonitor);
    std::wstring target=(idx>=0 && idx<int(ds.size()))?ds[idx].name:wide(p.islandMonitor);
    std::wstring args=L" --monitor "+quote(target);
    if(idx>=0)args+=islandBarAnchorForMonitor(size_t(idx),ds);
    return args;
}
std::wstring islandAnchorArgs()
{
    return islandAnchorArgsFor(current,monitors);
}
void noteEdges();
void noteTilesApplied();
void reflow(bool resetEdges)
{
    if (building || ending)
        return;
    building = true;
    // An exception part-way must not leave building set: that would stop all later layout work.
    struct BuildGuard
    {
        ~BuildGuard() { building = false; }
    } buildGuard;
    hoverRects.clear();expandedWidget.clear();setTick(TimerHoverExpansion,false,0);
    if (pointerOwner)
        cancelPointer(*pointerOwner);
    if (resetEdges)
        dropEdges();
    dirtySizes.clear();
    std::map<std::string, std::pair<uint64_t, bool>> counts;
    {
        // A display was added or removed: retire the tiles first, so nothing that runs while the
        // layout is rebuilt can reach a display index that no longer exists.
        const auto next = displays();
        bool sameSet = next.size() == monitors.size();
        for (size_t i = 0; sameSet && i < next.size(); ++i)
            sameSet = next[i].handle == monitors[i].handle && next[i].name == monitors[i].name;
        if (!sameSet)
        {
            for (auto &t : tiles)
                counts[t->w.id] = {t->redraws, t->visible};
            tiles.clear();
            dockBackings.clear();
        }
    }
    refreshMonitors(!resetEdges && !edges.empty());
    if(!harness && !preview && nativeTaskbar.sync(current,monitors))
        refreshMonitors(!resetEdges && !edges.empty());
    measureBarPreferences(current,monitors,reserved);
    if (resetEdges)
    {
        createEdges();
        noteEdges();
    }
    if (!edges.empty())
        refreshMonitors(true);
    auto placement = arrange(current, monitors, reserved);
    for (auto &t : tiles)
        counts[t->w.id] = {t->redraws, t->visible};
    tiles.clear();
    dockBackings.clear();
    syncDockBackings(placement);
    // Joined desktop cards: seams closed and corners known before any window is shaped.
    auto placedJoins = prepareJoins(placement, monitors);
    if(!materialBlurAllowed() || std::none_of(current.widgets.begin(),current.widgets.end(),[](const Widget &w){
        const auto &theme=tileTheme(w);
        return w.surface=="desktop" && theme.backdropBlur && theme.backgroundOpacity<100;
    }))wallpaperCache.clear();
    for (auto &p : placement)
    {
        auto t = std::make_unique<Tile>();
        t->w = *p.w;
        t->screen = p.monitor;
        t->rect = p.rect;
        t->redraws = counts[t->w.id].first;
        t->joins = placedJoins[t->w.id];
        tileWindow(*t);
        tiles.push_back(std::move(t));
    }
    if (tiles.empty() && dockBackings.empty())
    {
        finishRetiring(true);
        compositor.close();
    }
    // After every app bar is registered: registering one makes Windows recompute all work areas.
    if(!harness && !preview){
        if(!current.hideWindowsTaskbar)hiddenTaskbarSpace.restore();
        else if(hiddenTaskbarSpace.reclaim(current,monitors))refreshMonitors(true);
    }
    building = false;
    if (harness)
    {
        for (auto &t : tiles)
            t->visible = true;
        adjustDemand();
    }
    else
    {
        visibility();
        adjustDemand();
    }
    noteTilesApplied();
    islandProcess.sync();wallpaperProcess.sync();lidFoldProcess.sync();
    qmlShellHosts.sync(); // first layout applied: start enabled QML shells and watch their folder
}
bool repositionEdges()
{
    size_t i = 0;
    bool changed = false;
    for (int mi = 0; mi < int(monitors.size()); mi++)
        for (auto surface : {"top", "dock"})
        {
            auto stored = reserved.find({mi, surface});
            if (stored == reserved.end() || i >= edges.size())
                continue;
            HWND w = edges[i++];
            int depth = edgeBandSize(current,mi,monitors[mi],surface);
            APPBARDATA d{sizeof(d)};
            d.hWnd = w;
            d.uEdge = surfaceSide(current,surface);
            d.rc = monitors[mi].monitor;
            setBandDepth(d, depth);
            SHAppBarMessage(ABM_QUERYPOS, &d);
            setQueriedBandDepth(d,current,monitors[mi],surface,depth);
            if (EqualRect(&stored->second, &d.rc))
                continue;
            SHAppBarMessage(ABM_SETPOS, &d);
            stored->second = d.rc;
            SetWindowPos(w, HWND_BOTTOM, d.rc.left, d.rc.top, widthOf(d.rc), heightOf(d.rc), SWP_NOACTIVATE);
            changed = true;
        }
    return changed;
}
void recheckEdges()
{
    if (!building && !ending && repositionEdges()) reflow(false);
}
UINT tileDestinationDpi(const Tile &t)
{
    if(t.hwnd && !harness){
        if(HMONITOR m=MonitorFromWindow(t.hwnd,MONITOR_DEFAULTTONULL)){
            for(const auto &d:monitors)
                if(d.handle==m)return d.dpi;
            using DpiFn=HRESULT(WINAPI *)(HMONITOR,int,UINT *,UINT *);
            static auto fn=reinterpret_cast<DpiFn>(GetProcAddress(GetModuleHandleW(L"shcore.dll"),"GetDpiForMonitor"));
            if(!fn)fn=reinterpret_cast<DpiFn>(GetProcAddress(LoadLibraryW(L"shcore.dll"),"GetDpiForMonitor"));
            UINT dx=96,dy=96;
            if(fn && SUCCEEDED(fn(m,0,&dx,&dy)) && dx>0)return dx;
        }
    }
    return displayAt(t.screen).dpi;
}
void resizeTileTarget(Tile &t,int width,int height)
{
    if (!t.target) return;
    const UINT dpi=tileDestinationDpi(t);
    HRESULT hr=E_FAIL;
    if(usesLayeredTile(t)) t.layered.close();
    else if (t.layer.chain)
    {
        t.appImages.clear();
        release(t.sleeve); t.sleeveKey.clear();
        release(t.material); release(t.brush); t.releaseRenderTarget();
        hr=t.layer.resize(compositor,d2d,width,height,dpi,
                          tileTheme(t.w).radius,&t.target);
        if (SUCCEEDED(hr)) hr=t.target->CreateSolidColorBrush(rgb(0),&t.brush);
    }
    else if (t.hwndTarget)
    {
        t.hwndTarget->SetDpi(float(dpi),float(dpi));
        hr=t.hwndTarget->Resize(D2D1::SizeU(width,height));
    }
    if (FAILED(hr) && hr!=E_FAIL && graphicsDeviceLost(hr)) requestGraphicsReset();
    if (FAILED(hr))
    {
        t.appImages.clear();
        release(t.sleeve); t.sleeveKey.clear();
        release(t.material); release(t.brush); t.releaseRenderTarget();
        t.layer.close();
        t.hwndTarget=nullptr;
    }
}
void updateContentPlacement(bool duringDrag)
{
    if (dirtySizes.empty() || (pointerOwner && !duringDrag) || ending || building || !expandedWidget.empty() || !hoverRects.empty()) return;
    std::set<std::string> changed;
    dirtySizes.swap(changed);
    // A display came or went and the full layout has not caught up yet: the incremental path would
    // pair tiles with the wrong display, so leave it to the full reflow.
    std::vector<HMONITOR> connected;
    EnumDisplayMonitors(nullptr,nullptr,[](HMONITOR m,HDC,LPRECT,LPARAM list)->BOOL{
        reinterpret_cast<std::vector<HMONITOR>*>(list)->push_back(m);return TRUE;},reinterpret_cast<LPARAM>(&connected));
    if (connected.size()!=monitors.size() || std::any_of(monitors.begin(),monitors.end(),[&](const Display &d){
            return std::find(connected.begin(),connected.end(),d.handle)==connected.end();})) {
        oneShot(TimerLayout,0);
        return;
    }
    if (!measureBarPreferences(current,monitors,reserved,&changed)) return;
    building=true;
    if (repositionEdges()) refreshMonitors(true);
    auto layout=arrange(current,monitors,reserved);
    for (const auto &entry:layout) {
        if (entry.w->allMonitors) continue;
        auto it=std::find_if(tiles.begin(),tiles.end(),[&](const auto &tile){return tile->w.id==entry.w->id;});
        if (it!=tiles.end() && (*it)->screen!=size_t(entry.monitor)) {
            building=false;
            oneShot(TimerLayout,0);
            return;
        }
    }
    // Content-driven size changes glide to their new bounds instead of jumping.
    BOOL clientAnimation=TRUE;
    SystemParametersInfoW(SPI_GETCLIENTAREAANIMATION,0,&clientAnimation,0);
    const bool glide=!harness && !contrast && current.animations && clientAnimation;
    std::vector<HoverRect> glides;
    std::map<std::pair<size_t,std::string>,RECT> previousBands;
    if(glide)for(auto &[key,back]:dockBackings)if(back->hwnd && back->visible)previousBands[key]=back->rect;
    syncDockBackings(layout);
    if(glide)for(auto &[key,back]:dockBackings){
        auto before=previousBands.find(key);
        if(before==previousBands.end() || EqualRect(&before->second,&back->rect))continue;
        RECT target=back->rect;
        positionTileWindow(*back,before->second,harness,true);
        glides.push_back({back.get(),before->second,target});
    }
    std::set<std::pair<std::string,size_t>> placed;
    bool geometryChanged=false;
    for (const auto &entry:layout)
    {
        placed.insert({entry.w->id,size_t(entry.monitor)});
        auto it=std::find_if(tiles.begin(),tiles.end(),[&](const auto &tile){return tile->w.id==entry.w->id && tile->screen==size_t(entry.monitor);});
        if (it==tiles.end())
        {
            auto t=std::make_unique<Tile>();
            t->w=*entry.w; t->screen=entry.monitor; t->rect=entry.rect;
            tileWindow(*t);
            t->visible=harness;
            tiles.push_back(std::move(t));
            geometryChanged=true;
            continue;
        }
        auto &t=**it;
        t.w.freeNaturalWidth=entry.w->freeNaturalWidth;t.w.freeNaturalHeight=entry.w->freeNaturalHeight;
        if(glide && t.visible && t.hwnd && !EqualRect(&t.rect,&entry.rect) && !IsRectEmpty(&t.rect)){
            glides.push_back({&t,t.rect,entry.rect});
            geometryChanged=true;
            continue;
        }
        geometryChanged|=positionTileWindow(t,entry.rect,harness,true);
    }
    auto oldCount=tiles.size();
    tiles.erase(std::remove_if(tiles.begin(),tiles.end(),[&](const auto &t){return !placed.count({t->w.id,t->screen});}),tiles.end());
    building=false;
    settleJoins();
    if(!glides.empty()){
        // The hover-expansion animator moves every glide together and finishes with adjustDemand().
        hoverRects=std::move(glides);
        expansionStart=preciseMs();
        setTick(TimerHoverExpansion,true,16);
    }
    if (geometryChanged || oldCount!=tiles.size())
    {
        if (!harness) visibility();
        adjustDemand();
    }
}
// True when two profiles differ in nothing but the text of sticky notes.
bool noteTextOnlyChange(const Value &before, const Value &after)
{
    auto strip = [](Value doc) {
        if (doc.kind == Value::Object)
        {
            auto widgets = doc.object.find("widgets");
            if (widgets != doc.object.end())
                for (auto &w : widgets->second.array)
                    if (w.kind == Value::Object && w.get("type").str() == "note")
                        w.object.erase("noteText");
        }
        return json::dump(doc);
    };
    return strip(before) == strip(after);
}
#include "reload_apply.hpp"
bool reload()
{
    std::string buf;
    DWORD error = 0;
    if (!readBytes(layoutFile, buf, lifecycle::ProfileByteLimit, &error) || buf == lastProfile)
        return false;
    try
    {
        auto next = profileFrom(qmlExclusive.effective(buf)); // layout.json, or its empty form under a QML shell
        // A sticky note's text is the only difference: update those notes in place instead of
        // rebuilding every bar and card, so saving a note does not flash the whole desktop.
        if (!lastProfile.empty() && noteTextOnlyChange(current.doc, next.doc))
        {
            current = std::move(next);
            lastProfile = buf;
            if (!harness)
                lifecycle::rememberLoaded(layoutFile, buf);
            for (auto &t : tiles)
                if (t->w.type == "note")
                    for (auto &v : current.doc.get("widgets").array)
                        if (v.get("id").str() == t->w.id)
                        {
                            auto text = wide(v.get("noteText").str());
                            if (text != t->w.noteText)
                            {
                                t->w.noteText = std::move(text);
                                queueContentSize(*t);
                                invalidate(*t, "note text");
                            }
                        }
            return true;
        }
        current = std::move(next);
    }
    catch (const std::exception &e)
    {
        // Keep showing the last good layout; say once per distinct file content why this one was not used.
        static std::string rejected;
        if (buf != rejected)
            lifecycle::log(L"profile: kept the current layout; " + filebase(layoutFile) + L" was rejected: " + wide(e.what()));
        rejected = buf;
        return false;
    }
    catch (...)
    {
        return false;
    }
    configuredTheme = current.theme;
    useSystemTheme();
    lastProfile = buf;
    if (!harness)
        lifecycle::rememberLoaded(layoutFile, buf);
    freeFonts();
    compositor.preferDiscrete = (current.gpuMode == "dgpu");
    syncRuntimeGpuSidecar();
    // Separate from the profile check: a layout failure is not a rejection of the profile. reflow
    // clears its building flag itself; retry the layout shortly instead of staying half built.
    // applyLayout keeps the existing windows (reload_apply.hpp) and rebuilds only when it must.
    try
    {
        if (compositor.wantsSwitch(compositor.preferDiscrete))
        {
            lifecycle::log(L"gpu: switching compute adapter for gpuMode=" + wide(current.gpuMode));
            resetGraphics();
        }
        else
            applyLayout();
    }
    catch (const std::exception &e)
    {
        lifecycle::log(L"layout: could not apply the profile (" + wide(e.what()) + L"); retrying");
        oneShot(TimerLayout, 1000);
    }
    return true;
}
void report()
{
    Value doc;
    doc["running"] = true;
    doc["gpuMode"] = current.gpuMode;
    doc["gpuAdapter"] = utf8(compositor.adapterName);
    doc["gpuDiscrete"] = compositor.isDiscrete;
    doc["gpuResets"] = double(graphicsResets);
    doc["islandEnabled"]=current.islandEnabled;
    doc["qmlExclusive"]=qmlExclusive.decision().exclusive;
    doc["islandProcess"]=islandProcess.handle()!=nullptr;
    doc["islandLastError"]=double(islandProcess.lastError);
    doc["islandSuspended"]=locked||screenOff;
    doc["lidFoldProcess"]=lidFoldProcess.handle()!=nullptr;
    doc["lidFoldUnsupported"]=lidFoldProcess.unsupported;    doc["widgets"].kind = Value::Array;
    for (auto &t : tiles)
    {
        Value v;
        v["id"] = t->w.id;
        v["type"] = t->w.type;
        v["visible"] = t->visible;
        v["wake"] = t->visible ? t->reason : "hidden";
        v["redraws"] = double(t->redraws);
        {
            // The three most frequent reasons this tile was redrawn, e.g. "wallpaper position 1840".
            std::vector<std::pair<uint64_t,std::string>> ranked;
            for(auto &[why,count]:t->paintCauses)ranked.push_back({count,why});
            std::sort(ranked.rbegin(),ranked.rend());
            std::string causes;
            for(size_t i=0;i<ranked.size() && i<3;i++)causes+=(i?" · ":"")+ranked[i].second+" "+std::to_string(ranked[i].first);
            v["causes"]=causes;
            v["slideSkips"]=double(t->slideSkips);
            // Material and blur source, so the Performance view can show what each surface is doing.
            const auto material=tileFaceMaterial(*t);
            v["opacity"]=double(material.opacity);
            v["blur"]=wantsBackdropBlur(*t)?(t->nativeBlurRequested?"live":"desktop"):"none";
        }
        auto names=readoutSensors(t->w,readoutBody(*t),int(sensors.gpu.size()));
        std::string provider;
        for (auto &name : names)
        {
            if (!provider.empty())
                provider += " + ";
            provider += name;
        }
        if (provider.empty())
            provider = t->w.type == "lyrics" || t->w.type == "nowPlaying" ? "media session"
                       : t->w.type == "visualizer"                        ? "audio loopback"
                       : t->w.type == "addon"                             ? t->w.addonId
                                                                          : t->w.type;
        v["provider"] = provider;
        v["intervalMs"] = !t->visible                 ? 0
                          : !names.empty()            ? 1000
                          : t->w.type == "clock"      ? (t->w.clockSeconds ? 1000 : 60000)
                          : t->w.type == "visualizer" ? videoMs
                                                      : 0;
        v["samples"] = names.empty() ? 0. : double(sensors.samples);
        doc["widgets"].array.push_back(v);
    }
    writeAtomic(join(home, L"performance.json"), json::dump(doc), false);
}
void shutdown()
{
    wallpaperCache.clear();
    if (ending)
        return;
    ending = true;
    lifecycle::hideNotice(control);
    KillTimer(control, lifecycle::NoticeTimer);
    KillTimer(control, lifecycle::WatchRetryTimer);
    KillTimer(control, GpuSettleTimer);
    if (gpuDeviceNotify)
    {
        UnregisterDeviceNotification(gpuDeviceNotify);
        gpuDeviceNotify = nullptr;
    }
    hiddenTaskbarSpace.restore();
    nativeTaskbar.close();
    islandProcess.close();
    wallpaperProcess.close();
    lidFoldProcess.close();
    qmlShellHosts.close(); // sets each stop event, waits up to 3 s, then ends what is left
    fanMonitor.stop();
    tray.close();
    taskIcons.close();
    if (pointerOwner)
        cancelPointer(*pointerOwner);
    for (auto h : hooks)
        if (h)
            UnhookWinEvent(h);
    hooks.clear();
    for (auto h : powerSubs)
        if (h)
            UnregisterPowerSettingNotification(h);
    powerSubs.clear();
    WTSUnRegisterSessionNotification(control);
    UnregisterHotKey(control, 1);
    helpers.close();
    if (taskbarConsumer)
    {
        CloseHandle(taskbarConsumer);
        taskbarConsumer = nullptr;
    }
    brightness.close();
    startKey.stop();
    osdGuard.stop();
    showDesktopGuard.stop();
    if(brightnessNotify){UnregisterPowerSettingNotification(brightnessNotify);brightnessNotify=nullptr;}
    volume.enable(false, control);
    sensors.configure({});
    finishRetiring(true);
    tiles.clear();
    dockBackings.clear();
    dropEdges();
    for (int i = 0; i < 32; i++)
        if (timers[i])
            setTick(i, false, 0);
    freeFonts();
    compositor.close();
    release(dw);
    release(d2d);
    writeAtomic(join(home, L"performance.json"), "{\"running\":false,\"widgets\":[]}");
    DestroyWindow(control);
}
void CALLBACK winEvent(HWINEVENTHOOK, DWORD event, HWND w, LONG object, LONG child, DWORD, DWORD)
{
    // Each window keeps its own input language: re-read it for the app that came to the front.
    if(event==EVENT_SYSTEM_FOREGROUND && keyboardInput && control && !ending)oneShot(TimerKeyboard,60);
    if(control && !ending && !harness && !preview && current.hideWindowsTaskbar && w &&
       object==OBJID_WINDOW && child==CHILDID_SELF && !nativeTrayMessagePending &&
       (event==EVENT_OBJECT_SHOW || event==EVENT_OBJECT_CREATE) && NativeTaskbarLease::relevant(w))
        nativeTrayMessagePending=PostMessageW(control,NativeTrayChanged,0,0)!=FALSE;
    if (!control || !w || ending || building || locked || screenOff || object != OBJID_WINDOW ||
        child != CHILDID_SELF)
        return;
    if(wallpaperCache.changedHost(w,event,monitors)){
        wallpaperCache.clear();
        for(auto &t:tiles)if(wantsBackdropBlur(*t))invalidate(*t,"wallpaper host changed");
    }
    if (event != EVENT_OBJECT_DESTROY && GetAncestor(w, GA_ROOT) != w)
        return;
    if (event == EVENT_OBJECT_NAMECHANGE && !anyVisible("activeWindow") && !anyVisible("tasks"))
        return;
    oneShot(TimerVisibility, 65);
}
LRESULT CALLBACK edgeProc(HWND w, UINT msg, WPARAM wp, LPARAM lp)
{
    if (msg==WM_NCDESTROY)
    {
        RemovePropW(w,L"DesktopStudio.WorkWidth");
        RemovePropW(w,L"DesktopStudio.WorkHeight");
        RemovePropW(w,L"DesktopStudio.WorkInsetLeft");
        RemovePropW(w,L"DesktopStudio.WorkInsetTop");
    }
    if (msg == AppbarEvent && !building && !ending)
    {
        if (wp == ABN_POSCHANGED)
            PostMessageW(control, Refresh, 0, 0);
        else if (wp == ABN_STATECHANGE)
            PostMessageW(control, WM_SETTINGCHANGE, SPI_SETWORKAREA, 0);
    }
    return DefWindowProcW(w, msg, wp, lp);
}
// Re-applies every surface's blur after the blur source changed (power source or setting).
void refreshBlurSource()
{
    if(ending || building)return;
    auto apply=[&](Tile &t){
        if(!t.hwnd)return;
        const bool alpha=(GetWindowLongPtrW(t.hwnd,GWL_EXSTYLE)&WS_EX_NOREDIRECTIONBITMAP)!=0;
        applyTileShape(t,t.hwnd,t.rect,tileRadius(t,widthOf(t.rect),heightOf(t.rect)),alpha);
        invalidate(t,"blur source");
    };
    for(auto &[key,back]:dockBackings)apply(*back);
    for(auto &tile:tiles)apply(*tile);
    adjustDemand();
}
// Puts bars, docks and pinned widgets back after Show desktop minimized, hid or cloaked them.
void keepSurfaces(bool fromDesktop)
{
    if(ending || harness || preview || locked || screenOff)return;
    int minimized=0,cloakedCount=0;
    DWORD cloakKinds=0;
    auto keep=[&](Tile &t){
        if(!t.hwnd || !(t.dockBacking || edgeWidget(t.w) || t.w.surface=="pinned"))return;
        bool touched=false;
        if(IsIconic(t.hwnd)){
            ++minimized;touched=true;
            ShowWindow(t.hwnd,SW_SHOWNOACTIVATE);
            const auto bounds=tileWindowBounds(t);
            SetWindowPos(t.hwnd,nullptr,bounds.left,bounds.top,widthOf(bounds),heightOf(bounds),SWP_NOZORDER|SWP_NOACTIVATE);
        }
        DWORD kind=0;
        // At most one reset per window every few seconds, so a cloak Windows insists on cannot loop.
        // Kept on the tile, so it goes with the window instead of growing per recreated HWND.
        const ULONGLONG now=GetTickCount64();
        auto &previous=t.lastCloakReset;
        if(SUCCEEDED(DwmGetWindowAttribute(t.hwnd,DWMWA_CLOAKED,&kind,sizeof(kind))) && kind && now-previous>3000){
            previous=now;
            ++cloakedCount;cloakKinds|=kind;touched=true;
            // Hiding and showing again makes the shell re-evaluate (and drop) its cloak.
            ShowWindow(t.hwnd,SW_HIDE);
            ShowWindow(t.hwnd,SW_SHOWNOACTIVATE);
        }
        if(touched || fromDesktop)
            SetWindowPos(t.hwnd,HWND_TOPMOST,0,0,0,0,SWP_NOMOVE|SWP_NOSIZE|SWP_NOACTIVATE|(t.visible?SWP_SHOWWINDOW:0));
    };
    for(auto &[key,back]:dockBackings)keep(*back);
    for(auto &tile:tiles)keep(*tile);
    if(minimized || cloakedCount)
        ShowDesktopGuard::log(join(home,L"showdesktop.log"),L"Kept bars on screen: "+std::to_wstring(minimized)+L" minimized, "+
                              std::to_wstring(cloakedCount)+L" cloaked (kind "+std::to_wstring(cloakKinds)+L")"+(fromDesktop?L" after Show desktop":L""));
    visibility();
}
bool displaysDiffer(const std::vector<Display> &a,const std::vector<Display> &b)
{
    if(a.size()!=b.size())return true;
    for(size_t i=0;i<a.size();++i)
        if(a[i].handle!=b[i].handle || a[i].name!=b[i].name || a[i].dpi!=b[i].dpi ||
           !EqualRect(&a[i].monitor,&b[i].monitor) || !EqualRect(&a[i].work,&b[i].work) ||
           a[i].autoHideEdges!=b[i].autoHideEdges || a[i].nativeTaskbarPixels!=b[i].nativeTaskbarPixels ||
           a[i].nativeTaskbarEdge!=b[i].nativeTaskbarEdge || a[i].nativeTaskbarOwned!=b[i].nativeTaskbarOwned ||
           a[i].nativeTaskbarAutoHide!=b[i].nativeTaskbarAutoHide)
            return true;
    return false;
}
void resyncMonitorsAndTaskbar()
{
    if(ending || harness || preview)return;
    const auto previous=monitors;
    refreshMonitors(!edges.empty());
    const bool topologyChanged=displaysDiffer(previous,monitors);
    if(nativeTaskbar.sync(current,monitors) || topologyChanged)
        oneShot(TimerLayout,60);
}
LRESULT CALLBACK controlProc(HWND w, UINT msg, WPARAM wp, LPARAM lp)
{
    // Test fixtures only (see lifecycle::testHangMessage): block the UI thread for good.
    if (lifecycle::testHangMessage && msg == lifecycle::testHangMessage)
        for (;;)
            Sleep(INFINITE);
    if(msg==PreviewTaskGroups){
        auto monitor=reinterpret_cast<HMONITOR>(wp);
        if(std::none_of(monitors.begin(),monitors.end(),[&](const Display &d){return d.handle==monitor;}))return 0;
        // Count what this display's taskbar shows, including other displays' windows it collects.
        const Widget *bar=nullptr;
        for(int i=0;i<int(monitors.size()) && !bar;++i)
            if(monitors[i].handle==monitor)
                for(const auto &candidate:current.widgets)
                    if(candidate.type=="tasks" && onDisplay(candidate,i,monitors[i])){bar=&candidate;break;}
        auto count=[&](const std::vector<Task> &list){return bar?tileGroupsOn(list,*bar,monitor).size():grouped(list,monitor).size();};
        if(anyVisible("tasks"))return LRESULT(count(tasks)+1);
        // A one-shot layout preview never starts a shell subscription.
        TaskScan scan(tasks);
        if(!EnumWindows(collectTask,reinterpret_cast<LPARAM>(&scan)))return 0;
        return LRESULT(count(scan.windows)+1);
    }
    LRESULT result = 0;
    if ((inspectorChanged && msg==inspectorChanged) || tray.handle(msg, wp, lp, result))
    {
        syncInspectorDemand();
        return result;
    }
    if (shellRestart && msg == shellRestart)
    {
        // A new Explorer has no hook; load it again once its taskbar is up.
        if(!harness && !preview)startTrayHook(1500);
        tray.explorerRestarted();
        PostMessageW(w, Remap, 0, 0);
        return 0;
    }
    switch (msg)
    {
    case WM_CLOSE:
        if (!ending)
        {
            const bool sent = (InSendMessageEx(nullptr) & (ISMEX_SEND | ISMEX_REPLIED)) != 0;
            lifecycle::log(wp == lifecycle::CloseByStop     ? L"exit: Runtime.exe --stop from process " + std::to_wstring(lp)
                           : wp == lifecycle::CloseByTakeover ? L"exit: replaced by the runtime in process " + std::to_wstring(lp)
                           : sent ? L"exit: WM_CLOSE sent by another program (installer, Studio or Safe Start)"
                                  : L"exit: WM_CLOSE posted (Close desktop widgets, Studio Quit or the installer)");
        }
        shutdown();
        return 0;
    case GraphicsReset:
        if(graphicsResetPending)resetGraphics();
        return 0;
    case TrayActionDone:
        finishTrayAction(reinterpret_cast<TrayActionJob*>(lp));
        return 0;
    case NativeTrayChanged:
        nativeTrayMessagePending=false;
        if(!ending && !harness && !preview){
            if(NativeTaskbarLease::hasUnknownMonitor(monitors))refreshMonitors(!edges.empty());
            if(nativeTaskbar.sync(current,monitors))oneShot(TimerLayout,60);
        }
        return 0;
    case TrayIconsRefresh:
        if(!ending && !galleryMode)refreshTrayIcons();
        return 0;
    case TrayFeedChanged:
        trayFeed.acknowledge();
        if(!ending && !galleryMode && timers[TimerTray])refreshTrayIcons();
        if(!ending && vpnWatch.watching())refreshVpn();
        return 0;
    case VpnChanged:
        // Mullvad's stream changed (wParam 1) or its connect/disconnect command finished (2, lParam: success).
        if(wp==2)mullvadWatch.commandFinished(lp!=0);
        if(wp){if(!ending && vpnWatch.watching())refreshVpn();return 0;}
        // An IP interface changed: re-read the VPN adapters, then combine with the tray feed again.
        vpnWatch.pending=false;
        if(!ending && vpnWatch.watching()){vpnWatch.adapter=readVpnAdapter();refreshVpn();}
        return 0;
    case FansChanged:
        if(!ending && fanMonitor.running()){
            auto next=fanMonitor.latest();
            const bool changed=next.sequence!=fanState.sequence || next.ready!=fanState.ready;
            fanState=std::move(next);
            if(changed){markType("fans","fan speeds");updateFanFrames();}
        }
        return 0;
    case WM_DEVICECHANGE:
    {
        const auto *hdr = reinterpret_cast<const DsDevBroadcastHdr *>(lp);
        // A drive arrived or left: re-read free space shortly (one read for a burst of notices).
        if (!ending && timers[TimerStorage] &&
            (wp == DBT_DEVNODES_CHANGED || (hdr && hdr->dbch_devicetype == DBT_DEVTYP_VOLUME)))
            oneShot(TimerDriveChange, 1500);
        if (!ending)
        {
            if (wp == DBT_DEVICEQUERYREMOVE || wp == DBT_DEVICEREMOVEPENDING || wp == DBT_DEVICEREMOVECOMPLETE ||
                wp == DBT_DEVICEARRIVAL)
            {
                if (hdr && hdr->dbch_devicetype == DBT_DEVTYP_DEVICEINTERFACE &&
                    hdr->dbch_size >= offsetof(DsDevBroadcastDeviceInterfaceW, dbcc_name))
                {
                    const auto *iface = reinterpret_cast<const DsDevBroadcastDeviceInterfaceW *>(lp);
                    if (IsEqualGUID(iface->dbcc_classguid, DisplayAdapterInterfaceGuid))
                    {
                        sensors.invalidateAdapters();
                        if (wp == DBT_DEVICEARRIVAL)
                        {
                            if (compositor.device && !compositor.healthy())
                                releaseDiscreteGpuNow(L"display adapter lost");
                            else
                                SetTimer(control, GpuSettleTimer, 1200, nullptr);
                        }
                        else
                        {
                            releaseDiscreteGpuNow(L"PnP display adapter remove");
                        }
                    }
                }
            }
            else if (wp == DBT_DEVNODES_CHANGED)
            {
                static bool lastDiscreteHealthy = [] {
                    const auto p = probeGpuAdapters();
                    return p.haveDistinctDiscrete && canOpenAdapterLuid(p.highPerfLuid);
                }();
                if (compositor.device && !compositor.healthy())
                {
                    sensors.invalidateAdapters();
                    lastDiscreteHealthy = false;
                    releaseDiscreteGpuNow(L"display adapter lost");
                }
                else
                {
                    const auto p = probeGpuAdapters();
                    const bool nowDiscreteHealthy = p.haveDistinctDiscrete && canOpenAdapterLuid(p.highPerfLuid);
                    if (compositor.isDiscrete && !nowDiscreteHealthy)
                    {
                        sensors.invalidateAdapters();
                        lastDiscreteHealthy = false;
                        releaseDiscreteGpuNow(L"display adapter lost");
                    }
                    else if (nowDiscreteHealthy != lastDiscreteHealthy)
                    {
                        lastDiscreteHealthy = nowDiscreteHealthy;
                        sensors.invalidateAdapters();
                        if (!compositor.isDiscrete && current.gpuMode == "dgpu" && !compositor.forceIgpuFallback &&
                            nowDiscreteHealthy)
                            SetTimer(control, GpuSettleTimer, 1200, nullptr);
                    }
                }
            }
        }
        return TRUE;
    }
    case WM_INPUT:
        if(keyboardInput && !ending){
            RAWINPUT input{};UINT size=sizeof(input);
            if(GetRawInputData(reinterpret_cast<HRAWINPUT>(lp),RID_INPUT,&input,&size,sizeof(RAWINPUTHEADER))!=UINT(-1) &&
               input.header.dwType==RIM_TYPEKEYBOARD && (input.data.keyboard.Flags & RI_KEY_BREAK) &&
               keyboardStateKey(input.data.keyboard.VKey))
                oneShot(TimerKeyboard,120);
        }
        return DefWindowProcW(w, msg, wp, lp);
    case WM_INPUTLANGCHANGE:
        if(keyboardInput)oneShot(TimerKeyboard,30);
        return DefWindowProcW(w, msg, wp, lp);
    case WM_DESTROY:
        PostQuitMessage(0);
        return 0;
    case WM_QUERYENDSESSION:
        if (!ending && (lp & ENDSESSION_CLOSEAPP))
            releaseDiscreteGpuNow(L"Restart Manager app query");
        return TRUE;
    case WM_ENDSESSION:
        if (wp)
        {
            if (!ending)
                lifecycle::log(L"exit: Windows session ending");
            shutdown();
        }
        return 0;
    case WM_HOTKEY:
        if (wp == 1)
            openStudio();
        else if (wp == BarKeyboard::Hotkey)
        {
            if (barKeys.active) barKeys.end(true);
            else if (!locked && !screenOff) barKeys.begin();
        }
        else if (wp == DragEscape && pointerOwner && pointerOwner->dragged)
            cancelPointer(*pointerOwner);
        return 0;
    case Changed:
        oneShot(TimerProfile, 60);
        return 0;
    case BrightnessListener::Ready:brightness.ready(wp,lp);return 0;
    case StartKey::Pressed:openStartFromKey();return 0;
    case StartKey::ControlPressed:openControlFromKey();return 0;
    case OsdGuard::VolumeKey:OsdGuard::stepVolume(UINT(wp));return 0;
    case LiveBackdropWatch::Changed:
        if(DWORD wait=liveBackdropWatch.handle())SetTimer(control,TimerLiveBlur,wait,nullptr);
        return 0;
    case ShowDesktopGuard::KeepSurfaces:
        keepSurfaces(wp!=0);
        // The shell finishes its minimize animation after handing over the foreground; check again.
        if(wp==1)SetTimer(control,TimerKeepSurfaces,350,nullptr);
        return 0;
    case BrightnessListener::Changed:
        if(brightness.child.hProcess && wp==brightness.child.dwProcessId && lp>=-1 && lp<=100 && brightness.value!=int(lp)){
            brightness.value=int(lp);markType("brightness","display brightness");
        }return 0;
    case Inspect:
        report();
        return 0;
    case Refresh:
        recheckEdges();
        return 0;
    case TaskIconsReady:
        taskIcons.acknowledge();
        if(openTaskMenu)openTaskMenu->refreshIcons();
        for(auto &tile:tiles){
            if(tile->w.type=="tasks" && tile->w.taskButtonStyle!="label")invalidate(*tile,"app icon");
            if(tile->visible && tile->pendingAppIconSize &&
               taskIcons.get(widgetIconSource(tile->w),tile->pendingAppIconSize,tile->pendingAppIconDpi)){
                tile->pendingAppIconSize=0;
                invalidate(*tile,"application icon ready");
            }
        }
        return 0;
    case WM_DISPLAYCHANGE:
    case WM_DPICHANGED:
    case Remap:
        if(msg==WM_DISPLAYCHANGE){
            sensors.invalidateAdapters();
            if(!ending && !harness){
                if(compositor.device && !compositor.healthy())releaseDiscreteGpuNow(L"display mode adapter reset");
                else SetTimer(control,GpuSettleTimer,1400,nullptr);
            }
        }
        wallpaperCache.clear();
        oneShot(TimerLayout, 170);
        return 0;
    case WM_SYSCOLORCHANGE:
        useSystemTheme();
        if (!building)
            oneShot(TimerLayout, 80);
        return 0;
    case WM_SETTINGCHANGE:
        // Narrator or another screen reader started or stopped: hand the volume and brightness pop-ups back.
        if(wp==SPI_SETSCREENREADER && !building)adjustDemand();
        // ...and show or hide Explorer's taskbar again (NativeTaskbarLease::sync keeps it for screen readers).
        if(wp==SPI_SETSCREENREADER && !building)oneShot(TimerLayout,80);
        if(wp==SPI_SETCLIENTAREAANIMATION){
            // Fans stop turning (and are drawn upright) with Windows animations off, and resume when on.
            updateFanFrames();markType("fans","Windows animation preference");
            BOOL enabled=TRUE;SystemParametersInfoW(SPI_GETCLIENTAREAANIMATION,0,&enabled,0);
            if(!enabled){
                if(!hoverRects.empty())expansionFrame(true);
                for(auto &tile:tiles)if(tile->visible && tile->hwnd){
                    if(tile->lyricMotion.start || tile->readingScroll.start){
                        tile->lyricMotion.start=0;tile->lyricMotion.departing.clear();tile->readingScroll.start=0;
                        KillTimer(tile->hwnd,LyricFrame);invalidate(*tile,"Windows animation preference");
                    }
                    if(tile->hover || tile->glow!=tile->targetGlow){
                        KillTimer(tile->hwnd,1);
                        tile->layer.fade(compositor,tile->glow,tile->targetGlow,false,highlightStrength());tile->glow=tile->targetGlow;
                        invalidate(*tile,"Windows animation preference");
                    }
                }
            }
        }
        if(wp==SPI_SETDESKWALLPAPER || (lp && _wcsicmp(reinterpret_cast<LPCWSTR>(lp),L"Desktop")==0)){
            wallpaperCache.clear();
            for(auto &t:tiles)if(wantsBackdropBlur(*t))invalidate(*t,"wallpaper changed");
        }
        if(windowsTransparencyEffects()!=transparencyEffects){
            useSystemTheme();
            wallpaperCache.clear();
            if(!building)oneShot(TimerLayout,80);
        }
        if(lp && _wcsicmp(reinterpret_cast<LPCWSTR>(lp),L"intl")==0){
            markType("date","regional format");
            markType("clock","regional format");
        }
        if (wp == SPI_SETHIGHCONTRAST)
        {
            useSystemTheme();
            if (!building)
                oneShot(TimerLayout, 80);
            return 0;
        }
        if (!building && (wp == SPI_SETWORKAREA || (lp && _wcsicmp(reinterpret_cast<LPCWSTR>(lp), L"TraySettings") == 0)))
        {
            auto d = displays();
            if (displaysDiffer(d, monitors))
                oneShot(TimerLayout, 170);
        }
        else
            scheduleClock();
        return 0;
    case WM_TIMECHANGE:
        markType("date", "system time changed");
        markType("clock", "system time changed");
        scheduleClock();
        return 0;
    case DesktopMaterial::readyMessage:
        for(auto &t:tiles)if(wantsBackdropBlur(*t))invalidate(*t,"wallpaper blur ready");
        return 0;
    case WM_WTSSESSION_CHANGE:
        if (wp == WTS_SESSION_LOCK || wp == WTS_SESSION_UNLOCK)
        {
            locked = wp == WTS_SESSION_LOCK;
            if (wp == WTS_SESSION_UNLOCK)
                resyncMonitorsAndTaskbar();
            islandProcess.sync();wallpaperProcess.sync();lidFoldProcess.sync();
            visibility();
            adjustDemand();
        }
        return 0;
    case WM_POWERBROADCAST:
        // Plugging in or unplugging switches Auto blur between Live and Desktop at once,
        // and proactively evacuates dGPU handles on charger unplug before OEM Smart iGPU Mode kills apps.
        if (wp == PBT_APMPOWERSTATUSCHANGE || wp == PBT_POWERSETTINGCHANGE)
        {
            const bool hadMains = livePowerState;
            const bool before=liveBlurActive();
            livePowerState=onMainsPower();
            if(before!=liveBlurActive())refreshBlurSource();
            if(!ending && !harness && hadMains != livePowerState){
                if(!livePowerState)releaseDiscreteGpuNow(L"charger unplugged");
                else SetTimer(control,GpuSettleTimer,1800,nullptr);
            }
        }
        if (wp == PBT_POWERSETTINGCHANGE)
        {
            auto d = (POWERBROADCAST_SETTING *)lp;
            if (d && IsEqualGUID(d->PowerSetting, CurrentMonitorBrightness)) { osdGuard.brightnessChanged(); return TRUE; }
            if (d && IsEqualGUID(d->PowerSetting, GUID_SESSION_DISPLAY_STATUS) && d->DataLength >= 4)
            {
                DWORD val;
                memcpy(&val, d->Data, 4);
                screenOff = val == 0;
                islandProcess.sync();wallpaperProcess.sync();lidFoldProcess.sync();
                visibility();
                adjustDemand();
            }
            markType("battery", "power changed");
        if(timers[TimerBatteryRate]){batteryRate.sample();markType("batteryRate","power changed");}
        }
        else if(wp==PBT_APMSUSPEND){
            screenOff=true;islandProcess.sync();wallpaperProcess.sync();lidFoldProcess.sync();visibility();adjustDemand();
        }
        else if (wp == PBT_APMRESUMEAUTOMATIC || wp == PBT_APMRESUMESUSPEND)
        {
            screenOff = false;
            sensors.invalidateAdapters();
            resyncMonitorsAndTaskbar();
            islandProcess.sync();wallpaperProcess.sync();lidFoldProcess.sync();
            visibility();
            adjustDemand();
            markType("clock", "resumed");
            markType("date", "resumed");
        }
        return TRUE;
    case msgDevice:
        volume.reconnect();
        markType("volume", "audio endpoint");
        return 0;
    case msgVolume:
        osdGuard.volumeChanged(); // hides Windows' volume pop-up while the island replaces it
        markType("volume", "volume changed");
        return 0;
    case WM_TIMER:
        switch (wp)
        {
        case lifecycle::NoticeTimer:
            KillTimer(w, wp);
            lifecycle::hideNotice(w);
            return 0;
        case lifecycle::WatchRetryTimer:
            // The profile folder could not be watched (deleted or recreated): keep trying to reopen it.
            if (profileWatch.armed || profileWatch.restart())
            {
                KillTimer(w, wp);
                lifecycle::log(L"profile: watching " + home + L" again");
                oneShot(TimerProfile, 0);
            }
            return 0;
        case GpuSettleTimer:
            KillTimer(w, wp);
            reconcileGpuAfterChange(L"adapter settle");
            return 0;
        case TimerMediaRead:
            if(timers[TimerMediaRead])refreshMediaState(true);
            return 0;
        case TimerLiveBlur:
            KillTimer(control,TimerLiveBlur);
            liveBackdropWatch.flush();
            return 0;
        case TimerKeepSurfaces:
            KillTimer(control,TimerKeepSurfaces);
            keepSurfaces(true);
            return 0;
        case TimerMediaProgress:
            if(!timers[TimerMediaProgress] || !helpers.mediaState.get("playing").flag())return 0;
            for(auto &tile:tiles)if(tile->visible && (tile->w.type=="mediaProgress" ||
                (tile->w.type=="nowPlaying" && tile->w.mediaProgress)))invalidate(*tile,"playback position");
            return 0;
        case TimerLyricFrames:{
            lyricPump.handled();
            bool moving=false;
            for(auto &tile:tiles){
                if(tile->w.type!="lyrics" || !tile->hwnd || !(tile->lyricMotion.start || tile->readingScroll.start))continue;
                SendMessageW(tile->hwnd,WM_TIMER,LyricFrame,0);
                moving|=tile->lyricMotion.start || tile->readingScroll.start;
            }
            if(!moving)lyricPump.run(false,control,TimerLyricFrames);
            return 0;}
        case TimerHoverExpansion:
            framePump.handled();
            expansionFrame();return 0;
        case TimerTray:
            if(timers[TimerTray])refreshTrayIcons();
            return 0;
        case TimerUpdates:
            if(timers[TimerUpdates] && !locked && !screenOff)checkForUpdates();
            return 0;
        case TimerBatteryRate:
            if(!timers[TimerBatteryRate])return 0;
            batteryRate.sample();
            markType("batteryRate","battery rate");
            return 0;
        case TimerKeyboard:
            setTick(wp,false,0);
            if(keyboardInput)refreshKeyboard();
            return 0;
        case TimerStorage:
            if(timers[TimerStorage])refreshDrives();
            return 0;
        case TimerFanFrames:{
            if(!timers[TimerFanFrames])return 0;
            // Real elapsed time drives the rotation, so a late frame never slows the fans down.
            const double now=preciseMs(),seconds=(now-fanFrameAt)/1000;
            fanFrameAt=now;
            std::set<std::string> turned;
            for(auto &t:tiles){
                if(!t->visible || t->w.type!="fans" || !allowsWidgetAnimation(*t))continue;
                for(const auto &f:fansFor(t->w))
                    if(turned.insert(f.id).second)fanPhases[f.id]=fans::advancePhase(fanPhases[f.id],fans::motionRpm(f),seconds);
                invalidate(*t,"fan frame");
            }
            return 0;}
        case TimerDriveChange:
            setTick(wp,false,0);
            if(timers[TimerStorage])refreshDrives();
            return 0;
        case TimerConnectivity:
            if(!timers[TimerConnectivity])return 0;
            if(connectivity.sample(anyVisible("bluetooth") || anyVisible("systemArea"),anyVisible("wifi") || anyVisible("systemArea"),
                                   anyVisible("microphone") || anyVisible("systemArea"))){
                for(auto type:{"bluetooth","wifi","microphone","systemArea"})markType(type,"connectivity");
            }
            return 0;
        case TimerContentSize:
            setTick(wp,false,0);
            updateContentPlacement();
            return 0;
        case TimerVisibility:
            setTick(wp, false, 0);
            visibility();
            return 0;
        case TimerLayout:
            setTick(wp, false, 0);
            applyLayout();
            return 0;
        case RetireTimer:
            finishRetiring(false);
            return 0;
        case TimerHelpers:
            setTick(wp, false, 0);
            helpers.retry();
            adjustDemand();
            return 0;
        case TimerLidFoldRetry:
            setTick(wp,false,0);
            lidFoldProcess.sync();
            return 0;
        case TimerWallpaperRetry:
            setTick(wp,false,0);
            wallpaperProcess.sync();lidFoldProcess.sync();
            return 0;
        case TimerIslandRetry:
            setTick(wp,false,0);
            islandProcess.sync();wallpaperProcess.sync();lidFoldProcess.sync();
            return 0;
        case TimerProfile:
            setTick(wp, false, 0);
            reload();
            return 0;
        case TimerClock:
            setTick(wp, false, 0);
            for (auto &t : tiles)
                // The system area draws its own clock, so it ticks with the clocks.
                if (t->w.type == "clock" || t->w.type == "date" || t->w.type=="uptime" || t->w.type=="systemArea")
                    measured(*t, "clock deadline");
            scheduleClock();
            return 0;
        case TimerHardwareWake:
            if(!timers[TimerHardwareWake])return 0;
            setTick(TimerSample,false,0);
            setTick(TimerSample,sensors.active(),1000);
            [[fallthrough]];
        case TimerSample:
            setTick(TimerHardwareWake,false,0);
            if (sensors.active())
            {
                const size_t adapterCount=sensors.gpu.size();
                sensors.sample();
                // A re-enumerated adapter list can change which rows the readouts need.
                if(sensors.gpu.size()!=adapterCount)adjustDemand();
                updateHardwareReadouts();
            }
            return 0;
        case TimerSpectrum:
            if (helpers.frame(bands, wave, frameSequence))
                markType("visualizer", "audio frame");
            return 0;
        }
        break;
    }
    return DefWindowProcW(w, msg, wp, lp);
}
#include "drag_check.hpp"
#include "stroke_check.hpp"
#include "edge_style_check.hpp"
#include "fan_check.hpp"
#include "card_join_check.hpp"
#include "material_alpha_check.hpp"
#include "card_corner_check.hpp"
#include "continuous_dock_check.hpp"
#include "island_check.hpp"
#include "native_line_check.hpp"
#include "lifecycle_check.hpp"
#include "task_icon_check.hpp"
#include "app_content_check.hpp"
#include "bar_size_check.hpp"
#include "task_strip_check.hpp"
#include "task_menu_check.hpp"
#include "media_content_check.hpp"
#include "hover_expansion_check.hpp"
#include "media_demand_check.hpp"
#include "widget_readout_check.hpp"
#include "local_status_check.hpp"
#include "task_order_check.hpp"
#include "runtime_ui_check.hpp"
#include "tray_feed_check.hpp"
#include "reload_check.hpp"
#include "core_grid_check.hpp"

int acceptance(const std::wstring &dir)
{
    harness = true;
    preview = true;
    home = dir;
    CreateDirectoryW(dir.c_str(), nullptr);
    helpers.init(home);
    Value results;
    bool ok = true;
    auto add = [&](const char *key, bool passed) {
        results[key] = passed;
        ok &= passed;
    };
    control = CreateWindowExW(WS_EX_TOOLWINDOW, ControlClass, L"Desktop Studio headless test", WS_POPUP, 0, 0,
                              0, 0, nullptr, nullptr, instance, nullptr);
    if (!control)
        return 51;
    taskIcons.destination(control);
    {
        Sensors sample;
        sample.wanted={"cpu","disk","network"};
        sample.cpu=23;sample.disk=2048;sample.up=11;sample.down=37;
        sample.threads={10,36};sample.cores={23};sample.history={23};
        sample.configure({});
        add("coveredReadoutsKeepLastSnapshotWithoutCounters",!sample.active() && !sample.query.q &&
            sample.cpu==23 && sample.disk==2048 && sample.up==11 && sample.down==37 &&
            sample.threads.size()==2 && sample.cores.size()==1 && sample.history.size()==1);
    }
    // Deterministic virtual wall time. This uses the exact deadline function used by the resident timer.
    add("dynamicIslandPrimaryPlacementAndReservedClearance",islandPlacementCheck());
    add("floatingDockSitsOnWindowsTaskbarLine",nativeLineCheck());
    {
        // Dragging an icon between the bar and the overflow is remembered per executable.
        wchar_t temp[MAX_PATH]{};GetTempPathW(MAX_PATH,temp);
        auto file=join(temp,L"ds-tray-"+std::to_wstring(GetCurrentProcessId())+L".json");
        DeleteFileW(file.c_str());
        bool moved=TrayIconSource::writeOverride(file,L"C:\\Apps\\Steam.exe",false) &&
                   TrayIconSource::writeOverride(file,L"C:\\Apps\\Helper.exe",true);
        std::set<std::wstring> shown,hidden;TrayIconSource::readOverrides(file,shown,hidden);
        moved&=hidden.count(L"steam.exe") && shown.count(L"helper.exe") && !shown.count(L"steam.exe");
        moved&=TrayIconSource::writeOverride(file,L"C:\\Apps\\steam.exe",true);
        shown.clear();hidden.clear();TrayIconSource::readOverrides(file,shown,hidden);
        moved&=shown.count(L"steam.exe") && !hidden.count(L"steam.exe");
        // Dropping c.exe on a.exe places it first; pin choices are kept.
        moved&=TrayIconSource::writeOrder(file,{L"a.exe",L"b.exe",L"c.exe"},L"C:\\Apps\\c.exe",L"C:\\Apps\\a.exe");
        std::vector<std::wstring> order;shown.clear();hidden.clear();TrayIconSource::readOverrides(file,shown,hidden,&order);
        moved&=order.size()>=3 && order[0]==L"c.exe" && order[1]==L"a.exe" && order[2]==L"b.exe" && shown.count(L"steam.exe");
        DeleteFileW(file.c_str());
        add("trayIconPinAndHideOverrides",moved);
    }
    SYSTEMTIME start{};
    start.wHour = 12;
    start.wSecond = 18;
    start.wMilliseconds = 500;
    UINT delta = clockDelay(start, true);
    unsigned ticks = 0;
    for (UINT elapsed = delta; elapsed <= 300000; elapsed += clockDelay(SYSTEMTIME{}, true))
        ticks++;
    results["clockTicksInFiveMinutes"] = int(ticks);
    add("minuteDeadline", ticks == 5 && delta == 41500);
    add("dateDeadline", clockDelay(start, false) == (12 * 3600000u - 18500u));
    auto styles=profileFrom(R"({"version":1,"theme":{"accent":"#776655","border":"#123456","finish":"glass"},"widgets":[{"id":"a","type":"clock","style":"analog","theme":{"accent":"#abcdef","radius":28},"finish":"outline"},{"id":"b","type":"clock","style":"minimal"}]})");
    add("embeddedPresets", stockPalettes().object.size() >= 12 && stockTheme("Orbit").accent == 0xb29ab8 &&
        stockTheme("Smoke").finish == "glass" && stockTheme("Inkline").border == 0x777773);
    auto legacy = profileFrom(R"({"version":1,"theme":{"background":"#14151a","panel":"#1c1d24","text":"#f4f2f7","muted":"#B6B3C1","border":"#383942","accent":"#B9ACE9","accent2":"#98CBBE","radius":27},"widgets":[{"id":"custom","type":"clock","theme":{"accent":"#B9ACE9"}}]})");
    add("savedPaletteColors", legacy.theme.bg == 0x161616 && legacy.theme.accent == 0xcecece &&
        legacy.theme.radius == 27 && legacy.widgets.front().theme.accent == 0xb9ace9);
    const auto &a=styles.widgets[0],&b=styles.widgets[1];
    add("tileStyleInheritance",a.hasTheme && a.theme.accent==0xabcdef && a.theme.border==0x123456 &&
        a.theme.radius==28 && a.theme.finish=="glass" && a.finish=="outline" && a.style=="analog" &&
        !b.hasTheme && b.style=="minimal" && styles.theme.accent==0x776655);
    {
        // Per-widget overrides: set values win, everything else still follows the profile theme,
        // and removing the keys returns the widget to the inherited look.
        auto overridden=profileFrom(R"({"version":1,"theme":{"radius":18,"accent":"#445566","backgroundOpacity":70},"widgets":[{"id":"o","type":"cpu","theme":{"radius":9,"backgroundOpacity":40,"backdropBlur":true,"text":"#010203"},"finish":"tonal"}]})");
        auto restored=profileFrom(R"({"version":1,"theme":{"radius":18,"accent":"#445566","backgroundOpacity":70},"widgets":[{"id":"o","type":"cpu"}]})");
        const auto &o=overridden.widgets.front(),&r=restored.widgets.front();
        add("widgetOverrideRoundTrip",o.hasTheme && o.theme.radius==9 && o.theme.backgroundOpacity==40 && o.theme.backdropBlur &&
            o.theme.text==0x010203 && o.theme.accent==0x445566 && o.finish=="tonal" &&
            !r.hasTheme && r.finish.empty() && restored.theme.radius==18 && restored.theme.backgroundOpacity==70);
        auto options=profileFrom(R"({"version":1,"widgets":[{"id":"c","type":"clock","clockSeconds":true},{"id":"n","type":"network","networkUnits":"bits"},{"id":"b","type":"battery","batterySubtitle":"none"},{"id":"l","type":"lyrics","lyricAlign":"center"},{"id":"d","type":"clock"},{"id":"e","type":"lyrics"}]})");
        const auto &ow=options.widgets;
        bool rejected=true;
        for(const char *bad:{R"({"version":1,"widgets":[{"id":"c","type":"clock","clockSeconds":"yes"}]})",
                             R"({"version":1,"widgets":[{"id":"n","type":"network","networkUnits":"nibbles"}]})",
                             R"({"version":1,"widgets":[{"id":"b","type":"battery","batterySubtitle":"watts"}]})",
                             R"({"version":1,"widgets":[{"id":"l","type":"lyrics","lyricAlign":"right"}]})"}){
            try{profileFrom(bad);rejected=false;}catch(const std::exception&){}
        }
        const bool wasGallery=galleryMode;galleryMode=true;
        const auto plain=clockText(false,"24h"),withSeconds=clockText(false,"24h",true);
        galleryMode=wasGallery;
        add("widgetTypeOptions",ow[0].clockSeconds && ow[1].networkUnits=="bits" && ow[2].batterySubtitle=="none" &&
            ow[3].lyricAlign=="center" && !ow[4].clockSeconds && ow[5].lyricAlign=="left" && rejected &&
            plain==L"09:41" && withSeconds==L"09:41:00" && bitRate(125000)==L"1.0 Mbps" && bitRate(100)==L"800 bps");
    }
    current = profileFrom(
        R"({"version":1,"widgets":[{"id":"clock","type":"clock","surface":"top","group":"center","width":120,"height":32},{"id":"cpu","type":"cpu","surface":"desktop","width":200,"height":100}]})");
    reflow(false);
    if (tiles.size() != 2)
        return 52;
    for (auto &t : tiles)
        paintHiddenTile(*t);
    results["renderer"] = tiles[0]->layer.chain ? "DirectComposition + Direct2D" : "Direct2D HWND";
    results["renderAdapter"] = utf8(compositor.adapterName);
    add("realRendering", tiles[0]->redraws > 0 && tiles[1]->redraws > 0);
    add("visibleSampling", timers[TimerSample] && sensors.has("cpu"));
    {
        const auto samples=sensors.samples;
        adjustDemand(true);adjustDemand(true);
        bool queued=timers[TimerHardwareWake] && samples==sensors.samples;
        controlProc(control,WM_TIMER,TimerHardwareWake,0);
        controlProc(control,WM_TIMER,TimerHardwareWake,0); // a stale timer message
        add("uncoverSharedCountersRefreshesOnceBeforeNextPeriodicTick",
            queued && !timers[TimerHardwareWake] && timers[TimerSample] && samples+1==sensors.samples);
        Tile probe;probe.rect={0,0,30,30};probe.hwnd=tiles.front()->hwnd;
        HWND root=GetAncestor(probe.hwnd,GA_ROOT);
        auto covered=[&](RECT screen,bool square){return obscuredByWindows(probe,{{nullptr,screen,square},{root,{}}});};
        HWND overlay=CreateWindowExW(WS_EX_LAYERED|WS_EX_TOOLWINDOW,L"STATIC",L"",WS_POPUP,0,0,10,10,nullptr,nullptr,instance,nullptr);
        bool layer=overlay && !opaqueWindowSurface(overlay) &&
            SetLayeredWindowAttributes(overlay,0,255,LWA_ALPHA) && opaqueWindowSurface(overlay) &&
            SetLayeredWindowAttributes(overlay,0,125,LWA_ALPHA) && !opaqueWindowSurface(overlay) &&
            SetLayeredWindowAttributes(overlay,RGB(10,20,30),255,LWA_COLORKEY|LWA_ALPHA) && !opaqueWindowSurface(overlay);
        bool correctFullscreen=false;
        if(overlay){
            const RECT monitor=monitors.front().monitor;
            SetWindowPos(overlay,nullptr,monitor.left,monitor.top,widthOf(monitor),heightOf(monitor),SWP_NOZORDER|SWP_NOACTIVATE);
            SetLayeredWindowAttributes(overlay,0,255,LWA_ALPHA);
            auto opaque=fullscreenRect(overlay);
            SetLayeredWindowAttributes(overlay,0,160,LWA_ALPHA);
            auto blended=fullscreenRect(overlay);
            SetLayeredWindowAttributes(overlay,0,255,LWA_ALPHA);
            HRGN empty=CreateRectRgn(0,0,0,0);
            if(SetWindowRgn(overlay,empty,FALSE)){
                auto clipped=windowCoverage(overlay).opaque;
                correctFullscreen=!IsRectEmpty(&opaque) && IsRectEmpty(&blended) && IsRectEmpty(&clipped);
            }else DeleteObject(empty);
            DestroyWindow(overlay);
        }
        add("fullscreenOverlayRespectsOpacityAndEmptyRegion",correctFullscreen);
        add("onlyGloballyOpaqueLayeredWindowsCanSuspendWidgets",layer);
        add("occlusionUsesMonitorCoordinatesAndMaximizedCorners",
            covered({0,0,1920,1080},true) && !covered({1920,0,3840,1080},true) && !covered({0,0,1920,1080},false));
    }
    for (auto &t : tiles)
    {
        RECT full = t->rect;
        t->visible = !fullyCovered(t->rect, {full});
    }
    adjustDemand();
    const uint64_t count = sensors.samples;
    controlProc(control, WM_TIMER, TimerSample, 0);
    controlProc(control, WM_TIMER, TimerClock, 0);
    add("coveredSamples", sensors.samples == count && !sensors.active() && !timers[TimerSample]);
    add("coveredRedraws", !timers[TimerClock] && !timers[TimerSpectrum] && !IsWindowVisible(tiles[0]->hwnd));
    tiles[0]->visible = true;
    adjustDemand();
    add("clockOnly", timers[TimerClock] && !timers[TimerSample] && !timers[TimerSpectrum]);
    std::vector<double> elapsed;
    for (int i = 0; i < 10; i++)
    {
        current.widgets[0].surface = (i % 2) ? "top" : "dock";
        LARGE_INTEGER hz, begin, finish;
        QueryPerformanceFrequency(&hz);
        QueryPerformanceCounter(&begin);
        reflow(false);
        for (auto &t : tiles)
            paintHiddenTile(*t);
        QueryPerformanceCounter(&finish);
        elapsed.push_back(1000. * double(finish.QuadPart - begin.QuadPart) / hz.QuadPart);
    }
    std::sort(elapsed.begin(), elapsed.end());
    results["warmMoveSubmissionMedianMs"] = elapsed[elapsed.size() / 2];
    results["warmMoveSubmissionMaxMs"] = elapsed.back();
    results["measurement"] = "Hidden native windows, creation through first render submission. Visible "
                             "desktop latency and power require interactive traces.";
    add("targetPlacement", tiles[0]->w.surface == "top");
    checkStrokeCoverage(add);
    add("desktopWallpaperMaterialPlacementAndBlur",checkWallpaperGeometry());
    checkCardCornerCoverage(add);
    checkEdgeStyleCoverage(dir, add);
    checkBackgroundOpacity(add);
    checkWidgetBlurMask(add);
    checkContinuousDock(dir,add);
    checkBarSizeCoverage(dir, add);
    checkTaskStrip(dir,add);
    checkTaskIcons(add);
    checkAppContent(dir,add);
    checkTaskWindowList(dir,add);
    checkMediaAndChartContent(dir,add);
    checkHoverExpansion(add);
    add("mediaDemandRecoversAfterUnlock",checkMediaDemandAfterLock(dir));
    checkWidgetReadouts(dir,add);
    checkLocalReadouts(dir,add);
    checkFanRendering(dir,add);
    checkCoreGridInsets(dir,add);
    checkTaskOrderCoverage(add);
    {
        auto previousState = helpers.mediaState;
        Tile lyric;
        lyric.w.id = "lyrics-check";
        lyric.w.type = "lyrics";
        lyric.w.surface = "desktop";
        lyric.rect = {0, 0, 280, 225};
        tileWindow(lyric, false);
        lyric.visible = true;
        Value state = json::parse(R"({"title":"Fixture","artist":"Example","lyricMode":"synced","lyricGap":"Intro","next":"First cue"})");
        bool transport = true;
        auto publish = [&]() {
            auto &watch = helpers.mediaWatch;
            if (!writeAtomic(join(helpers.mediaDir, L"state.json"), json::dump(state)))
                return false;
            ULONGLONG end = GetTickCount64() + 2000;
            while (watch.armed && GetTickCount64() < end && WaitForSingleObject(watch.event, 2000) == WAIT_OBJECT_0)
                if (watch.changed(L"state.json") && helpers.load(true))
                {
                    paintHiddenTile(lyric);
                    return true;
                }
            return false;
        };
        transport &= publish();
        add("lyricsIntro", lyric.redraws > 0 && lyric.accessibleName.find(L"Intro First cue") != std::wstring::npos);
        state["current"] = "Current cue";
        state["next"] = "Later cue";
        state["lyricGap"] = "";
        transport &= publish();
        add("lyricsCurrent", lyric.accessibleName.find(L"Current cue Later cue") != std::wstring::npos);
        state["lyricMode"] = "searching";
        state["lyricStatus"] = "Finding lyrics";
        state["title"] = "Second fixture";
        state["current"] = "";
        state["next"] = "";
        transport &= publish();
        add("lyricsChangedRecording", lyric.accessibleName.find(L"Finding lyrics") != std::wstring::npos &&
            lyric.accessibleName.find(L"Current cue") == std::wstring::npos);
        state["lyricMode"] = "plain";
        std::string body;
        for (int i = 0; i < 30; ++i)
            body += "Example line " + std::to_string(i) + "\n";
        state["plainLyrics"] = body;
        transport &= publish();
        if (lyric.hwnd)
            SendMessageW(lyric.hwnd, WM_MOUSEWHEEL, MAKEWPARAM(0, -WHEEL_DELTA), 0);
        add("lyricsUntimedScroll", lyric.lyricScroll > 0 && lyric.lyricScrollMax >= lyric.lyricScroll &&
            lyric.accessibleName.find(L"Untimed lyrics Example line 0") != std::wstring::npos);
        state["lyricMode"] = "no-match";
        state["lyricStatus"] = "No verified lyrics found";
        transport &= publish();
        add("lyricsNoMatch", lyric.lyricScroll == 0 && lyric.accessibleName.find(L"No verified lyrics found") != std::wstring::npos);
        add("lyricsStateTransport", transport);
        helpers.mediaState = std::move(previousState);
    }
    checkLiveDrag(dir, add);
    checkInPlaceReload(dir, add);
    checkRuntimeUi(dir, add);
    {
        // GPU mode profile validation + cross-adapter selection & unplug/query-remove fallback.
        bool modeValid = false;
        try
        {
            auto defProf = profileFrom(R"({"version":1,"widgets":[]})");
            auto igpuProf = profileFrom(R"({"version":1,"gpuMode":"igpu","widgets":[]})");
            auto dgpuProf = profileFrom(R"({"version":1,"gpuMode":"dgpu","widgets":[]})");
            modeValid = defProf.gpuMode == "dgpu" && igpuProf.gpuMode == "igpu" && dgpuProf.gpuMode == "dgpu";
        }
        catch (...)
        {
            modeValid = false;
        }
        for (const char *bad : {R"({"version":1,"gpuMode":"turbo","widgets":[]})",
                                R"({"version":1,"gpuMode":2,"widgets":[]})"})
        {
            bool rejected = false;
            try { profileFrom(bad); } catch (const std::exception &) { rejected = true; }
            modeValid &= rejected;
        }
        add("gpuModeProfileValidation", modeValid);

        bool fpsCapValid = false;
        try
        {
            auto defCap = profileFrom(R"({"version":1,"widgets":[]})");
            auto autoCap = profileFrom(R"({"version":1,"qmlFpsCap":"auto","widgets":[]})");
            auto cap0 = profileFrom(R"({"version":1,"qmlFpsCap":0,"widgets":[]})");
            auto cap30 = profileFrom(R"({"version":1,"qmlFpsCap":30,"widgets":[]})");
            auto cap60s = profileFrom(R"({"version":1,"qmlFpsCap":"60","widgets":[]})");
            auto cap120 = profileFrom(R"({"version":1,"qmlFpsCap":120,"widgets":[]})");
            fpsCapValid = defCap.qmlFpsCap == "auto" && autoCap.qmlFpsCap == "auto" && cap0.qmlFpsCap == "0" &&
                          cap30.qmlFpsCap == "30" && cap60s.qmlFpsCap == "60" && cap120.qmlFpsCap == "120";
        }
        catch (...)
        {
            fpsCapValid = false;
        }
        for (const char *badCap : {R"({"version":1,"qmlFpsCap":"45","widgets":[]})",
                                   R"({"version":1,"qmlFpsCap":45,"widgets":[]})",
                                   R"({"version":1,"qmlFpsCap":true,"widgets":[]})"})
        {
            bool rejected = false;
            try { profileFrom(badCap); } catch (const std::exception &) { rejected = true; }
            fpsCapValid &= rejected;
        }
        add("qmlFpsCapProfileValidation", fpsCapValid);

        bool dsAnimValid = false;
        try
        {
            auto defDs = profileFrom(R"({"version":1,"widgets":[]})");
            auto onDs = profileFrom(R"({"version":1,"desktopSwitchAnimation":true,"widgets":[]})");
            auto offDs = profileFrom(R"({"version":1,"desktopSwitchAnimation":false,"widgets":[]})");
            dsAnimValid = defDs.desktopSwitchAnimation && onDs.desktopSwitchAnimation && !offDs.desktopSwitchAnimation;
        }
        catch (...)
        {
            dsAnimValid = false;
        }
        for (const char *badDs : {R"({"version":1,"desktopSwitchAnimation":"yes","widgets":[]})",
                                  R"({"version":1,"desktopSwitchAnimation":1,"widgets":[]})"})
        {
            bool rejected = false;
            try { profileFrom(badDs); } catch (const std::exception &) { rejected = true; }
            dsAnimValid &= rejected;
        }
        add("desktopSwitchAnimationValidation", dsAnimValid);

        auto savedProfile = current;
        current = profileFrom(
            R"({"version":1,"gpuMode":"dgpu","widgets":[{"id":"clock","type":"clock","surface":"top","group":"center","width":120,"height":32},{"id":"cpu","type":"cpu","surface":"desktop","width":200,"height":100}]})");
        compositor.forceIgpuFallback = false;
        compositor.preferDiscrete = true;
        const uint64_t resetsBefore = graphicsResets;
        resetGraphics();
        for (auto &t : tiles) paintHiddenTile(*t);
        const auto probe = probeGpuAdapters();
        bool handoffOk = tiles.size() == 2 && tiles[0]->redraws > 0 && tiles[1]->redraws > 0 &&
                         compositor.healthy() && graphicsResets == resetsBefore + 1;
        if (probe.haveDistinctDiscrete && canOpenAdapterLuid(probe.highPerfLuid))
            handoffOk &= compositor.isDiscrete;
        // Simulate charger unplug / PnP query-remove: forces iGPU fallback and rebuilds cleanly if discrete was active.
        releaseDiscreteGpuNow(L"acceptance unplug");
        if (compositor.isDiscrete) handoffOk = false;
        // Even on single-GPU machines where releaseDiscreteGpuNow needed no device rebuild, force a reset onto iGPU fallback.
        resetGraphics();
        for (auto &t : tiles) paintHiddenTile(*t);
        handoffOk &= compositor.forceIgpuFallback && !compositor.isDiscrete && compositor.healthy() &&
                     tiles.size() == 2 && tiles[0]->redraws > 0 && tiles[1]->redraws > 0;
        // Simulate reconnect settle: clears fallback and returns to preferred mode cleanly.
        reconcileGpuAfterChange(L"acceptance reconnect");
        for (auto &t : tiles) paintHiddenTile(*t);
        handoffOk &= !compositor.forceIgpuFallback && compositor.healthy() && tiles.size() == 2;
        current = std::move(savedProfile);
        compositor.preferDiscrete = (current.gpuMode == "dgpu");
        resetGraphics();
        add("gpuHandoffAndFallback", handoffOk);
    }
    {
        bool mmOk = true;
        Display d0{reinterpret_cast<HMONITOR>(1), {0, 0, 1920, 1080}, {0, 0, 1920, 1040}, 96, L"\\\\.\\DISPLAY1", true};
        Display d1{reinterpret_cast<HMONITOR>(2), {1920, 0, 3840, 1080}, {1920, 0, 3840, 1080}, 144, L"\\\\.\\DISPLAY3", false};
        std::vector<Display> ds{d0, d1};
        linkDisplays(ds);

        // 1. "all" widget targeting across connected displays + invalid string rejection.
        try
        {
            auto allProf = profileFrom(R"({"version":1,"widgets":[{"id":"allbar","type":"clock","surface":"top","monitor":"all","width":120,"height":36},{"id":"p0","type":"cpu","surface":"desktop","monitor":0,"width":160,"height":80}]})");
            const auto &aw = allProf.widgets[0];
            mmOk &= aw.allMonitors && onDisplay(aw, 0, ds[0]) && onDisplay(aw, 1, ds[1]);
            auto placed = arrange(allProf, ds);
            mmOk &= placed.size() == 3 && placed[0].w->id == "allbar" && placed[0].monitor == 0 &&
                    placed[1].w->id == "p0" && placed[1].monitor == 0 &&
                    placed[2].w->id == "allbar" && placed[2].monitor == 1;
        }
        catch (...) { mmOk = false; }
        {
            bool rejected = false;
            try { profileFrom(R"({"version":1,"widgets":[{"id":"bad","type":"clock","monitor":"secondary"}]})"); }
            catch (const std::exception &) { rejected = true; }
            mmOk &= rejected;
        }

        // 2. Disconnected monitorDevice non-collision: never fall back onto a different display holding that index.
        {
            Widget pinned;
            pinned.monitor = 1;
            pinned.monitorDevice = L"\\\\.\\DISPLAY2";
            mmOk &= !onDisplay(pinned, 0, ds[0]) && !onDisplay(pinned, 1, ds[1]);
            Widget matched;
            matched.monitor = 0;
            matched.monitorDevice = L"\\\\.\\display3";
            mmOk &= !onDisplay(matched, 0, ds[0]) && onDisplay(matched, 1, ds[1]);
        }

        // 3. island.monitor validation & --monitor arg generation.
        try
        {
            auto iDef = profileFrom(R"({"version":1,"dynamicIsland":{"enabled":true},"widgets":[]})");
            auto iPri = profileFrom(R"({"version":1,"dynamicIsland":{"enabled":true,"monitor":"primary"},"widgets":[]})");
            auto iAll = profileFrom(R"({"version":1,"dynamicIsland":{"enabled":true,"monitor":"all"},"widgets":[]})");
            auto iDev = profileFrom(R"({"version":1,"dynamicIsland":{"enabled":true,"monitor":"\\\\.\\DISPLAY3"},"widgets":[]})");
            auto iIdx = profileFrom(R"({"version":1,"dynamicIsland":{"enabled":true,"monitor":"1"},"widgets":[]})");
            auto iNum = profileFrom(R"({"version":1,"dynamicIsland":{"enabled":true,"monitor":1},"widgets":[]})");
            mmOk &= iDef.islandMonitor == "primary" && iPri.islandMonitor == "primary" &&
                    iAll.islandMonitor == "all" && iDev.islandMonitor == "\\\\.\\DISPLAY3" &&
                    iIdx.islandMonitor == "1" && iNum.islandMonitor == "1" &&
                    iAll.islandSignature != iPri.islandSignature &&
                    resolveIslandMonitorIndex(ds, "primary") == 0 &&
                    resolveIslandMonitorIndex(ds, "all") == -1 &&
                    resolveIslandMonitorIndex(ds, "1") == 1 &&
                    resolveIslandMonitorIndex(ds, "\\\\.\\display3") == 1 &&
                    resolveIslandMonitorIndex(ds, "\\\\.\\DISPLAY9") == -1;
            mmOk &= islandAnchorArgsFor(iPri, ds).find(L"--monitor") == std::wstring::npos &&
                    islandAnchorArgsFor(iAll, ds).find(L"--monitor all") != std::wstring::npos &&
                    islandAnchorArgsFor(iIdx, ds).find(L"--monitor \"\\\\.\\DISPLAY3\"") != std::wstring::npos;
        }
        catch (...) { mmOk = false; }
        for (const char *badIsland : {R"({"version":1,"dynamicIsland":{"enabled":true,"monitor":""},"widgets":[]})",
                                      R"({"version":1,"dynamicIsland":{"enabled":true,"monitor":-1},"widgets":[]})",
                                      R"({"version":1,"dynamicIsland":{"enabled":true,"monitor":true},"widgets":[]})",
                                      R"({"version":1,"dynamicIsland":{"enabled":true,"monitor":{}},"widgets":[]})"})
        {
            bool rejected = false;
            try { profileFrom(badIsland); } catch (const std::exception &) { rejected = true; }
            mmOk &= rejected;
        }

        // 4. panelAnchor (including vertical docks), Start fallback, and per-monitor fullscreen occlusion.
        {
            auto savedMonitors = monitors;
            auto savedDockEdge = current.dockEdge;
            monitors = ds;

            Tile bottomTile; bottomTile.screen = 0; bottomTile.w.surface = "dock"; bottomTile.rect = {500, 1032, 548, 1080};
            current.dockEdge = "bottom";
            POINT bp = panelAnchor(bottomTile);
            mmOk &= bp.x == 524 && bp.y == 1032;

            Tile topTile; topTile.screen = 0; topTile.w.surface = "top"; topTile.rect = {500, 0, 548, 40};
            POINT tp = panelAnchor(topTile);
            mmOk &= tp.x == 524 && tp.y == 40;

            Tile leftTile; leftTile.screen = 0; leftTile.w.surface = "dock"; leftTile.rect = {0, 400, 48, 448};
            current.dockEdge = "left";
            POINT lp = panelAnchor(leftTile);
            mmOk &= lp.x == 48 && lp.y == 424;

            Tile rightTile; rightTile.screen = 0; rightTile.w.surface = "dock"; rightTile.rect = {1872, 400, 1920, 448};
            current.dockEdge = "right";
            POINT rp = panelAnchor(rightTile);
            mmOk &= rp.x == 1872 && rp.y == 424;

            current.dockEdge = "bottom";
            std::vector<std::unique_ptr<Tile>> fakeTiles;
            auto st = std::make_unique<Tile>();
            st->screen = 0;
            st->w.type = "startMenu";
            st->w.surface = "dock";
            st->rect = {100, 1032, 148, 1080};
            st->visible = true;
            st->hwnd = reinterpret_cast<HWND>(1);
            fakeTiles.push_back(std::move(st));
            // Monitor 2 has no Start tile: must NOT reuse Monitor 1's tile and must fall back to rcWork.bottom - 8.
            POINT s2 = resolveStartAnchor(d1.handle, d1.work, ds, fakeTiles);
            mmOk &= s2.x == (d1.work.left + d1.work.right) / 2 && s2.y == d1.work.bottom - 8;
            // Monitor 1 has a Start tile: must anchor to Monitor 1's Start tile.
            POINT s1 = resolveStartAnchor(d0.handle, d0.work, ds, fakeTiles);
            mmOk &= s1.x == 124 && s1.y == 1032;

            std::vector<RECT> full2{d1.monitor};
            mmOk &= coveredByFullscreen({1920, 0, 3840, 40}, full2) && !coveredByFullscreen({0, 0, 1920, 40}, full2);

            current.dockEdge = savedDockEdge;
            monitors = std::move(savedMonitors);
        }
        add("multiMonitorValidation", mmOk);
    }
    results["passed"] = ok;
    bool wrote = writeAtomic(join(dir, L"runtime-acceptance.json"), json::dump(results));
    shutdown();
    return ok && wrote ? 0 : 53;
}
int listGraphicsAdapters()
{
    Sensors inventory;
    inventory.adapters();
    Value names;
    names.kind = Value::Array;
    for (const auto &adapter : inventory.gpu)
        names.array.emplace_back(utf8(adapter.name));
    const auto jsonNames = json::dump(names);
    DWORD written = 0;
    return WriteFile(GetStdHandle(STD_OUTPUT_HANDLE), jsonNames.data(), DWORD(jsonNames.size()),
                     &written, nullptr) && written == jsonNames.size() ? 0 : 1;
}
int probeHardware(const std::wstring &dir)
{
    CreateDirectoryW(dir.c_str(), nullptr);
    Sensors test;
    test.configure({"cpu", "memory", "network", "disk", "gpu", "vram"});
    Sleep(1250);
    test.sample();
    Value r;
    auto val = [](double v) { return std::isfinite(v) ? Value(v) : Value(); };
    r["cpuPercent"] = val(test.cpu);
    r["gpuEngineInstances"] = int(test.query.array(test.gpuPath()).size());
    r["gpuMemoryInstances"] = int(test.query.array(test.gpuMemPath()).size());
    r["physicalCores"] = int(test.coreMap.size());
    r["logicalReadings"] = int(test.threads.size());
    r["totalPhysicalBytes"] = val(test.memTotal);
    r["diskBytesPerSecond"] = val(test.disk);
    r["receiveBytesPerSecond"] = val(test.down);
    r["gpus"].kind = Value::Array;
    for (auto &g : test.gpu)
    {
        Value a;
        a["name"] = utf8(g.name);
        a["load"] = val(g.load);
        a["dedicatedUsedBytes"] = val(g.used);
        a["dedicatedBytes"] = val(g.total);
        r["gpus"].array.push_back(a);
    }
    return writeAtomic(join(dir, L"hardware-probe.json"), json::dump(r)) ? 0 : 58;
}
int checks(bool ui = false)
{
    try
    {
        // Lifecycle and recovery rules (lifecycle_check.hpp): codes 80-104.
        if (int failed = lifecycleChecks())
            return failed;
        // VPN, camera/microphone, lock keys and storage readouts (local_status_check.hpp): codes 240-249.
        if (int failed = localStatusSelfTest())
            return failed;
        // "Show icon" on bar readouts: drawn rows and Fit content widths (local_status_check.hpp): code 250.
        if (int failed = readoutIconSelfTest())
            return failed;
        // Fans: RPM to rotation, default fans, source parsers, readouts and profile options (fan_check.hpp): codes 400-409.
        if (int failed = fanSelfTest())
            return failed;
        // Joined desktop cards: geometry, snapping priority, seams, aligned strokes (card_join_check.hpp): codes 260-267.
        if (int failed = cardJoinSelfTest())
            return failed;
        // QML shells: enabled + acknowledged manifest filtering on a temp folder (qml_host.hpp): codes 520-528.
        if (int failed = qmlShellsSelfTest())
            return failed;
        // QML exclusive mode: shells + layout -> surfaces, OSD guard, taskbar (qml_exclusive.hpp): codes 530-539.
        if (int failed = qmlExclusiveSelfTest())
            return failed;
        // Explorer auto-hide while a QML shell replaces the taskbar, fake shell (native_taskbar.hpp): codes 540-549.
        if (int failed = nativeTaskbarAutoHideSelfTest())
            return failed;
        // Desktop Studio's own tray icon: menu entries and the re-announce after a new hook (tray.hpp): codes 550-556.
        if (int failed = runtimeTraySelfTest())
            return failed;
        {
            // Saving a sticky note updates it in place; any other change still rebuilds (code 230).
            auto base = profileFrom(R"({"version":1,"widgets":[{"id":"n","type":"note","surface":"top","width":120,"group":"right","noteText":"a"}]})").doc;
            auto text = profileFrom(R"({"version":1,"widgets":[{"id":"n","type":"note","surface":"top","width":120,"group":"right","noteText":"b"}]})").doc;
            auto wider = profileFrom(R"({"version":1,"widgets":[{"id":"n","type":"note","surface":"top","width":140,"group":"right","noteText":"b"}]})").doc;
            if (!noteTextOnlyChange(base, text) || noteTextOnlyChange(base, wider))
                return 230;
        }
        // Bar drag drop slots and ordering (bar_drag.hpp): codes 260-286.
        if (int failed = bardrag::selfTest())
            return 260 + failed;
        // In-place reload classification (reload_diff.hpp): codes 300-315.
        if (int failed = reloaddiff::selfTest())
            return 300 + failed;
        auto p = profileFrom(
            R"({"version":1,"widgets":[{"id":"a","type":"clock","surface":"top","width":80,"group":"left"},{"id":"b","type":"cpu","surface":"top","width":200,"group":"center"},{"id":"c","type":"memory","surface":"top","width":120,"group":"right"},{"id":"z","type":"cores","surface":"desktop","x":9999,"y":-99}]})");
        Display d{nullptr, {0, 0, 1920, 1080}, {0, 0, 1920, 1040}, 144, L"A", true};
        auto places = arrange(p, {d});
        if (places.size() != 4 || places[0].rect.right > places[1].rect.left ||
            places[1].rect.right > places[2].rect.left || places[3].rect.right > d.work.right ||
            places[3].rect.top < 0)
            return 31;
        if (!fullyCovered({0, 0, 100, 100}, {{0, 0, 40, 100}, {40, 0, 100, 100}}) ||
            fullyCovered({0, 0, 100, 100}, {{0, 0, 99, 100}}))
            return 32;
        if (neededSensors({"system", "cpu", "cores"}).size() != 2 || neededSensors({"clock"}).size())
            return 33;
        if (json::parse(json::dump(json::parse("{\"x\":\"\\ud83c\\udf1e\",\"n\":25}")))
                .get("x")
                .string.size() != 4)
            return 34;
        bool rejected = false;
        try
        {
            profileFrom("{\"version\":2,\"widgets\":[]}");
        }
        catch (...)
        {
            rejected = true;
        }
        if (!rejected)
            return 35;
        Sensors test;
        test.configure({"memory", "cpu"});
        Sleep(1100);
        test.sample();
        if (!(test.memTotal > 0) || test.coreMap.empty())
            return 36;
        test.configure({});
        if (test.query.q || test.active())
            return 37;
        if (ui)
        {
            if (displays().empty())
                return 38;
            if (FAILED(D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, &d2d)))
                return 39;
            release(d2d);
        }
        return 0;
    }
    catch (...)
    {
        return 40;
    }
}
} // namespace
// Crash records (crash.log, minidumps) are written by lifecycle::recordCrash, installed in wWinMain.
static int runtimeMain(HINSTANCE h);
int WINAPI wWinMain(HINSTANCE h, HINSTANCE, LPWSTR, int)
{
    lifecycle::readBuildIdentity();
    lifecycle::installCrashHandlers();
    lifecycle::registerTestHooks();
    const int code = runtimeMain(h);
    // lifecycle::logFile is only set for a runtime that runs a desktop (not tests or helpers).
    if (!lifecycle::logFile.empty())
        lifecycle::log(L"exit code " + std::to_wstring(code));
    return code;
}
static int runtimeMain(HINSTANCE h)
{
    instance = h;
    int argc = 0;
    DWORD expectedPid = 0;
    auto argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    if (!argv)
        return 1;
    // Runtime.exe --restore-native-taskbar <pid> <stamp> [profile]: the recovery helper.
    if((argc==4 || argc==5) && std::wstring(argv[1])==L"--restore-native-taskbar"){
        DWORD pid=wcstoul(argv[2],nullptr,10);
        auto stamp=wcstoull(argv[3],nullptr,10);
        std::wstring profileFile=argc==5?argv[4]:L"";
        LocalFree(argv);
        lifecycle::prepareCrashRecords(NativeTaskbarLease::stateFolder(profileFile),join(localDir(),L"crashes"));
        return NativeTaskbarLease::watch(pid,stamp,profileFile);
    }
    // Runtime.exe --test-crash-records <folder>: self-test of the crash writer (dump, log, rotation)
    // into a scratch folder, without crashing.
    if(argc==3 && std::wstring(argv[1])==L"--test-crash-records"){
        std::wstring folder=argv[2];LocalFree(argv);
        return lifecycleCrashRecordCheck(folder);
    }
    // Runtime.exe --tray-action <button name> <left|right>: used by the tray list panel to open an
    // app's own tray button or its context menu. Exit code 0 when a button matched.
    // Runtime.exe --tray-exe <executable> <tooltip> <left|right>: open an app's tray button from the
    // overflow flyout, matching it by its executable as the bar does.
    // Runtime.exe --tray-report <file>: for every running app with a tray icon, the names the bar
    // tries and the button Windows shows that they match. Read-only: nothing is pressed or opened.
    if((argc==3 || argc==4) && std::wstring(argv[1])==L"--tray-feed-check"){
        std::wstring file=argv[2];const bool announce=argc==4 && std::wstring(argv[3])==L"--announce";LocalFree(argv);
        SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
        return trayFeedCheck(file,announce);
    }
    if(argc==3 && std::wstring(argv[1])==L"--tray-report"){
        std::wstring file=argv[2];LocalFree(argv);
        SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
        HRESULT com=CoInitializeEx(nullptr,COINIT_APARTMENTTHREADED);
        std::vector<std::wstring> buttons;
        trayButtonAction({},false,&buttons);
        Value report;
        report["buttons"].kind=Value::Array;report["icons"].kind=Value::Array;
        for(auto &b:buttons)report["buttons"].array.push_back(Value(utf8(b)));
        HKEY root=nullptr;
        if(RegOpenKeyExW(HKEY_CURRENT_USER,L"Control Panel\\NotifyIconSettings",0,KEY_READ,&root)==ERROR_SUCCESS){
            auto running=TrayIconSource::runningExecutables();
            wchar_t name[256];
            for(DWORD i=0;;++i){
                DWORD length=DWORD(std::size(name));
                if(RegEnumKeyExW(root,i,name,&length,nullptr,nullptr,nullptr,nullptr)!=ERROR_SUCCESS)break;
                HKEY item=nullptr;
                if(RegOpenKeyExW(root,name,0,KEY_READ,&item)!=ERROR_SUCCESS)continue;
                auto readText=[&](const wchar_t *value)->std::wstring{
                    DWORD size=0;
                    if(RegGetValueW(item,nullptr,value,RRF_RT_REG_SZ,nullptr,nullptr,&size)!=ERROR_SUCCESS || !size)return std::wstring();
                    std::wstring text(size/sizeof(wchar_t),L'\0');
                    RegGetValueW(item,nullptr,value,RRF_RT_REG_SZ,nullptr,text.data(),&size);
                    text.resize(wcslen(text.c_str()));return text;
                };
                auto path=trayExecutablePath(readText(L"ExecutablePath"));
                auto tip=readText(L"InitialTooltip");
                RegCloseKey(item);
                auto base=trayBaseName(path);
                if(base.empty() || base==L"explorer.exe" || !running.count(base))continue;
                auto candidates=trayButtonCandidates(path,tip);
                int match=trayButtonMatch(buttons,candidates);
                Value entry;
                entry["exe"]=utf8(base);entry["tip"]=utf8(tip);entry["candidates"].kind=Value::Array;
                for(auto &c:candidates)entry["candidates"].array.push_back(Value(utf8(c)));
                entry["matched"]=match>=0?utf8(buttons[size_t(match)]):std::string();
                TrayPackage package;
                if(trayPackage(path,package))entry["package"]=utf8(package.family+L"!"+package.appId);
                report["icons"].array.push_back(entry);
            }
            RegCloseKey(root);
        }
        if(SUCCEEDED(com))CoUninitialize();
        return writeAtomic(file,json::dump(report))?0:1;
    }
    // Runtime.exe --connectivity <file>: writes the Bluetooth, Wi-Fi and microphone readings.
    if(argc==3 && std::wstring(argv[1])==L"--connectivity"){
        std::wstring file=argv[2];LocalFree(argv);
        HRESULT com=CoInitializeEx(nullptr,COINIT_APARTMENTTHREADED);
        ConnectivitySampler sampler;sampler.sample(true,true,true);
        if(SUCCEEDED(com))CoUninitialize();
        Value v;
        v["bluetoothPresent"]=sampler.bluetooth.present;v["bluetoothOn"]=sampler.bluetooth.on;
        v["bluetoothConnected"]=double(sampler.bluetooth.connected.size());v["bluetooth"]=utf8(bluetoothCaption(sampler.bluetooth));
        v["wifiPresent"]=sampler.wifi.present;v["wifiConnected"]=sampler.wifi.connected;v["wifiNamed"]=!sampler.wifi.name.empty();
        v["wifiSignal"]=double(sampler.wifi.signal);
        v["microphonePresent"]=sampler.microphone.present;v["microphoneMuted"]=sampler.microphone.muted;
        v["microphoneLevel"]=double(sampler.microphone.level);
        return writeAtomic(file,json::dump(v))?0:1;
    }
    // Runtime.exe --probe-fans [file]: every fan this PC reports and which sources answered, as JSON
    // on standard output (or into the file). Read-only; Studio lists these fans in its inspector.
    // Studio appends --self-test so an older Runtime.exe without this command does not start live.
    if(argc>=2 && std::wstring(argv[1])==L"--probe-fans"){
        std::wstring file=argc>=3 && std::wstring(argv[2]).rfind(L"--",0)!=0?argv[2]:L"";
        LocalFree(argv);
        HRESULT com=CoInitializeEx(nullptr,COINIT_MULTITHREADED);
        const auto report=fans::probeJson(fans::probe());
        if(SUCCEEDED(com))CoUninitialize();
        if(!file.empty())return writeAtomic(file,report)?0:1;
        DWORD written=0;
        return WriteFile(GetStdHandle(STD_OUTPUT_HANDLE),report.data(),DWORD(report.size()),&written,nullptr) &&
               written==report.size()?0:1;
    }
    // Runtime.exe --battery-rate <file>: writes one Battery drain reading, for diagnosing a device.
    if(argc==3 && std::wstring(argv[1])==L"--battery-rate"){
        std::wstring file=argv[2];LocalFree(argv);
        BatteryRateSampler sampler;sampler.sample();
        const auto &b=sampler.current;
        char text[256];
        snprintf(text,sizeof(text),"{\"present\":%s,\"known\":%s,\"charging\":%s,\"onAc\":%s,\"watts\":%.2f,\"capacityWh\":%.2f,\"fullWh\":%.2f,\"percent\":%d,\"secondsLeft\":%d}",
                 b.present?"true":"false",b.known?"true":"false",b.charging?"true":"false",b.onAc?"true":"false",
                 b.watts,b.capacityWh,b.fullWh,b.percent,b.secondsLeft);
        return writeAtomic(file,text)?0:1;
    }
    if(argc==5 && std::wstring(argv[1])==L"--tray-exe"){
        std::wstring path=argv[2],tip=argv[3];bool context=std::wstring(argv[4])==L"right";
        LocalFree(argv);
        SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
        HRESULT com=CoInitializeEx(nullptr,COINIT_APARTMENTTHREADED);
        bool done=false;
        // The overflow list runs this as its own process: ask the hook in Explorer for the live icons.
        {
            TrayFeed feed;
            POINT at{};GetCursorPos(&at);
            if(feed.start() && TrayFeed::requestReplay() && feed.waitForReplay(0,800)){
                TrayIcon live;
                if(feed.lookup(path,16,live) && live.liveCallback){
                    const auto before=trayVisibleWindows();
                    done=trayDeliverClick(live.liveWindow,live.liveId,live.liveCallback,live.liveVersion,context,at);
                    if(done && context)raiseTrayMenu(path,before);
                }
                if(!live.tip.empty())tip=live.tip;
            }
        }
        if(!done)done=trayButtonAction(trayButtonCandidates(path,tip),context,nullptr,path);
        if(!done && !context)done=activateTrayApp(path);
        if(SUCCEEDED(com))CoUninitialize();
        return done?0:1;
    }
    if(argc==4 && std::wstring(argv[1])==L"--tray-action"){
        std::wstring name=argv[2];bool context=std::wstring(argv[3])==L"right";
        LocalFree(argv);
        SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
        HRESULT com=CoInitializeEx(nullptr,COINIT_APARTMENTTHREADED);
        bool done=trayButtonAction({name},context);
        if(SUCCEEDED(com))CoUninitialize();
        return done?0:1;
    }
    home = localDir();
    layoutFile = join(home, L"layout.json");
    bool stop = false, inspect = false, test = false, uiTest = false, probe = false, startup = false;
    bool listAdapters = false, takeover = false;
    std::wstring galleryFile, joinsDir;
    for (int i = 1; i < argc; i++)
    {
        std::wstring a = argv[i];
        if (a == L"--render-widgets" && i + 1 < argc)
            galleryFile = argv[++i];
        else if (a == L"--render-joins" && i + 1 < argc)
            joinsDir = argv[++i];
        else if (a == L"--list-graphics-adapters")
            listAdapters = true;
        else if (a == L"--probe-hardware" && i + 1 < argc)
        {
            probe = true;
            home = argv[++i];
        }
        else if (a == L"--acceptance" && i + 1 < argc)
        {
            harness = true;
            home = argv[++i];
        }
        else if (a == L"--expected-pid" && i + 1 < argc)
            expectedPid = wcstoul(argv[++i], nullptr, 10);
        else if (a == L"--profile" && i + 1 < argc)
            layoutFile = argv[++i];
        else if (a == L"--stop" || a == L"--safe")
            stop = true;
        else if (a == L"--inspect")
            inspect = true;
        else if (a == L"--self-test")
            test = true;
        else if (a == L"--test-platform")
        {
            test = true;
            uiTest = true;
        }
        else if (a == L"--startup")
            startup = true;
        else if (a == L"--takeover" || a == L"--take-over")
            takeover = true;
        else if (a == L"--preview")
            preview = true;
    }
    LocalFree(argv);
    if (listAdapters)
        return listGraphicsAdapters();
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    if (!joinsDir.empty()) {
        // Joined desktop cards at 100% and 150% (card_join_check.hpp).
        if (FAILED(CoInitializeEx(nullptr,COINIT_APARTMENTTHREADED)))return 3;
        int rc=4;
        if (SUCCEEDED(D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED,&d2d)) &&
            SUCCEEDED(DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED,__uuidof(IDWriteFactory),(IUnknown **)&dw)))
            rc=renderJoinedCards(joinsDir);
        freeFonts();release(dw);release(d2d);CoUninitialize();
        return rc;
    }
    if (!galleryFile.empty()) {
        if (FAILED(CoInitializeEx(nullptr,COINIT_APARTMENTTHREADED)))return 3;
        int rc=4;
        if (SUCCEEDED(D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED,&d2d)) &&
            SUCCEEDED(DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED,__uuidof(IDWriteFactory),(IUnknown **)&dw)))
            rc=renderWidgetGallery(galleryFile.c_str());
        freeFonts();release(dw);release(d2d);CoUninitialize();
        return rc;
    }
    if (probe)
        return probeHardware(home);
    if (test)
        return checks(uiTest);
    if (!harness)
    {
        std::wstring absolute(32768, L'\0');
        DWORD length = GetFullPathNameW(layoutFile.c_str(), DWORD(absolute.size()), absolute.data(), nullptr);
        if (!length || length >= absolute.size()) return 2;
        absolute.resize(length);
        layoutFile = absolute;
        home = dirname(layoutFile);
        // Every real start, stop and exit leaves a line in runtime.log beside the profile.
        if (!inspect)
        {
            CreateDirectoryW(home.c_str(), nullptr);
            lifecycle::logFile = join(home, L"runtime.log");
        }
    }
    // Crash records: crash.log beside the profile; dumps in %LOCALAPPDATA%\DesktopStudio\crashes
    // (a test harness keeps both in its own folder).
    lifecycle::prepareCrashRecords(home, harness ? join(home, L"crashes") : join(localDir(), L"crashes"));
    std::wstring myImage(32768, L'\0');
    myImage.resize(GetModuleFileNameW(nullptr, myImage.data(), DWORD(myImage.size())));
    if (!lifecycle::logFile.empty())
        lifecycle::log(L"start: " + myImage + L" " + lifecycle::describeBuild() + L"; profile " + layoutFile +
                       (stop ? L"; --stop" : L"") + (startup ? L"; --startup" : L"") +
                       (takeover ? L"; --takeover" : L"") + (preview ? L"; --preview" : L""));
    auto existing = FindWindowW(ControlClass, nullptr);
    if (expectedPid && existing)
    {
        DWORD owner = 0;
        GetWindowThreadProcessId(existing, &owner);
        if (owner != expectedPid)
            return 7;
    }
    if (stop || inspect)
    {
        if (existing && stop)
            return lifecycle::stopRunning(existing);
        if (existing)
        {
            DWORD_PTR result = 0;
            SendMessageTimeoutW(existing, Inspect, 0, 0, SMTO_ABORTIFHUNG, 2500, &result);
        }
        else if(stop && !expectedPid){
            NativeTaskbarLease::restoreIfStopped();
            const bool marked = NativeTaskbarLease::anyMarked();
            lifecycle::log(marked ? L"stop: no runtime running, but a Windows taskbar is still hidden"
                                  : L"stop: no runtime running; Windows taskbar released");
            return marked ? 9 : 0;
        }
        else if (inspect)
            writeAtomic(join(home, L"performance.json"), "{\"running\":false,\"widgets\":[]}", false);
        return 0;
    }
    // One desktop, one copy. The installed copy always wins; a development or other copy never
    // replaces the installed one unless started with --takeover (see lifecycle::mayReplace).
    if (existing && !harness && !preview)
    {
        DWORD owner = 0;
        GetWindowThreadProcessId(existing, &owner);
        std::wstring theirs;
        if (HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION | SYNCHRONIZE, FALSE, owner))
        {
            std::wstring path(32768, L'\0');
            DWORD size = DWORD(path.size());
            if (QueryFullProcessImageNameW(process, 0, path.data(), &size)) theirs.assign(path.data(), size);
            if (!theirs.empty() && _wcsicmp(theirs.c_str(), myImage.c_str()) != 0)
            {
                if (!lifecycle::mayReplace(myImage, theirs, startup, takeover, lifecycle::installedFolder()))
                {
                    lifecycle::log(L"not started: " + theirs + L" already runs this desktop; start with --takeover to replace it");
                    CloseHandle(process);
                    return 8;
                }
                lifecycle::log(L"takeover: replacing " + theirs);
                DWORD_PTR result = 0;
                SendMessageTimeoutW(existing, WM_CLOSE, lifecycle::CloseByTakeover, LPARAM(GetCurrentProcessId()),
                                    SMTO_ABORTIFHUNG, 2500, &result);
                WaitForSingleObject(process, 5000);
            }
            CloseHandle(process);
        }
    }
    std::wstring mutex = runtimeMutexName();
    HANDLE single = CreateMutexW(nullptr, FALSE, mutex.c_str());
    if (!harness && (!single || GetLastError() == ERROR_ALREADY_EXISTS))
    {
        if (single)
            CloseHandle(single);
        lifecycle::log(L"not started: a runtime already runs this desktop");
        return 0;
    }
    CreateDirectoryW(home.c_str(), nullptr);
    // Started at sign-in by an installed copy: check the update source in the background.
    if (startup && !harness)
    {
        auto setup = join(binDir(), L"Setup.exe");
        // --sign-in: an update found now is applied at once; periodic checks wait for an idle session.
        if (GetFileAttributesW(setup.c_str()) != INVALID_FILE_ATTRIBUTES)
            launchExe(setup, L"--check-for-updates --quiet --sign-in");
    }
    // Icons dragged onto the bar or into the overflow are remembered beside the profile.
    if(!harness)trayIcons.overridesPath=join(home,L"tray.json");    // The profile, or failing that Studio's last good save or the copy this runtime last loaded.
    std::wstring startupNotice;
    if (!harness)
    {
        lifecycle::LoadedProfile loaded;
        std::wstring problems;
        if (!lifecycle::loadProfile(layoutFile, loaded, problems))
        {
            bool anyCandidate = false;
            for (const auto &c : lifecycle::profileCandidates(layoutFile))
                if (GetFileAttributesW(c.c_str()) != INVALID_FILE_ATTRIBUTES) { anyCandidate = true; break; }
            if (!anyCandidate)
            {
                if (qmlExclusive.refresh())
                {
                    loaded.profile = Profile{};
                    loaded.source = layoutFile;
                    lifecycle::log(L"profile: no layout.json yet; starting empty profile for active QML shell");
                }
                else if (startup)
                {
                    lifecycle::log(L"startup: no layout.json yet; waiting for first Studio launch");
                    CloseHandle(single);
                    return 0;
                }
                else
                {
                    lifecycle::log(L"not started: no layout.json yet; launching Studio for initial setup");
                    CloseHandle(single);
                    const auto studio = join(binDir(), L"Studio.exe");
                    if (GetFileAttributesW(studio.c_str()) != INVALID_FILE_ATTRIBUTES)
                        launchExe(studio, L"--profile " + quote(layoutFile));
                    return 0;
                }
            }
            else
            {
                lifecycle::log(L"not started: no usable profile (" + problems + L")");
                CloseHandle(single);
                lifecycle::noticeBeforeExit(L"Desktop Studio could not start",
                                            L"The layout file could not be used. Open Desktop Studio to repair it; details are in runtime.log.");
                return 2;
            }
        }
        if (loaded.source != layoutFile)
        {
            lifecycle::log(L"profile: started from " + filebase(loaded.source) + L" because " + problems);
            startupNotice = L"Your layout file could not be used, so the last working layout is shown. Details are in runtime.log.";
        }
        else if (!loaded.bytes.empty())
            lifecycle::rememberLoaded(layoutFile, loaded.bytes);
        current = std::move(loaded.profile);
        if (qmlExclusive.refresh()) // a QML shell is on: start with the empty layout, not a flash of the bars
            try { current = profileFrom(qmlExclusive.effective(loaded.bytes)); } catch (...) {}
        configuredTheme = current.theme;
        useSystemTheme();
        compositor.preferDiscrete = (current.gpuMode == "dgpu");
        syncRuntimeGpuSidecar();
        // A fallback leaves lastProfile empty-different, so a repaired layout.json is picked up.
        lastProfile = (loaded.source == layoutFile && !loaded.bytes.empty()) ? loaded.bytes : std::string();
        nativeTaskbar.profile = layoutFile;
    }
    if (FAILED(CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED)))
        return 3;
    if (FAILED(D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, &d2d)) ||
        FAILED(DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory), (IUnknown **)&dw)))
        return 4;
    auto reg = [&](LPCWSTR name, WNDPROC proc) {
        WNDCLASSEXW wc{sizeof(wc)};
        wc.lpfnWndProc = proc;
        wc.hInstance = h;
        wc.lpszClassName = name;
        wc.hCursor = LoadCursor(nullptr, IDC_ARROW);
        return RegisterClassExW(&wc);
    };
    if (!reg(ControlClass, controlProc) || !reg(TileClass, tileProc) || !reg(EdgeClass, edgeProc))
        return 5;
    if (harness)
    {
        int code = acceptance(home);
        if (single)
            CloseHandle(single);
        CoUninitialize();
        return code;
    }
    control = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE, ControlClass, L"Desktop Studio Runtime",
                              WS_POPUP, 0, 0, 0, 0, nullptr, nullptr, h, nullptr);
    if (!control)
        return 6;
    taskIcons.destination(control);
    shellRestart = RegisterWindowMessageW(L"TaskbarCreated");
    tray.start(control, join(binDir(), L"Studio.exe"), layoutFile);
    if(!harness && !preview){
        trayIcons.live=[](const std::wstring &path,int size,TrayIcon &out){return trayFeed.lookup(path,size,out);};
        if(trayFeed.start(control,TrayFeedChanged))startTrayHook(0);
    }
    if(!harness && !preview)setTick(TimerUpdates,true,6u*60*60*1000);
    inspectorChanged=RegisterWindowMessageW(L"DesktopStudio.MediaInspector.1");
    editorPlaybackDemand=tray.inspectorDemand();
    WTSRegisterSessionNotification(control, NOTIFY_FOR_THIS_SESSION);
    for (auto g : {&GUID_SESSION_DISPLAY_STATUS, &GUID_BATTERY_PERCENTAGE_REMAINING, &GUID_ACDC_POWER_SOURCE})
        powerSubs.push_back(RegisterPowerSettingNotification(control, g, DEVICE_NOTIFY_WINDOW_HANDLE));
    {
        DsDevBroadcastDeviceInterfaceW dbi{};
        dbi.dbcc_size = sizeof(dbi);
        dbi.dbcc_devicetype = DBT_DEVTYP_DEVICEINTERFACE;
        dbi.dbcc_classguid = DisplayAdapterInterfaceGuid;
        gpuDeviceNotify = RegisterDeviceNotificationW(control, &dbi, DEVICE_NOTIFY_WINDOW_HANDLE);
    }
    RegisterHotKey(control, 1, MOD_WIN | MOD_ALT | MOD_NOREPEAT, 'S');
    barKeys.registerHotkey(control); // keyboard access to the dock and bars (bar_accessibility.hpp)
    for (DWORD e : {EVENT_SYSTEM_FOREGROUND, EVENT_SYSTEM_MINIMIZESTART, EVENT_SYSTEM_MINIMIZEEND,
                    EVENT_SYSTEM_DESKTOPSWITCH, EVENT_OBJECT_SHOW, EVENT_OBJECT_HIDE, EVENT_OBJECT_CREATE,
                    EVENT_OBJECT_DESTROY, EVENT_OBJECT_LOCATIONCHANGE, EVENT_OBJECT_NAMECHANGE,
                    EVENT_OBJECT_REORDER, EVENT_OBJECT_CLOAKED, EVENT_OBJECT_UNCLOAKED})
        hooks.push_back(
            SetWinEventHook(e, e, nullptr, winEvent, 0, 0, WINEVENT_OUTOFCONTEXT | WINEVENT_SKIPOWNPROCESS));
    helpers.init(home);
    readTaskbarConsumer();
    readMediaConsumers();
    if (!profileWatch.start(home))
    {
        lifecycle::log(L"profile: cannot watch " + home + L" for changes; retrying");
        SetTimer(control, lifecycle::WatchRetryTimer, 2000, nullptr);
    }
    // Reconcile a profile saved between the initial read and arming the directory watch.
    if(!reload())reflow(true);
    if (!startupNotice.empty())
    {
        lifecycle::showNotice(control, L"Desktop Studio", startupNotice);
        SetTimer(control, lifecycle::NoticeTimer, 30000, nullptr);
    }
    report();
    health::watchUptime(home); // runtime-health.json after two minutes up (health_marker.hpp)
    MSG msg{};
    bool quit = false;
    while (!quit)
    {
        std::vector<HANDLE> handles;
        std::vector<int> types;
        auto add = [&](HANDLE handle, int type) {
            if (handle)
            {
                handles.push_back(handle);
                types.push_back(type);
            }
        };
        if (profileWatch.armed)
            add(profileWatch.event, 1);
        if (helpers.mediaWatch.armed)
            add(helpers.mediaWatch.event, 2);
        if (helpers.addonWatch.armed)
            add(helpers.addonWatch.event, 3);
        add(helpers.media.hProcess, 4);
        add(helpers.addons.hProcess, 5);
        add(taskbarConsumer, 6);
        add(tray.ownerProcess(), 7);
        add(islandProcess.handle(), 8);
        add(wallpaperProcess.handle(), 9);
        add(lidFoldProcess.handle(), 10);
        // Camera and microphone consent store (local_status.hpp): signalled when an app starts or stops.
        add(privacyWatch.events[0], 11);
        add(privacyWatch.events[1], 11);
        qmlShellHosts.addHandles(add); // QML shells (qml_host.hpp): watch, timer and hosts, type 12
        DWORD wait = MsgWaitForMultipleObjectsEx(DWORD(handles.size()), handles.data(), INFINITE, QS_ALLINPUT,
                                                 MWMO_INPUTAVAILABLE);
        if (wait < handles.size())
        {
            switch (types[wait])
            {
            case 12:
                qmlShellHosts.signaled(handles[wait]);
                if (qmlExclusive.refresh()) // a shell turned on or off: reload layout.json in its new form
                {
                    lastProfile.clear();
                    oneShot(TimerProfile, 30);
                }
                break;
            case 11:
                if (privacyWatch.changed(handles[wait]))
                    markType("privacy", "camera or microphone use changed");
                break;
            case 9:
                wallpaperProcess.exited();
                break;
            case 10:
                lidFoldProcess.exited();
                break;
            case 8:
                islandProcess.exited();
                break;
            case 7:
                tray.editorExited();
                syncInspectorDemand();
                break;
            case 1:
                if (profileWatch.changed(filebase(layoutFile)))
                    oneShot(TimerProfile, 65);
                if (!profileWatch.armed)
                {
                    // Re-arming failed even after reopening the folder: retry until it works.
                    lifecycle::log(L"profile: lost the watch on " + home + L"; retrying");
                    SetTimer(control, lifecycle::WatchRetryTimer, 2000, nullptr);
                }
                break;
            case 2: {
                auto names = helpers.mediaWatch.changes();
                bool state = false, consumer = false;
                for (auto &n : names)
                {
                    state |= n == L"*" || _wcsicmp(n.c_str(), L"state.json") == 0;
                    consumer |= n == L"*" || _wcsicmp(n.c_str(), L"task-list-consumer.json") == 0 ||
                                _wcsnicmp(n.c_str(), L"consumer-", 9) == 0;
                }
                if (state)refreshMediaState();
                if (consumer)
                {
                    readTaskbarConsumer();
                    readMediaConsumers();
                    adjustDemand();
                }
                break;
            }
            case 3:
                if (helpers.addonWatch.changed(L"values.json") && helpers.load(false))
                    markType("addon", "addon data");
                break;
            case 4:
                helpers.unmap();
                Helpers::stopProc(helpers.media);
                setTick(TimerSpectrum, false, 0);
                markType("nowPlaying", "media host stopped");
                markType("lyrics", "media host stopped");
                adjustDemand();
                break;
            case 6:
                CloseHandle(taskbarConsumer);
                taskbarConsumer = nullptr;
                taskbarConsumerPid = 0;
                adjustDemand();
                break;
            case 5:
                Helpers::stopProc(helpers.addons);
                markType("addon", "addon host stopped");
                adjustDemand();
                break;
            }
        }
        else if (wait == WAIT_FAILED)
        {
            if (!ending)
                lifecycle::log(L"exit: waiting for events failed (error " + std::to_wstring(GetLastError()) + L")");
            shutdown();
        }
        while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE))
        {
            if (msg.message == WM_QUIT)
            {
                quit = true;
                break;
            }
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
    }
    CloseHandle(single);
    CoUninitialize();
    return 0;
}
