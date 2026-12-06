#pragma once

// Exclusive mode for QML shells (qmlhost\CONTRACT.md "Exclusive mode"). While any QML shell is
// enabled and acknowledged (and not parked after crashing or quitting), the runtime applies an
// empty layout in place of layout.json, as if the user had switched to an empty profile:
//   - no top bar, dock or desktop widgets (so no tiles, no edge reservations, no EdgeClass windows),
//   - no Dynamic Island (and with it no volume/brightness/media indicators or island notifications),
//   - no video wallpaper, no Studio Start menu on the Windows key, no control center on Win+A and
//     no preloaded Panels.exe control center,
//   - the theme and every other setting stay, so turning the last shell off reloads layout.json
//     exactly as it was (the same reload path a profile change takes; no restart).
// What a shell still gets: the tray hook and feed (DesktopStudioTray.dll), Media.exe on demand as
// before (QmlHost does not register as a consumer; it reads Media.exe's audio mapping when present),
// Windows' own volume/brightness pop-ups kept away (osd_guard.hpp; it needs no Desktop Studio OSD,
// only the island's volume/brightness/replaceNativeOsd flags, which are honoured), and Windows'
// taskbar hidden on every display when any running shell's shell.json has "hideWindowsTaskbar"
// (default true) through NativeTaskbarLease and its guardian; a screen reader keeps it visible.
// HiddenTaskbarSpace then hands only the hidden taskbar's own strip back to the work area (never
// space another app bar, such as a QML PanelWindow, reserved). The shell's own AppBars reserve.
// layout.json itself is never written.
namespace qmlexclusive
{
// Marks the applied layout as the exclusive one. native_taskbar.hpp and main.cpp's adjustDemand
// (qmlExclusiveLayout, qmlNativeOsd) read the same key; the self-test checks they agree.
constexpr char Key[] = "_qmlShellExclusive";

struct Shell
{
    bool wanted = false, parked = false, hideWindowsTaskbar = true;
};
struct Decision
{
    bool exclusive = false, hideWindowsTaskbar = false;
    bool operator==(const Decision &o) const { return exclusive == o.exclusive && hideWindowsTaskbar == o.hideWindowsTaskbar; }
    bool operator!=(const Decision &o) const { return !(*this == o); }
};

// Harness and preview runtimes run no shells and so never go exclusive.
inline Decision decide(const std::vector<Shell> &shells, bool harnessOrPreview)
{
    Decision d;
    if (harnessOrPreview)
        return d;
    for (auto &s : shells)
        if (s.wanted && !s.parked)
        {
            d.exclusive = true;
            d.hideWindowsTaskbar |= s.hideWindowsTaskbar;
        }
    return d;
}

inline bool exclusiveLayout(const Value &doc) { return doc.get(Key).flag(false); }

// The layout text the runtime parses: layout.json unchanged, or its exclusive (empty) form.
// Text that is no JSON object is passed through, so profileFrom rejects it as before.
inline std::string effective(const std::string &bytes, const Decision &d)
{
    if (!d.exclusive)
        return bytes;
    Value doc;
    try
    {
        doc = json::parse(bytes);
    }
    catch (...)
    {
        return bytes;
    }
    if (doc.kind != Value::Object)
        return bytes;
    Value none;
    none.kind = Value::Array;
    doc["widgets"] = none;
    doc["reserveEdge"] = false;
    doc["hideWindowsTaskbar"] = d.hideWindowsTaskbar;
    doc.object.erase("wallpaper");
    auto object = [&](Value &parent, const char *key) -> Value & {
        Value &v = parent[key];
        if (v.kind != Value::Object)
            v = Value(), v.kind = Value::Object;
        return v;
    };
    if (doc.get("dynamicIsland").kind == Value::Object)
        doc["dynamicIsland"]["enabled"] = false; // volume/brightness/replaceNativeOsd stay for the OSD guard
    Value &panels = object(doc, "shellPanels");
    Value &start = object(panels, "start");
    start["host"] = "windows";
    start["keepReady"] = false;
    object(panels, "control")["hotkey"] = false;
    doc[Key] = true;
    return json::dump(doc);
}

struct NativeOsd
{
    bool volume = false, brightness = false;
};
// Which of Windows' own pop-ups the OSD guard keeps away (before harness/preview/lock gating):
// with the island replacing them, or with a QML shell that shows its own. A screen reader announces
// Windows' pop-ups, so with one running they always stay.
inline NativeOsd nativeOsd(const Value &doc, bool screenReader)
{
    const auto &island = doc.get("dynamicIsland");
    const bool replace = !screenReader && (island.get("enabled").flag(false) || exclusiveLayout(doc)) &&
                         island.get("replaceNativeOsd").flag(true);
    return {replace && island.get("volume").flag(true), replace && island.get("brightness").flag(true)};
}

// What runs for an applied (effective) profile; mirrors the checks main.cpp makes.
struct Plan
{
    bool topBar = false, dock = false, desktopWidgets = false, island = false, islandNotifications = false,
         videoWallpaper = false, edgeReservations = false, studioStartMenu = false, controlCenter = false,
         trayHook = true, hideNativeVolumeOsd = false, hideNativeBrightnessOsd = false, hideWindowsTaskbar = false;
};
inline Plan plan(const Profile &p, const std::vector<Display> &screens, bool screenReader)
{
    Plan out;
    for (auto &w : p.widgets)
    {
        out.topBar |= w.surface == "top";
        out.dock |= w.surface == "dock";
        out.desktopWidgets |= w.surface == "desktop";
    }
    out.island = !p.islandSignature.empty(); // island_host.hpp starts the island from the signature
    out.islandNotifications = out.island && p.doc.get("dynamicIsland").get("notifications").flag(false);
    out.videoWallpaper = !WallpaperProcess::signature(p.doc).empty();
    out.edgeReservations = p.reserve && (out.topBar || out.dock);
    const auto &panels = p.doc.get("shellPanels");
    out.studioStartMenu = panels.get("start").get("host").str() == "studio";
    out.controlCenter = !exclusiveLayout(p.doc) && panels.get("control").get("hotkey").flag(true);
    const auto osd = nativeOsd(p.doc, screenReader);
    out.hideNativeVolumeOsd = osd.volume;
    out.hideNativeBrightnessOsd = osd.brightness;
    out.hideWindowsTaskbar = !NativeTaskbarLease::hiddenDisplays(p, screens, screenReader).empty();
    return out;
}
} // namespace qmlexclusive

// Declared before adjustDemand in main.cpp.
bool qmlExclusiveLayout(const Value &doc) { return qmlexclusive::exclusiveLayout(doc); }
QmlNativeOsd qmlNativeOsd(const Value &doc, bool screenReader)
{
    auto osd = qmlexclusive::nativeOsd(doc, screenReader);
    return {osd.volume, osd.brightness};
}

// The runtime's current decision, from the shell manifests and the hosts' parked state.
class QmlExclusiveMode
{
    qmlexclusive::Decision state;
    std::map<std::wstring, qmlexclusive::Shell> last; // a manifest being rewritten keeps its last state

  public:
    const qmlexclusive::Decision &decision() const { return state; }
    // Re-reads the manifests; true when the decision changed (the caller then reloads the layout).
    bool refresh()
    {
        std::vector<qmlexclusive::Shell> shells;
        std::map<std::wstring, qmlexclusive::Shell> seen;
        if (!harness && !preview)
            for (auto &m : qmlshells::scan(qmlshells::root()))
            {
                qmlexclusive::Shell s;
                if (m.readable)
                    s = {m.wanted(), false, m.hideWindowsTaskbar};
                else if (last.count(m.id))
                    s = last[m.id];
                s.parked = qmlShellHosts.parked(m.id);
                seen[m.id] = s;
                shells.push_back(s);
            }
        last = std::move(seen);
        const auto next = qmlexclusive::decide(shells, harness || preview);
        if (next == state)
            return false;
        state = next;
        lifecycle::log(next.exclusive ? std::wstring(L"qml: a QML shell is on; Desktop Studio's bars, dock, widgets and island are paused") +
                                            (next.hideWindowsTaskbar ? L" and Windows' taskbar is hidden" : L"")
                                      : L"qml: no QML shell is on; the layout is loaded again");
        return true;
    }
    std::string effective(const std::string &bytes) const { return qmlexclusive::effective(bytes, state); }
};
QmlExclusiveMode qmlExclusive;

// --self-test: the exclusive-mode decision over manifests and a layout. Codes 530-539.
inline int qmlExclusiveSelfTest()
{
    using namespace qmlexclusive;
    // Shells -> decision.
    const Shell on{true, false, true}, onShowTaskbar{true, false, false}, parked{true, true, true}, off{false, false, true};
    if (decide({}, false).exclusive || decide({off}, false).exclusive || decide({parked}, false).exclusive ||
        decide({on}, true).exclusive)
        return 530;
    if (decide({on}, false) != Decision{true, true} || decide({onShowTaskbar}, false) != Decision{true, false} ||
        decide({onShowTaskbar, on}, false) != Decision{true, true} || decide({parked, onShowTaskbar}, false) != Decision{true, false})
        return 531;
    // Layout -> what runs.
    const std::string layout =
        R"({"version":1,"reserveEdge":true,"hideWindowsTaskbar":true,"theme":{"accent":"#ff0000"},)"
        R"("dynamicIsland":{"enabled":true,"notifications":true,"volume":true,"brightness":false},)"
        R"("wallpaper":{"kind":"video","path":"C:/x.mp4"},"shellPanels":{"start":{"host":"studio"},"control":{"hotkey":true}},)"
        R"("widgets":[{"id":"clock","type":"clock","surface":"top","group":"center","width":120,"height":32},)"
        R"({"id":"t","type":"tasks","surface":"dock","monitor":0},{"id":"cpu","type":"cpu","surface":"desktop","width":200,"height":100}]})";
    std::vector<Display> screens(2);
    for (size_t i = 0; i < screens.size(); ++i)
    {
        screens[i].handle = reinterpret_cast<HMONITOR>(i + 1);
        screens[i].monitor = screens[i].work = RECT{LONG(i) * 1920, 0, LONG(i + 1) * 1920, 1080};
        screens[i].dpi = 96;
        screens[i].primary = i == 0;
        screens[i].name = L"\\\\.\\DISPLAY" + std::to_wstring(i + 1);
    }
    try
    {
        if (effective(layout, Decision{}) != layout)
            return 532; // not exclusive: layout.json is applied as it is
        const auto normal = plan(profileFrom(layout), screens, false);
        if (!normal.topBar || !normal.dock || !normal.desktopWidgets || !normal.island || !normal.islandNotifications ||
            !normal.videoWallpaper || !normal.edgeReservations || !normal.studioStartMenu || !normal.controlCenter ||
            !normal.hideNativeVolumeOsd || normal.hideNativeBrightnessOsd || !normal.hideWindowsTaskbar)
            return 533;
        const auto profile = profileFrom(effective(layout, Decision{true, true}));
        const auto shell = plan(profile, screens, false);
        if (shell.topBar || shell.dock || shell.desktopWidgets || shell.island || shell.islandNotifications ||
            shell.videoWallpaper || shell.edgeReservations || shell.studioStartMenu || shell.controlCenter || !shell.trayHook)
            return 534; // every Desktop Studio surface is off
        if (!shell.hideNativeVolumeOsd || shell.hideNativeBrightnessOsd || profile.theme.accent != 0xff0000 ||
            !qmlExclusiveLayout(profile.doc))
            return 535; // Windows' volume pop-up stays away (the island's brightness flag is kept); theme kept
        // No dock, yet Windows' taskbar goes on every display (native_taskbar.hpp reads the same key).
        if (NativeTaskbarLease::hiddenDisplays(profile, screens, false).size() != 2 ||
            !NativeTaskbarLease::hiddenDisplays(profile, screens, true).empty())
            return 536;
        const auto reader = plan(profile, screens, true);
        if (reader.hideNativeVolumeOsd || reader.hideWindowsTaskbar)
            return 537; // a screen reader keeps Windows' pop-ups and taskbar
        const auto shown = plan(profileFrom(effective(layout, Decision{true, false})), screens, false);
        if (shown.hideWindowsTaskbar || shown.dock)
            return 538; // "hideWindowsTaskbar": false keeps Windows' taskbar
        // An island-less layout still keeps both pop-ups away under a shell; replaceNativeOsd:false keeps them.
        const auto bare = plan(profileFrom(effective(R"({"version":1,"widgets":[]})", Decision{true, true})), screens, false);
        const auto kept = plan(profileFrom(effective(R"({"version":1,"dynamicIsland":{"replaceNativeOsd":false},"widgets":[]})",
                                                     Decision{true, true})), screens, false);
        if (!bare.hideNativeVolumeOsd || !bare.hideNativeBrightnessOsd || kept.hideNativeVolumeOsd || kept.hideNativeBrightnessOsd ||
            plan(profileFrom(R"({"version":1,"hideWindowsTaskbar":true,"widgets":[]})"), screens, false).hideWindowsTaskbar)
            return 539;
    }
    catch (...)
    {
        return 539;
    }
    // shell.json "hideWindowsTaskbar": default true, false when set.
    wchar_t temp[MAX_PATH];
    if (!GetTempPathW(MAX_PATH, temp))
        return 539;
    const std::wstring base = join(temp, L"ds-qml-exclusive-" + std::to_wstring(GetCurrentProcessId()) + L"-" +
                                             std::to_wstring(GetTickCount64()));
    CreateDirectoryW(base.c_str(), nullptr);
    int failed = 0;
    for (auto [id, text] : {std::pair<const wchar_t *, const char *>{L"plain", R"({"enabled":true,"acknowledged":true})"},
                            {L"shown", R"({"enabled":true,"acknowledged":true,"hideWindowsTaskbar":false})"}})
    {
        CreateDirectoryW(join(base, id).c_str(), nullptr);
        writeAtomic(join(join(base, id), L"shell.json"), text, false);
    }
    const auto list = qmlshells::scan(base);
    if (list.size() != 2 || list[0].id != L"plain" || !list[0].hideWindowsTaskbar || list[1].hideWindowsTaskbar)
        failed = 539;
    for (auto *id : {L"plain", L"shown"})
    {
        DeleteFileW(join(join(base, id), L"shell.json").c_str());
        RemoveDirectoryW(join(base, id).c_str());
    }
    RemoveDirectoryW(base.c_str());
    return failed;
}
