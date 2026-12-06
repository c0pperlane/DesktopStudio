// Drives the production processes on a private Win32 desktop. Its notification area
// acknowledges shell traffic; the editor, native popup menus and runtime are real.
#include <windows.h>
#include <shellapi.h>
#include <wtsapi32.h>
#include <algorithm>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <string>
#include <vector>

namespace {
std::wstring bin, desktopName, profile;
HWND shell;
HANDLE job;
std::vector<HANDLE> children;
int additions, removals;

void check(bool ok, const char *message) {
    if (!ok) throw std::runtime_error(message);
}

LRESULT CALLBACK shellProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    if (msg == WM_COPYDATA) {
        const auto &copy = *reinterpret_cast<COPYDATASTRUCT *>(lp);
        // The desktop shell receives the operation immediately after the signature.
        if (copy.dwData == 1 && copy.lpData && copy.cbData >= 2 * sizeof(DWORD)) {
            DWORD operation;
            CopyMemory(&operation, static_cast<const BYTE *>(copy.lpData) + sizeof(DWORD), sizeof(operation));
            if (operation == NIM_ADD) ++additions;
            if (operation == NIM_DELETE) ++removals;
            return TRUE;
        }
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

template<class F> void until(F ready, const char *failure) {
    const auto deadline = GetTickCount64() + 12000;
    do {
        MSG m;
        while (PeekMessageW(&m, nullptr, 0, 0, PM_REMOVE)) {
            TranslateMessage(&m);
            DispatchMessageW(&m);
        }
        if (ready()) return;
        MsgWaitForMultipleObjects(0, nullptr, FALSE, 25, QS_ALLINPUT);
    } while (GetTickCount64() < deadline);
    throw std::runtime_error(failure);
}

DWORD pidOf(HWND window) {
    DWORD pid = 0;
    GetWindowThreadProcessId(window, &pid);
    return pid;
}

HANDLE launch(const wchar_t *name, const std::wstring &file) {
    const std::wstring exe = bin + L"\\" + name;
    std::wstring command = L"\"" + exe + L"\" --profile \"" + file + L"\"";
    STARTUPINFOW si{sizeof(si)};
    si.lpDesktop = desktopName.data();
    PROCESS_INFORMATION child{};
    check(CreateProcessW(exe.c_str(), command.data(), nullptr, nullptr, FALSE, CREATE_SUSPENDED,
                         nullptr, bin.c_str(), &si, &child), "could not launch isolated process");
    if (!AssignProcessToJobObject(job, child.hProcess)) {
        TerminateProcess(child.hProcess, 1);
        CloseHandle(child.hThread);
        CloseHandle(child.hProcess);
        throw std::runtime_error("could not isolate child processes in the fixture job");
    }
    children.push_back(child.hProcess);
    ResumeThread(child.hThread);
    CloseHandle(child.hThread);
    return child.hProcess;
}

HWND endpoint(const std::wstring &file) {
    auto name = L"Desktop Studio Editor | " + bin + L"\\Studio.exe | " + file;
    return FindWindowW(nullptr, name.c_str());
}

HWND editorWindow(DWORD pid) {
    for (HWND w = nullptr; (w = FindWindowExW(nullptr, w, nullptr, L"Desktop Studio"));)
        if (pidOf(w) == pid) return w;
    return nullptr;
}

void post(HWND target, UINT message, WPARAM wp = 0, LPARAM lp = 0) {
    check(target && PostMessageW(target, message, wp, lp), "could not post to fixture window");
}

bool exited(HANDLE child) { return WaitForSingleObject(child, 0) == WAIT_OBJECT_0; }

void checkInspectorDemand(HWND control,HWND editor) {
    const wchar_t *name=L"DesktopStudio.MediaInspector.1";
    auto path=std::filesystem::path(profile).parent_path()/L"media-session"/L"demand.json";
    for (int level : {1,2,0}) {
        if (level) check(SetPropW(editor,name,reinterpret_cast<HANDLE>(static_cast<UINT_PTR>(level))),"cannot set fixture inspector demand");
        else RemovePropW(editor,name);
        post(control,RegisterWindowMessageW(name),reinterpret_cast<WPARAM>(editor));
        until([&] {
            std::ifstream input(path);
            std::string json((std::istreambuf_iterator<char>(input)),std::istreambuf_iterator<char>());
            return json.find(level?"\"media\":true":"\"media\":false")!=std::string::npos &&
                   json.find(level==2?"\"lyrics\":true":"\"lyrics\":false")!=std::string::npos &&
                   json.find("\"visualizer\":false")!=std::string::npos;
        },"foreground playback inspector did not acquire or release its media subscription");
    }
}

void clickQuit(HWND owner, UINT callback) {
    post(owner, callback, MAKELPARAM(32, 32), MAKELPARAM(WM_CONTEXTMENU, 1));
    HWND menu = nullptr;
    DWORD_PTR value = 0;
    until([&] {
        for (HWND w = nullptr; (w = FindWindowExW(nullptr, w, L"#32768", nullptr));) {
            if (pidOf(w) != pidOf(owner)) continue;
            MENUBARINFO info{sizeof(info)};
            if (GetMenuBarInfo(w, OBJID_CLIENT, 0, &info) && info.hMenu) {
                value = reinterpret_cast<DWORD_PTR>(info.hMenu);
            } else {
                SendMessageTimeoutW(w, 0x1E1 /* MN_GETHMENU */, 0, 0, SMTO_ABORTIFHUNG, 250, &value);
            }
            if (value) { menu = w; return true; }
        }
        return false;
    }, "right-click did not open an inspectable native menu");
    HMENU hmenu = reinterpret_cast<HMENU>(value);
    wchar_t open[64]{}, quit[64]{};
    GetMenuStringW(hmenu, 1, open, 64, MF_BYCOMMAND);
    GetMenuStringW(hmenu, 2, quit, 64, MF_BYCOMMAND);
    // QML shells show these entries from the live feed (QmlHost traymenu): keep them plain text.
    check(!wcscmp(open, L"&Open Studio") || !wcscmp(open, L"Open Studio"), "menu lacks Open Studio");
    check(!wcscmp(quit, L"E&xit Desktop Studio") || !wcscmp(quit, L"Exit Desktop Studio"), "menu lacks Exit Desktop Studio");
    const UINT quitId = GetMenuItemID(hmenu, GetMenuItemCount(hmenu) - 1);
    check(quitId == 2, "Exit Desktop Studio is missing from the native popup");
    // Inactive desktops never receive hardware input. Dismiss the inspected popup,
    // then dispatch the selected native menu ID to the same handler as Explorer.
    post(owner, WM_CANCELMODE);
    until([&] { return !IsWindow(menu) || !IsWindowVisible(menu); }, "could not dismiss private desktop menu");
    post(owner, WM_COMMAND, MAKEWPARAM(quitId, 0));
}

void checkIsland(HWND control){
    auto configure=[&](bool enabled){
        std::wstring temp=profile+L".next";
        std::ofstream out{std::filesystem::path(temp)};
        out<<R"({"version":1,"name":"Island fixture","widgets":[],"dynamicIsland":{"volume":false,"brightness":false,"notifications":false,"enabled":)"
           <<(enabled?"true":"false")<<"}}";
        out.close();
        check(out.good() && MoveFileExW(temp.c_str(),profile.c_str(),MOVEFILE_REPLACE_EXISTING|MOVEFILE_WRITE_THROUGH),"could not save the fixture profile");
    };
    auto window=[](){return FindWindowW(nullptr,L"Desktop Studio Dynamic Island");};
    auto visible=[&](){return window() && IsWindowVisible(window());};
    check(!visible(),"an island opened in an old profile");
    configure(true);
    try{until(visible,"enabling the island did not open the Windows overlay");}
    catch(...){
        SendMessageW(control,WM_APP+4,0,0);
        std::ifstream state(std::filesystem::path(profile).parent_path()/L"performance.json");
        std::cerr<<"island fixture status: "<<state.rdbuf()<<"\n";throw;
    }
    LONG_PTR flags=GetWindowLongPtrW(window(),GWL_EXSTYLE);
    check((flags & WS_EX_NOACTIVATE) && (flags & WS_EX_TRANSPARENT) && (flags & WS_EX_TOOLWINDOW),"island intercepted input or took focus");
    MONITORINFO primary{sizeof(primary)}; RECT rect{};
    check(GetMonitorInfoW(MonitorFromPoint({0,0},MONITOR_DEFAULTTOPRIMARY),&primary) && GetWindowRect(window(),&rect) &&
        rect.top==primary.rcMonitor.top && std::abs((rect.left+rect.right)-(primary.rcMonitor.left+primary.rcMonitor.right))<=2,
        "island did not anchor to the primary screen top center");
    post(control,WM_WTSSESSION_CHANGE,WTS_SESSION_LOCK);
    until([&](){return !window();},"island survived lock");
    post(control,WM_WTSSESSION_CHANGE,WTS_SESSION_UNLOCK);
    until(visible,"island did not return after unlock");
    configure(false);
    until([&](){return !window();},"disabling the island did not stop it");
}

void run() {
    const UINT studioCallback = WM_APP + 71, runtimeCallback = WM_APP + 9;
    const UINT taskbarCreated = RegisterWindowMessageW(L"TaskbarCreated");
    HANDLE runtime = launch(L"Runtime.exe", profile);
    HWND control = nullptr;
    until([&] {
        control = FindWindowW(L"DesktopStudio.Runtime.Control.1", nullptr);
        return control && pidOf(control) == GetProcessId(runtime) && additions == 1;
    }, "standalone runtime failed to register its tray icon");
    // Model Explorer restarting on this desktop only.
    post(control, taskbarCreated);
    until([&] { return additions == 2; }, "runtime did not re-register after Explorer restart");

    post(control, runtimeCallback, 0, MAKELPARAM(NIN_SELECT, 1));
    HWND active = nullptr, window = nullptr;
    until([&] {
        active = endpoint(profile);
        window = active ? editorWindow(pidOf(active)) : nullptr;
        return window && IsWindowVisible(window) && additions >= 3 && removals >= 1;
    }, "runtime tray Open did not launch Studio and transfer the icon");
    checkInspectorDemand(control,active);
    for (bool maximized : {false, true}) {
        if (maximized) {
            post(window, WM_SYSCOMMAND, SC_MAXIMIZE);
            until([&] { return IsZoomed(window); }, "editor failed to maximize");
        }
        post(window, WM_SYSCOMMAND, SC_MINIMIZE);
        until([&] { return !IsWindowVisible(window); }, "minimized editor still visible on taskbar");
        if (maximized) {
            HANDLE duplicate = launch(L"Studio.exe", profile);
            until([&] { return exited(duplicate); }, "relaunch opened another editor");
            DWORD code = 1;
            check(GetExitCodeProcess(duplicate, &code) && code == 0, "relaunch failed");
        } else {
            post(active, studioCallback, 0, MAKELPARAM(NIN_SELECT, 1));
        }
        try {
            until([&] { return IsWindowVisible(window) && !IsIconic(window) &&
                                bool(IsZoomed(window)) == maximized && endpoint(profile) == active; },
                  "restore failed to preserve the existing editor and its window state");
        } catch (...) {
            std::cerr << "Expected maximized=" << maximized << ", visible=" << IsWindowVisible(window)
                      << ", iconic=" << IsIconic(window) << ", zoomed=" << IsZoomed(window)
                      << ", current=" << window << ", editor=" << editorWindow(pidOf(active))
                      << ", same endpoint=" << (endpoint(profile) == active) << "\n";
            throw;
        }
    }
    int before = additions;
    post(active, taskbarCreated);
    until([&] { return additions > before; }, "Studio did not re-register after Explorer restart");
    // A newly loaded tray hook knows no earlier icons: the runtime asks the icon's owner to add it again.
    const UINT reannounce = RegisterWindowMessageW(L"DesktopStudio.Tray.Reannounce.1");
    before = additions;
    int removed = removals;
    post(control, reannounce);
    until([&] { return additions > before && removals > removed; }, "Studio did not re-add its icon when the runtime asked");
    check(endpoint(profile) == active && !exited(runtime), "re-adding the editor's icon changed its owner");
    before = additions;
    post(window, WM_CLOSE);
    until([&] { return !endpoint(profile) && additions > before && !exited(runtime); },
          "closing only the editor did not return the tray to the runtime");

    std::wstring alternate = profile + L".other";
    check(CopyFileW(profile.c_str(), alternate.c_str(), TRUE), "could not prepare alternate profile");
    HANDLE other = launch(L"Studio.exe", alternate);
    until([&] { return endpoint(alternate) && IsWindowVisible(editorWindow(GetProcessId(other))); },
          "alternate editor did not start");
    clickQuit(endpoint(alternate), studioCallback);
    until([&] { return exited(other); }, "alternate editor tray Quit did not exit");
    check(!exited(runtime), "Quit stopped a runtime belonging to another profile");

    HANDLE editor = launch(L"Studio.exe", profile);
    until([&] { return endpoint(profile) && editorWindow(GetProcessId(editor)); }, "editor did not restart");
    HWND main = editorWindow(GetProcessId(editor));
    post(main, WM_SYSCOMMAND, SC_MINIMIZE);
    until([&] { return !IsWindowVisible(main); }, "editor would not minimize before Quit");
    clickQuit(endpoint(profile), studioCallback);
    until([&] { return exited(editor) && exited(runtime); }, "editor tray Quit did not stop the app");

    before = additions;
    runtime = launch(L"Runtime.exe", profile);
    until([&] {
        control = FindWindowW(L"DesktopStudio.Runtime.Control.1", nullptr);
        return control && pidOf(control) == GetProcessId(runtime) && additions > before;
    }, "runtime could not restart after Quit");
    before = additions;
    removed = removals;
    post(control, reannounce);
    until([&] { return additions > before && removals > removed; }, "standalone runtime did not re-add its icon for a new hook");
    checkIsland(control);
    clickQuit(control, runtimeCallback);
    until([&] { return exited(runtime); }, "standalone runtime tray Quit did not exit");
}
}

int wmain(int argc, wchar_t **argv) {
    if (argc != 3) return 2;
    bin = argv[1]; profile = argv[2];
    desktopName = L"DesktopStudio-Tray-Test-" + std::to_wstring(GetCurrentProcessId());
    auto original = GetThreadDesktop(GetCurrentThreadId());
    auto isolated = CreateDesktopW(desktopName.c_str(), nullptr, nullptr, 0, GENERIC_ALL, nullptr);
    int status = 0;
    try {
        check(isolated && SetThreadDesktop(isolated), "could not attach to a private desktop");
        check(!FindWindowW(L"Shell_TrayWnd", nullptr), "desktop already has a notification area");
        job = CreateJobObjectW(nullptr, nullptr);
        JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits{};
        limits.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
        check(job && SetInformationJobObject(job, JobObjectExtendedLimitInformation, &limits, sizeof(limits)),
              "could not isolate fixture processes");
        WNDCLASSW wc{};
        wc.lpszClassName = L"Shell_TrayWnd"; wc.lpfnWndProc = shellProc; wc.hInstance = GetModuleHandleW(nullptr);
        check(RegisterClassW(&wc) != 0, "could not register private notification area");
        shell = CreateWindowW(wc.lpszClassName, L"", WS_POPUP, 0, 0, 0, 0, nullptr, nullptr, wc.hInstance, nullptr);
        check(shell != nullptr, "could not create private notification area");
        NOTIFYICONDATAW probe{sizeof(probe)};
        probe.hWnd = shell; probe.uID = 99;
        check(Shell_NotifyIconW(NIM_ADD, &probe), "private notification area unavailable");
        Shell_NotifyIconW(NIM_DELETE, &probe);
        check(additions == 1 && removals == 1, "shell requests did not reach the private notification area");
        additions = removals = 0;
        run();
        std::cout << "PASS   private-desktop tray registration, Explorer restart, ownership handoff, "
                     "normal/maximized restore, single instance, profile isolation, dynamic island enable/lock/unlock/disable and Quit menus.\n";
    } catch (const std::exception &e) {
        std::cerr << "Tray lifecycle: " << e.what() << " (adds " << additions << ", deletes " << removals << ")\n";
        status = 1;
    }
    if (job) {
        TerminateJobObject(job, 1);
        JOBOBJECT_BASIC_ACCOUNTING_INFORMATION accounting{};
        const auto deadline = GetTickCount64() + 5000;
        while (QueryInformationJobObject(job, JobObjectBasicAccountingInformation, &accounting, sizeof(accounting), nullptr)
               && accounting.ActiveProcesses && GetTickCount64() < deadline) Sleep(25);
        CloseHandle(job);
    }
    for (auto child : children) { WaitForSingleObject(child, 2000); CloseHandle(child); }
    if (shell) DestroyWindow(shell);
    SetThreadDesktop(original);
    if (isolated) CloseDesktop(isolated);
    return status;
}
