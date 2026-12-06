// LidFold.exe — folds the desktop shut in 3D as the laptop lid closes.
//
//   LidFold.exe                 run in the background (one instance per session)
//   LidFold.exe --probe         list sensors, angle candidates, the display and what the effect would use
//   LidFold.exe --parent <pid> --stop-event <name>   as started by the runtime (Appearance → Effects → Lid fold)
//   LidFold.exe --render <png> [--progress 0..1] [--desktop] [--size WxH]
//                               draw one frame offline (synthetic desktop unless --desktop)
//   LidFold.exe --self-test     learning, motion and rendering checks without touching the screen
//   LidFold.exe --demo          fold and unfold the real screen once, without needing a sensor
//   LidFold.exe --stop          close a running instance
//
// Settings and what was learned live in %LOCALAPPDATA%\DesktopStudio\lidfold.json; events in lidfold.log.
#define WINVER 0x0A00
#define _WIN32_WINNT 0x0A00
#include "angle.hpp"
#include "fold.hpp"
#include <shellscalingapi.h>
#include <cstdio>
#include <cwchar>

using namespace lidfold;

namespace
{
const wchar_t OverlayClass[] = L"DesktopStudio.LidFold.Overlay";

std::wstring dataDir()
{
    wchar_t buf[MAX_PATH]{};
    DWORD n = GetEnvironmentVariableW(L"LOCALAPPDATA", buf, MAX_PATH);
    std::wstring dir = (n && n < MAX_PATH) ? std::wstring(buf) : std::wstring(L".");
    dir += L"\\DesktopStudio";
    CreateDirectoryW(dir.c_str(), nullptr);
    return dir;
}

void appendLog(const std::wstring &dir, const std::vector<std::string> &lines)
{
    if (lines.empty())
        return;
    std::wstring path = dir + L"\\lidfold.log";
    WIN32_FILE_ATTRIBUTE_DATA a{};
    if (GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &a) && a.nFileSizeLow > 256 * 1024)
        DeleteFileW(path.c_str());
    FILE *f = _wfopen(path.c_str(), L"ab");
    if (!f)
        return;
    SYSTEMTIME t;
    GetLocalTime(&t);
    for (auto &l : lines)
        fprintf(f, "%04d-%02d-%02d %02d:%02d:%02d  %s\r\n", t.wYear, t.wMonth, t.wDay, t.wHour, t.wMinute, t.wSecond,
                l.c_str());
    fclose(f);
}

double now()
{
    static LARGE_INTEGER freq = [] {
        LARGE_INTEGER f;
        QueryPerformanceFrequency(&f);
        return f;
    }();
    LARGE_INTEGER c;
    QueryPerformanceCounter(&c);
    return double(c.QuadPart) / double(freq.QuadPart);
}

void say(const char *fmt, ...)
{
    va_list a;
    va_start(a, fmt);
    vprintf(fmt, a);
    va_end(a);
    fflush(stdout);
}

// GUI-subsystem exe: attach to the console that started us so --probe and --self-test can print.
void attachConsole()
{
    HANDLE out = GetStdHandle(STD_OUTPUT_HANDLE);
    if (out && out != INVALID_HANDLE_VALUE && GetFileType(out) != FILE_TYPE_UNKNOWN)
        return; // already redirected to a file or pipe
    if (AttachConsole(ATTACH_PARENT_PROCESS))
    {
        freopen("CONOUT$", "w", stdout);
        freopen("CONOUT$", "w", stderr);
    }
}

const wchar_t *argValue(int argc, wchar_t **argv, const wchar_t *name)
{
    for (int i = 1; i + 1 < argc; i++)
        if (!wcscmp(argv[i], name))
            return argv[i + 1];
    return nullptr;
}
bool hasArg(int argc, wchar_t **argv, const wchar_t *name)
{
    for (int i = 1; i < argc; i++)
        if (!wcscmp(argv[i], name))
            return true;
    return false;
}

// ---- --probe ---------------------------------------------------------------------------------------------------

int probe()
{
    std::vector<std::string> log;
    auto sensors = probeSensors(&log);
    for (auto &l : log)
        say("%s\n", l.c_str());
    log.clear();
    Learner learner;
    learner.path = dataDir() + L"\\lidfold.json";
    learner.load();
    learner.candidates = buildCandidates(sensors);
    for (int i = 0; i < 10; i++)
    {
        for (auto &s : sensors)
            s.read();
        learner.observe(now(), sensors);
        Sleep(100);
    }
    say("\n%zu angle candidates from %zu usable sensors\n", learner.candidates.size(), sensors.size());
    for (auto &c : learner.candidates)
        say("  %-4s %3d  %-7s %s  [%s]\n", c.trusted ? "typed" : "", c.prior,
            c.history.empty() ? "-" : std::to_string(int(c.history.back().second)).append(" deg").c_str(),
            c.label.c_str(), c.key.c_str());
    if (Candidate *c = learner.chosen())
        say("\nusing: %s (%s)\n", c->label.c_str(),
            learner.confirmed ? "confirmed by an earlier lid close"
                              : (learner.canDrive() ? "provisional, will confirm on the next lid close"
                                                    : "learning only until a lid close confirms it"));
    else
        say("\nusing: nothing. No sensor reports a lid angle on this device, so the fold can't follow the lid.\n");
    for (auto &e : learner.events)
        say("  %s\n", e.c_str());

    Panel panel;
    if (findPanel(panel, &log))
    {
        Renderer r;
        if (r.init(panel.adapter.Get(), &log, false))
        {
            log.push_back("renderer: " + r.adapterName);
            Capture cap;
            if (cap.start(r, panel, &log))
                log.push_back(cap.mode == Capture::Duplication ? "capture: desktop duplication" : "capture: GDI");
        }
    }
    else
        log.push_back("display: none found");
    // Can an overlay hide itself from capture here? Checked on a window that is never shown.
    HWND test = CreateWindowExW(WS_EX_TOOLWINDOW, L"STATIC", L"", WS_POPUP, 0, 0, 1, 1, nullptr, nullptr, nullptr,
                                nullptr);
    log.push_back(std::string("overlay exclusion from capture: ") +
                  (SetWindowDisplayAffinity(test, WDA_EXCLUDEFROMCAPTURE) ? "supported" : "not supported"));
    DestroyWindow(test);
    say("\n");
    for (auto &l : log)
        say("%s\n", l.c_str());
    return 0;
}

// ---- --render --------------------------------------------------------------------------------------------------

int render(int argc, wchar_t **argv)
{
    const wchar_t *out = argValue(argc, argv, L"--render");
    if (!out)
        return 2;
    FoldParams p;
    if (auto v = argValue(argc, argv, L"--progress"))
        p.progress = _wtof(v);
    p.opaque = true;
    UINT w = 1280, h = 800;
    if (auto v = argValue(argc, argv, L"--size"))
        swscanf(v, L"%ux%u", &w, &h);
    std::vector<std::string> log;
    Panel panel;
    bool desktop = hasArg(argc, argv, L"--desktop");
    if (desktop)
    {
        if (!findPanel(panel, &log))
        {
            log.push_back("display: no active built-in panel found");
            for (auto &l : log)
                say("%s\n", l.c_str());
            return 1;
        }
        w = UINT(panel.rect.right - panel.rect.left), h = UINT(panel.rect.bottom - panel.rect.top);
    }
    Renderer r;
    if (!r.init(desktop ? panel.adapter.Get() : nullptr, &log))
    {
        for (auto &l : log)
            say("%s\n", l.c_str());
        return 1;
    }
    if (desktop)
    {
        Capture cap;
        cap.start(r, panel, &log);
        for (int i = 0; i < 20 && !cap.grab(r, panel, 100); i++)
            ;
    }
    else
    {
        auto px = syntheticDesktop(w, h);
        r.setSource(px.data(), w, h, w * 4);
    }
    std::vector<unsigned char> pixels;
    bool ok = r.hasSource && r.renderToPixels(w, h, p, pixels) && savePng(out, pixels, w, h);
    for (auto &l : log)
        say("%s\n", l.c_str());
    say("%s %ls (%ux%u, progress %.2f, %s)\n", ok ? "wrote" : "FAILED", out, w, h, p.progress,
        r.adapterName.c_str());
    return ok ? 0 : 1;
}

// ---- --self-test -----------------------------------------------------------------------------------------------

int failures = 0;
void check(bool ok, const char *what)
{
    say("%s  %s\n", ok ? "PASS" : "FAIL", what);
    failures += !ok;
}

// A simulated accelerometer in the lid. `flipZ` models a vendor whose Z axis points into the screen.
Sensor fakeAccel(const char *id, double hingeDeg, bool flipZ = false, double baseTilt = 0)
{
    Sensor s;
    s.id = id;
    s.name = id;
    s.kind = SensorKind::Accelerometer;
    s.hasVector = s.vectorValid = true;
    double t = (hingeDeg + baseTilt) / Deg;
    s.x = 0;
    s.y = -std::sin(t);
    s.z = std::cos(t) * (flipZ ? -1 : 1);
    return s;
}

void sweep(Learner &l, std::vector<Sensor> &sensors, double &t, double from, double to, double seconds,
           bool flipZ = false)
{
    for (double k = 0; k <= 1.0001; k += 0.02)
    {
        double a = from + (to - from) * k;
        for (auto &s : sensors)
        {
            Sensor next = fakeAccel(s.id.c_str(), a, flipZ);
            s.x = next.x, s.y = next.y, s.z = next.z;
        }
        l.observe(t, sensors);
        t += seconds * 0.02;
    }
}

int selfTest()
{
    // Fixtures and renders go to %TEMP%, never into the user's profile.
    wchar_t temp[MAX_PATH]{};
    GetTempPathW(MAX_PATH, temp);
    std::wstring dir = std::wstring(temp) + L"DesktopStudio-lidfold-selftest";
    CreateDirectoryW(dir.c_str(), nullptr);

    {
        std::vector<Sensor> sensors = {fakeAccel("lid", 110)};
        Learner l;
        l.path = dir + L"\\a.json";
        DeleteFileW(l.path.c_str());
        l.candidates = buildCandidates(sensors);
        check(l.candidates.size() == 8, "one accelerometer yields 8 axis/sign candidates");
        double t = 0;
        sweep(l, sensors, t, 110, 110, 1);
        Candidate *c = l.chosen();
        check(c && c->key == "gravity|lid|1++", "the standard Windows axis convention is picked first");
        check(l.canDrive() && !l.confirmed, "a typed lid accelerometer may drive before confirmation");
        double d = 0;
        check(c && c->evaluate(sensors, d) && std::fabs(d - 110) < 0.5, "lid accelerometer reads 110 deg as 110");
        sweep(l, sensors, t, 110, 6, 1.2);
        l.lidClosed(t);
        check(l.confirmed && l.chosenKey == "gravity|lid|1++", "a lid close confirms the source that swept down");
        Learner again;
        again.path = l.path;
        again.load();
        check(again.chosenKey == l.chosenKey && again.confirmed, "the confirmed source is saved and reloaded");
    }
    {
        // A vendor with an inverted Z axis: the standard formula reads 70 deg while the lid is at 110.
        std::vector<Sensor> sensors = {fakeAccel("lid", 110, true)};
        Learner l;
        l.path = dir + L"\\b.json";
        DeleteFileW(l.path.c_str());
        l.candidates = buildCandidates(sensors);
        double t = 0;
        sweep(l, sensors, t, 110, 110, 1, true);
        Candidate *c = l.chosen();
        check(c && c->key != "gravity|lid|1++", "a formula reading a closing lid while in use is never chosen");
        check(!l.canDrive(), "an untyped variant only learns until it is confirmed");
        sweep(l, sensors, t, 110, 5, 1.0, true);
        l.lidClosed(t);
        double d = 0;
        check(l.confirmed && l.chosen() && l.chosen()->evaluate(sensors, d) && d < 10,
              "the inverted variant is learned from one lid close");
        check(l.canDrive(), "once confirmed it drives the fold");
    }
    {
        // Two accelerometers (convertible): the pair formula wins and ignores the base being tilted.
        // A flat base reads -1 g on Z; tilting the whole laptop by 20 deg rotates both readings alike.
        Sensor base = fakeAccel("base", 0);
        base.y = std::sin(20 / Deg), base.z = -std::cos(20 / Deg);
        std::vector<Sensor> sensors = {fakeAccel("lid", 100, false, 20), base};
        Learner l;
        l.path = dir + L"\\c.json";
        DeleteFileW(l.path.c_str());
        l.candidates = buildCandidates(sensors);
        l.observe(0, sensors);
        Candidate *c = l.chosen();
        double d = 0;
        check(c && c->formula == Candidate::GravityPair && c->evaluate(sensors, d) && std::fabs(d - 100) < 1,
              "an accelerometer pair measures the hinge with the base tilted 20 deg");
    }
    {
        Settings s;
        Motion m;
        double t = 0, p = 0;
        for (int i = 0; i < 120; i++, t += 1.0 / 60)
            p = m.update(t, 1.0 / 60, true, 70, s);
        check(p == 0, "a lid resting at 70 deg (or a static wrong reading) never folds the screen");
        Motion m2;
        t = 0;
        for (int i = 0; i < 30; i++, t += 1.0 / 60)
            m2.update(t, 1.0 / 60, true, 110, s);
        for (int i = 0; i <= 60; i++, t += 1.0 / 60)
            p = m2.update(t, 1.0 / 60, true, 110 - 75.0 * i / 60, s);
        check(p > 0.5, "closing from 110 to 35 deg folds more than halfway");
        for (int i = 0; i < 60 * 4; i++, t += 1.0 / 60)
            p = m2.update(t, 1.0 / 60, true, 35, s);
        check(p < 0.01, "holding the lid still at 35 deg gives the screen back");
        for (int i = 0; i < 60; i++, t += 1.0 / 60)
            p = m2.update(t, 1.0 / 60, false, 0, s);
        check(p == 0, "losing the sensor unfolds");
    }
    {
        std::vector<std::string> log;
        Renderer r;
        bool ok = r.init(nullptr, &log);
        for (auto &l : log)
            say("      %s\n", l.c_str());
        check(ok, "Direct3D pipeline and shaders build");
        if (ok)
        {
            const UINT w = 640, h = 400;
            auto px = syntheticDesktop(w, h);
            r.setSource(px.data(), w, h, w * 4);
            std::vector<unsigned char> open, half, closing;
            FoldParams p;
            p.opaque = true;
            r.renderToPixels(w, h, p, open);
            auto at = [&](const std::vector<unsigned char> &v, UINT x, UINT y) { return &v[(size_t(y) * w + x) * 4]; };
            int diff = 0;
            for (UINT y = 20; y < h - 20; y += 37)
                for (UINT x = 20; x < w - 20; x += 41)
                    for (int c = 0; c < 3; c++)
                        diff = std::max(diff, std::abs(int(at(open, x, y)[c]) - int(at(px, x, y)[c])));
            check(diff <= 3, "unfolded, the render matches the desktop pixel for pixel");
            p.progress = 0.5;
            r.renderToPixels(w, h, p, half);
            p.progress = 0.9;
            r.renderToPixels(w, h, p, closing);
            auto luminance = [&](const std::vector<unsigned char> &v, UINT y0, UINT y1) {
                double sum = 0;
                for (UINT y = y0; y < y1; y++)
                    for (UINT x = 0; x < w; x++)
                        sum += at(v, x, y)[0] + at(v, x, y)[1] + at(v, x, y)[2];
                return sum / ((y1 - y0) * w * 3.0);
            };
            // Detail left in a band of rows: summed neighbour differences, high when sharp.
            auto detail = [&](const std::vector<unsigned char> &v, UINT y0, UINT y1) {
                double sum = 0;
                for (UINT y = y0; y < y1; y++)
                    for (UINT x = 0; x + 1 < w; x++)
                        for (int c = 0; c < 3; c++)
                            sum += std::abs(int(at(v, x, y)[c]) - int(at(v, x + 1, y)[c])) +
                                   std::abs(int(at(v, x, y)[c]) - int(at(v, x, y + 1)[c]));
                return sum / ((y1 - y0) * w);
            };
            const UINT topA = h / 10, topB = h / 5, hingeA = h * 4 / 5, hingeB = h * 9 / 10;
            say("      detail (top / hinge band): open %.1f / %.1f, half %.1f / %.1f, closing %.1f / %.1f\n",
                detail(open, topA, topB), detail(open, hingeA, hingeB), detail(half, topA, topB),
                detail(half, hingeA, hingeB), detail(closing, topA, topB), detail(closing, hingeA, hingeB));
            check(luminance(half, 0, h / 4) > 25 && luminance(closing, 0, h / 4) > 25,
                  "the fold keeps covering the whole screen (no empty band at the top)");
            // How much of each band's own detail survives (content differs between bands, so compare each to itself).
            auto kept = [&](const std::vector<unsigned char> &v, UINT y0, UINT y1) {
                return detail(v, y0, y1) / std::max(1e-6, detail(open, y0, y1));
            };
            check(kept(half, hingeA, hingeB) > 0.6 && kept(half, topA, topB) < 0.7 * kept(half, hingeA, hingeB),
                  "halfway: sharp at the hinge, blurred toward the free edge");
            check(kept(closing, topA, topB) < 0.15 && kept(closing, hingeA, hingeB) < 0.6,
                  "nearly closed: the blur has reached the hinge and the screen reads as covered");
            check(luminance(closing, 0, h) < 0.8 * luminance(open, 0, h), "nearly closed: the screen is dimmed");
            for (const wchar_t *n : {L"open", L"half", L"closing"})
            {
                auto &v = !wcscmp(n, L"open") ? open : !wcscmp(n, L"half") ? half : closing;
                savePng(dir + L"\\" + n + L".png", v, w, h);
            }
            say("      renders: %ls\\{open,half,closing}.png (%s)\n", dir.c_str(), r.adapterName.c_str());
            // Verify renderer closes all GPU handles and recovers cleanly on a fresh D3D11 device.
            r.close();
            bool recovered = r.deviceLost() && r.init(nullptr, &log) && !r.deviceLost();
            if (recovered)
            {
                r.setSource(px.data(), w, h, w * 4);
                std::vector<unsigned char> after;
                recovered = r.renderToPixels(w, h, p, after) && !after.empty();
            }
            check(recovered, "renderer releases GPU handles and recovers cleanly after device reset");
        }
    }
    {
        check(isInternalTechnology(DISPLAYCONFIG_OUTPUT_TECHNOLOGY_INTERNAL) &&
                  isInternalTechnology(DISPLAYCONFIG_OUTPUT_TECHNOLOGY_DISPLAYPORT_EMBEDDED) &&
                  isInternalTechnology(DISPLAYCONFIG_OUTPUT_TECHNOLOGY_UDI_EMBEDDED) &&
                  isInternalTechnology(DISPLAYCONFIG_OUTPUT_TECHNOLOGY_LVDS) &&
                  !isInternalTechnology(DISPLAYCONFIG_OUTPUT_TECHNOLOGY_HDMI) &&
                  !isInternalTechnology(DISPLAYCONFIG_OUTPUT_TECHNOLOGY_DISPLAYPORT_EXTERNAL),
              "internal output technologies include eDP/UDI/LVDS and exclude external outputs");
        Panel external;
        external.rect = {0, 0, 1920, 1080};
        external.internal = false;
        check(!canFoldPanel(external, 0.8), "external-only display (!panel.internal) never activates fold");
        Panel internal;
        internal.rect = {0, 0, 1920, 1080};
        internal.internal = true;
        check(canFoldPanel(internal, 0.8) && !canFoldPanel(internal, 0.0),
              "active internal panel activates fold only when progress > 0");
        Panel detected;
        check(!findPanel(detected) || detected.internal,
              "findPanel returns only an active internal display");
    }
    say("%s\n", failures ? "SELF-TEST FAILED" : "SELF-TEST PASSED");
    return failures ? 1 : 0;
}

// ---- live ------------------------------------------------------------------------------------------------------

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
#ifndef DBT_DEVTYP_DEVICEINTERFACE
#define DBT_DEVTYP_DEVICEINTERFACE 0x00000005
#endif
struct LidFoldDevBroadcastInterfaceW
{
    DWORD dbcc_size;
    DWORD dbcc_devicetype;
    DWORD dbcc_reserved;
    GUID dbcc_classguid;
    wchar_t dbcc_name[1];
};
const GUID LidFoldDisplayAdapterGuid = {0x5b45201d, 0xf2f2, 0x4f3b, {0x85, 0xbb, 0x30, 0xff, 0x1f, 0x95, 0x35, 0x99}};

struct Live
{
    bool lidClosed = false, displayChanged = false, gpuResetNeeded = false, quit = false;
};

LRESULT CALLBACK overlayProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    if (msg == WM_NCCREATE)
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, LONG_PTR(reinterpret_cast<CREATESTRUCTW *>(lp)->lpCreateParams));
    auto *live = reinterpret_cast<Live *>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    switch (msg)
    {
    case WM_NCHITTEST:
        return HTTRANSPARENT;
    case WM_MOUSEACTIVATE:
        return MA_NOACTIVATE;
    case WM_POWERBROADCAST:
        if (wp == PBT_POWERSETTINGCHANGE && live)
        {
            auto *s = reinterpret_cast<POWERBROADCAST_SETTING *>(lp);
            if (IsEqualGUID(s->PowerSetting, GUID_LIDSWITCH_STATE_CHANGE) && s->DataLength >= sizeof(DWORD) &&
                *reinterpret_cast<DWORD *>(s->Data) == 0)
                live->lidClosed = true;
        }
        return TRUE;
    case WM_DEVICECHANGE:
        if (live)
        {
            if (wp == DBT_DEVICEQUERYREMOVE || wp == DBT_DEVICEREMOVEPENDING || wp == DBT_DEVICEREMOVECOMPLETE)
                live->gpuResetNeeded = true;
            else if (wp == DBT_DEVICEARRIVAL || wp == DBT_DEVNODES_CHANGED)
                live->displayChanged = true;
        }
        return TRUE;
    case WM_QUERYENDSESSION:
        if (live && (lp & ENDSESSION_CLOSEAPP))
            live->gpuResetNeeded = true;
        return TRUE;
    case WM_DISPLAYCHANGE:
    case WM_DPICHANGED:
        if (live)
            live->displayChanged = true;
        return 0;
    case WM_CLOSE:
    case WM_ENDSESSION:
        if (live)
            live->quit = true;
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

// Exit code the runtime reads as "this device can't do it": it stops retrying.
constexpr int Unsupported = 23;

// The runtime passes its own process and a stop event; LidFold exits when either fires.
struct Owner
{
    HANDLE parent = nullptr, stop = nullptr;
    bool gone() const
    {
        return (parent && WaitForSingleObject(parent, 0) == WAIT_OBJECT_0) ||
               (stop && WaitForSingleObject(stop, 0) == WAIT_OBJECT_0);
    }
};

int run(bool demo, const Owner &owner)
{
    HANDLE single = CreateMutexW(nullptr, TRUE, demo ? nullptr : L"Local\\DesktopStudio.LidFold");
    if (!demo && GetLastError() == ERROR_ALREADY_EXISTS)
        return 0;
    std::wstring dir = dataDir();
    std::vector<std::string> log;
    Learner learner;
    learner.path = dir + L"\\lidfold.json";
    learner.load();
    std::vector<Sensor> sensors;
    if (!demo)
    {
        sensors = probeSensors(&log);
        learner.candidates = buildCandidates(sensors);
        if (learner.candidates.empty())
        {
            log.push_back("no lid angle source on this device; exiting");
            appendLog(dir, log);
            learner.save("no-sensor");
            return Unsupported;
        }
    }
    Panel panel;
    Renderer r;
    Overlay overlay;
    Capture capture;
    Live live;
    bool hasInternalPanel = findPanel(panel, &log) && panel.internal;
    if (demo && !hasInternalPanel)
    {
        log.push_back("no active built-in panel; skipping demo");
        appendLog(dir, log);
        return 0;
    }
    bool ready = false;
    if (hasInternalPanel)
        ready = r.init(panel.adapter.Get(), &log, false) && overlay.create(r, panel.rect, overlayProc, &live, &log);
    else
    {
        log.push_back("no active built-in panel; waiting for display change");
        ready = overlay.createWindow(RECT{0, 0, 1, 1}, overlayProc, &live, &log);
    }
    if (!ready)
    {
        log.push_back("can't draw the fold on this system; exiting");
        appendLog(dir, log);
        if (!demo)
            learner.save("no-renderer");
        return Unsupported;
    }
    if (!demo)
        learner.save("running");
    capture.frozen = !overlay.excluded;
    HPOWERNOTIFY lid = RegisterPowerSettingNotification(overlay.hwnd, &GUID_LIDSWITCH_STATE_CHANGE,
                                                        DEVICE_NOTIFY_WINDOW_HANDLE);
    HDEVNOTIFY gpuDevNotify = nullptr;
    {
        LidFoldDevBroadcastInterfaceW dbi{};
        dbi.dbcc_size = sizeof(dbi);
        dbi.dbcc_devicetype = DBT_DEVTYP_DEVICEINTERFACE;
        dbi.dbcc_classguid = LidFoldDisplayAdapterGuid;
        gpuDevNotify = RegisterDeviceNotificationW(overlay.hwnd, &dbi, DEVICE_NOTIFY_WINDOW_HANDLE);
    }
    if (!lid)
        log.push_back("lid switch notifications unavailable: learning can't confirm a source");
    log.push_back("started with " + std::to_string(learner.candidates.size()) + " candidates" +
                  (learner.chosenKey.empty() ? "" : ", saved source " + learner.chosenKey));
    appendLog(dir, log);
    log.clear();

    Motion motion;
    double start = now(), last = start, visibleSince = 0, nextRead = 0;
    bool fast = false;
    while (!live.quit)
    {
        MSG msg;
        while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE))
        {
            if (msg.message == WM_QUIT)
                live.quit = true;
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
        if (owner.gone())
            live.quit = true;
        double t = now(), dt = std::min(0.1, t - last);
        last = t;
        if (live.gpuResetNeeded || (hasInternalPanel && r.deviceLost()) || live.displayChanged)
        {
            const bool forceRebind = live.gpuResetNeeded || (hasInternalPanel && r.deviceLost());
            live.gpuResetNeeded = false;
            live.displayChanged = false;
            Panel next;
            if (findPanel(next) && next.internal)
            {
                const bool wasMissing = !hasInternalPanel || !overlay.attached() || r.deviceLost();
                DXGI_ADAPTER_DESC1 nd{};
                const bool haveDesc = next.adapter && SUCCEEDED(next.adapter->GetDesc1(&nd));
                const bool adapterChanged = haveDesc &&
                                            (nd.AdapterLuid.LowPart != r.adapterLuid.LowPart ||
                                             nd.AdapterLuid.HighPart != r.adapterLuid.HighPart);
                hasInternalPanel = true;
                panel = next;
                if (forceRebind || adapterChanged || wasMissing)
                {
                    overlay.show(false);
                    capture.stop();
                    overlay.detachDevice();
                    r.close();
                    if (r.init(panel.adapter.Get(), &log, false))
                        overlay.reattach(r, panel.rect, &log);
                }
                else
                {
                    overlay.move(r, panel.rect);
                    if (capture.mode != Capture::None)
                        capture.start(r, panel);
                }
            }
            else
            {
                hasInternalPanel = false;
                panel = Panel{};
                overlay.show(false);
                capture.stop();
                overlay.detachDevice();
                r.close();
            }
        }
        double p = 0;
        if (demo)
        {
            double k = (t - start) / 2.4; // fold over 2.4 s, hold, unfold
            p = k < 1 ? k : k < 1.5 ? 1 : k < 2.5 ? 2.5 - k : 0;
            p = p * p * (3 - 2 * p);
            if (k > 2.6)
                live.quit = true;
        }
        else
        {
            if (t >= nextRead || fast)
            {
                for (auto &s : sensors)
                    s.read();
                learner.observe(t, sensors);
                nextRead = t + 0.1;
                for (auto &e : learner.events)
                    log.push_back(e);
                learner.events.clear();
            }
            if (live.lidClosed)
            {
                live.lidClosed = false;
                learner.lidClosed(t);
                log.insert(log.end(), learner.events.begin(), learner.events.end());
                learner.events.clear();
                motion = Motion();
            }
            Candidate *c = learner.chosen();
            bool have = c && learner.canDrive() && !c->history.empty() && c->history.back().first > t - 0.5;
            p = motion.update(t, dt, have, have ? c->history.back().second : 0, learner.settings);
            // Poll fast only while the lid is near or past the threshold.
            bool closing = have && motion.angle < learner.settings.startAngle + 15;
            if (closing != fast)
            {
                fast = closing;
                if (c && c->sensorA >= 0)
                    sensors[size_t(c->sensorA)].setInterval(fast ? 16 : 100);
                if (c && c->sensorB >= 0)
                    sensors[size_t(c->sensorB)].setInterval(fast ? 16 : 100);
            }
        }
        if (!log.empty())
        {
            appendLog(dir, log);
            log.clear();
        }
        if (hasInternalPanel && canFoldPanel(panel, p) && overlay.attached())
        {
            if (!overlay.visible)
            {
                capture.start(r, panel, &log);
                // Prime a frame before the overlay covers anything.
                for (int i = 0; i < 6 && !capture.grab(r, panel, 50); i++)
                    ;
                visibleSince = t;
            }
            capture.grab(r, panel, 0);
            FoldParams fp;
            fp.progress = p;
            fp.blur = learner.settings.blur;
            if (r.hasSource && overlay.present(r, fp))
                overlay.show(true);
            // Never leave the screen covered for long, whatever the sensor says.
            if (t - visibleSince > 15)
            {
                log.push_back("fold held for 15 s; releasing the screen");
                motion = Motion();
                p = 0;
            }
        }
        if ((!hasInternalPanel || !canFoldPanel(panel, p)) && (overlay.visible || capture.mode != Capture::None || r.hasSource))
        {
            overlay.show(false);
            capture.stop();
            r.hasSource = false;
        }
        if (overlay.visible)
            continue; // Present(1) paces the loop at the display's refresh rate
        HANDLE wake[2];
        DWORD count = 0;
        if (owner.parent)
            wake[count++] = owner.parent;
        if (owner.stop)
            wake[count++] = owner.stop;
        MsgWaitForMultipleObjects(count, wake, FALSE, fast ? 16 : 100, QS_ALLINPUT);
    }
    overlay.show(false);
    if (gpuDevNotify)
        UnregisterDeviceNotification(gpuDevNotify);
    if (lid)
        UnregisterPowerSettingNotification(lid);
    overlay.destroy();
    if (!demo)
        learner.save("stopped");
    if (single)
        CloseHandle(single);
    return 0;
}
} // namespace

int wmain(int argc, wchar_t **argv)
{
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    if (FAILED(CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED)))
        return 1;
    int code;
    if (hasArg(argc, argv, L"--probe"))
        attachConsole(), code = probe();
    else if (hasArg(argc, argv, L"--render"))
        attachConsole(), code = render(argc, argv);
    else if (hasArg(argc, argv, L"--self-test"))
        attachConsole(), code = selfTest();
    else if (hasArg(argc, argv, L"--stop"))
    {
        HWND existing = FindWindowW(OverlayClass, nullptr);
        if (existing)
            PostMessageW(existing, WM_CLOSE, 0, 0);
        code = existing ? 0 : 1;
    }
    else
    {
        Owner owner;
        if (auto pid = argValue(argc, argv, L"--parent"))
            owner.parent = OpenProcess(SYNCHRONIZE, FALSE, DWORD(wcstoul(pid, nullptr, 10)));
        if (auto name = argValue(argc, argv, L"--stop-event"))
            owner.stop = OpenEventW(SYNCHRONIZE, FALSE, name);
        if (argValue(argc, argv, L"--parent") && !owner.parent)
            code = 0; // the runtime that started us is already gone
        else
            code = run(hasArg(argc, argv, L"--demo"), owner);
        if (owner.parent)
            CloseHandle(owner.parent);
        if (owner.stop)
            CloseHandle(owner.stop);
    }
    CoUninitialize();
    return code;
}
