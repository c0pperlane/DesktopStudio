#pragma once

// health_marker.hpp (included after lifecycle.hpp): offers the kept previous version after a crash loop.
namespace health { inline void afterCrashLoop(const std::wstring &folder,const std::wstring &image,const std::wstring &log); }

// A hidden taskbar still holds its app bar reservation, and a QML shell's own app bars
// (QmlHost, ABM_QUERYPOS/SETPOS) negotiate around it, so SPI_SETWORKAREA alone cannot win. While a
// QML shell replaces the taskbar, Explorer's taskbar is switched to auto-hide (a global setting for
// every taskbar: auto-hide bars reserve nothing). The original state goes to a record file first,
// so the lease, the recovery helper, Runtime.exe --stop and the next start can each put it back.
struct TaskbarAutoHide
{
    // Explorer's ABM_GETSTATE / ABM_SETSTATE, replaceable in the self-test.
    struct Shell
    {
        std::function<bool(UINT &)> get;
        std::function<bool(UINT)> set;
    };
    std::wstring record;
    Shell shell;
    static std::wstring defaultRecord() { return join(localDir(),L"taskbar-autohide.txt"); }
    static Shell real()
    {
        auto bar=[](APPBARDATA &abd){abd.cbSize=sizeof(abd);abd.hWnd=FindWindowW(L"Shell_TrayWnd",nullptr);return abd.hWnd!=nullptr;};
        return {[bar](UINT &state){APPBARDATA abd{};if(!bar(abd))return false;state=UINT(SHAppBarMessage(ABM_GETSTATE,&abd));return true;},
                [bar](UINT state){APPBARDATA abd{};if(!bar(abd))return false;abd.lParam=LPARAM(state);SHAppBarMessage(ABM_SETSTATE,&abd);return true;}};
    }
    static TaskbarAutoHide system() { return {defaultRecord(),real()}; }
    bool recorded(UINT &original) const
    {
        std::string text;
        if(!readBytes(record,text,256))return false;
        // Only a state without auto-hide is ever recorded; an unreadable value restores that.
        char *end=nullptr;
        const unsigned long value=strtoul(text.c_str(),&end,10);
        original=end!=text.c_str() && !(value&ABS_AUTOHIDE)?UINT(value):UINT(ABS_ALWAYSONTOP);
        return true;
    }
    // Switch auto-hide on, recording the original first. Also re-applies it (Explorer restart,
    // a change from Settings). True when Explorer's state was changed.
    bool hold()
    {
        UINT original=0,now=0;
        if(!recorded(original)){
            if(!shell.get || !shell.get(now) || (now&ABS_AUTOHIDE))return false; // already auto-hide: nothing to undo
            CreateDirectoryW(dirname(record).c_str(),nullptr);
            if(!writeAtomic(record,std::to_string(now)+"\n"))return false;     // no record, no change
        }else if(!shell.get || !shell.get(now))return false;
        if(now&ABS_AUTOHIDE)return false;
        return shell.set && shell.set(now|ABS_AUTOHIDE);
    }
    // Put the recorded state back and forget the record. The record stays while Explorer is away.
    bool release()
    {
        UINT original=0,now=0;
        if(!recorded(original))return false;
        if(!shell.get || !shell.get(now))return false;
        bool changed=false;
        if(now!=original){
            if(!shell.set || !shell.set(original))return false;
            changed=true;
        }
        DeleteFileW(record.c_str());
        return changed;
    }
    // From a helper process: only when no runtime runs this desktop (a newer one may hold it now).
    static bool releaseIfStopped()
    {
        if(HANDLE running=OpenMutexW(SYNCHRONIZE,FALSE,runtimeMutexName().c_str())){CloseHandle(running);return false;}
        return system().release();
    }
};

// Mark the actual Explorer windows. Destroying a window also destroys its marker,
// so an Explorer restart cannot transfer ownership to an unrelated reused HWND.
class NativeTaskbarLease
{
    using Stamp=ULONG_PTR;
    HANDLE stopEvent=nullptr, guardian=nullptr;
    Stamp owner=0;
    bool initial=true, keptForScreenReader=false, autoHideHeld=false;
    std::set<HMONITOR> leasedDisplays;
    // Explorer's auto-hide while a QML shell replaces the taskbar (TaskbarAutoHide).
    bool releaseAutoHide()
    {
        autoHideHeld=false;
        return locked([&]{return autoHide.release();});
    }

    static Stamp processStamp(HANDLE process)
    {
        FILETIME born{},exit{},kernel{},user{};
        if(!GetProcessTimes(process,&born,&exit,&kernel,&user))return 0;
        return (Stamp(born.dwHighDateTime)<<32 | born.dwLowDateTime) & ~Stamp(1);
    }
    static std::wstring stopName(DWORD pid,Stamp stamp)
    {
        return L"Local\\DesktopStudio.NativeTaskbar.Stop."+std::to_wstring(pid)+L"."+std::to_wstring(stamp);
    }
    template<class Action> static bool locked(Action action)
    {
        const auto name=runtimeMutexName()+L".NativeTaskbar";
        HANDLE gate=CreateMutexW(nullptr,FALSE,name.c_str());
        if(!gate)return false;
        auto wait=WaitForSingleObject(gate,3000);
        bool changed=false;
        if(wait==WAIT_OBJECT_0 || wait==WAIT_ABANDONED){
            changed=action();
            ReleaseMutex(gate);
        }
        CloseHandle(gate);
        return changed;
    }
    template<class Visit> static bool visit(Visit f)
    {
        DWORD shellPid=0;
        if(HWND progman=FindWindowW(L"Progman",nullptr))
            GetWindowThreadProcessId(progman,&shellPid);
        if(!shellPid)
            if(HWND trayWin=FindWindowW(L"Shell_TrayWnd",nullptr))
                GetWindowThreadProcessId(trayWin,&shellPid);
        bool changed=false;
        for(auto cls:{L"Shell_TrayWnd",L"Shell_SecondaryTrayWnd"}){
            HWND w=nullptr;
            while((w=FindWindowExW(nullptr,w,cls,nullptr))){
                DWORD pid=0;
                GetWindowThreadProcessId(w,&pid);
                const auto mark=reinterpret_cast<Stamp>(GetPropW(w,NativeTaskbarOwnerProp));
                changed|=f(w,mark,shellPid && pid==shellPid,wcscmp(cls,L"Shell_TrayWnd")==0);
            }
        }
        return changed;
    }
    static bool restore(HWND w,Stamp mark)
    {
        if(!RemovePropW(w,NativeTaskbarOwnerProp))return false;
        const bool visible=(mark&1)!=0;
        // Also order this after a hide that might still be queued on Explorer's thread.
        ShowWindowAsync(w,visible?SW_SHOWNA:SW_HIDE);
        return true;
    }
    static bool releaseWindows(Stamp stamp)
    {
        return locked([&]{
            return visit([&](HWND w,Stamp mark,bool,bool){
                return mark && (!stamp || (mark&~Stamp(1))==stamp) && restore(w,mark);
            });
        });
    }
    bool arm()
    {
        if(guardian){
            if(WaitForSingleObject(guardian,0)==WAIT_TIMEOUT)return true;
            CloseHandle(guardian);guardian=nullptr;
            CloseHandle(stopEvent);stopEvent=nullptr;
        }
        auto pid=GetCurrentProcessId();
        owner=processStamp(GetCurrentProcess());
        if(!owner)return false;
        stopEvent=CreateEventW(nullptr,TRUE,FALSE,stopName(pid,owner).c_str());
        PROCESS_INFORMATION child{};
        // The profile rides along so a crash relaunch comes back with the same layout.
        std::wstring args=L"--restore-native-taskbar "+std::to_wstring(pid)+L" "+std::to_wstring(owner);
        if(!profile.empty())args+=L" "+quote(profile);
        // The helper inherits this process and the stop event, so both stay open for it even when this
        // runtime crashes before the helper has started: it still finds them by PID and name.
        HANDLE self=nullptr;
        DuplicateHandle(GetCurrentProcess(),GetCurrentProcess(),GetCurrentProcess(),&self,
                        SYNCHRONIZE|PROCESS_QUERY_LIMITED_INFORMATION,FALSE,0);
        const bool launched=stopEvent && launchExeKeeping(join(binDir(),L"Runtime.exe"),args,{stopEvent,self},&child);
        if(self)CloseHandle(self);
        if(launched){
            guardian=child.hProcess;
            return true;
        }
        if(stopEvent)CloseHandle(stopEvent);
        stopEvent=nullptr;
        return false;
    }
public:
    // The running profile; passed to the recovery helper so it can relaunch with it.
    std::wstring profile;
    // The self-test swaps in a fake shell and a temporary record.
    TaskbarAutoHide autoHide=TaskbarAutoHide::system();
    bool close()
    {
        bool changed=owner && releaseWindows(owner);
        if(autoHideHeld)changed|=releaseAutoHide();
        if(stopEvent){
            SetEvent(stopEvent);
            WaitForSingleObject(guardian,3000);
            CloseHandle(guardian);CloseHandle(stopEvent);
            guardian=nullptr;stopEvent=nullptr;
        }
        owner=0;
        leasedDisplays.clear();
        return changed;
    }
    static bool relevant(HWND w)
    {
        const auto cls=classname(w);
        return cls==L"Shell_TrayWnd" || cls==L"Shell_SecondaryTrayWnd" || cls==L"Progman";
    }
    static bool hasUnknownMonitor(const std::vector<Display> &screens)
    {
        for(auto cls:{L"Shell_TrayWnd",L"Shell_SecondaryTrayWnd"}){
            HWND w=nullptr;
            while((w=FindWindowExW(nullptr,w,cls,nullptr))){
                HMONITOR m=MonitorFromWindow(w,MONITOR_DEFAULTTONULL);
                if(m && std::none_of(screens.begin(),screens.end(),[&](const Display &d){return d.handle==m;}))
                    return true;
            }
        }
        return false;
    }
    static bool screenReaderRunning()
    {
        BOOL on=FALSE;
        return SystemParametersInfoW(SPI_GETSCREENREADER,0,&on,0) && on;
    }
    // The displays whose Windows taskbar Desktop Studio hides. None while a screen reader runs:
    // assistive technology users keep Explorer's taskbar, the path their tools know.
    static std::set<HMONITOR> hiddenDisplays(const Profile &p,const std::vector<Display> &screens,bool screenReader)
    {
        std::set<HMONITOR> docks;
        if(screenReader || !p.hideWindowsTaskbar)return docks;
        // A QML shell runs in place of the layout (qml_exclusive.hpp, qmlexclusive::Key): it brings its
        // own bar, so Windows' taskbar goes on every display although the layout has no dock.
        if(p.doc.get("_qmlShellExclusive").flag(false)){
            for(const auto &display:screens)docks.insert(display.handle);
            return docks;
        }
        for(size_t i=0;i<screens.size();++i){
            const auto &display=screens[i];
            if(std::any_of(p.widgets.begin(),p.widgets.end(),[&](const Widget &w){
                return w.surface=="dock" && onDisplay(w,int(i),display);
            }))docks.insert(display.handle);
        }
        // Once a Desktop Studio dock replaces the taskbar, Windows' taskbars on every other
        // display go too: the custom bars are the shell now, not one more bar beside Explorer's.
        if(!docks.empty())
            for(const auto &display:screens)docks.insert(display.handle);
        return docks;
    }
    bool sync(const Profile &p,const std::vector<Display> &screens)
    {
        HMONITOR primary=nullptr;
        for(const auto &display:screens)if(display.primary)primary=display.handle;
        const bool reader=screenReaderRunning();
        if(reader!=keptForScreenReader && p.hideWindowsTaskbar && !profile.empty())
            appendLogLine(join(stateFolder(profile),L"runtime.log"),reader?
                L"taskbar: a screen reader is running; Windows' taskbar stays visible":
                L"taskbar: the screen reader stopped; the profile's taskbar setting applies again");
        keptForScreenReader=reader;
        std::set<HMONITOR> docks=hiddenDisplays(p,screens,reader);
        const bool first=initial;
        initial=false;
        if(docks.empty() || !arm()){
            bool changed=close();
            // At start a record left by a runtime that could not clean up is put back too.
            if(first)changed|=releaseAutoHide();
            return first?(releaseWindows(0) || changed):changed;
        }
        bool changed=locked([&]{
            return visit([&](HWND w,Stamp mark,bool shell,bool isPrimary){
                auto monitor=isPrimary?primary:MonitorFromWindow(w,MONITOR_DEFAULTTONEAREST);
                const bool wanted=shell && docks.count(monitor);
                if(!wanted)return mark && ((mark&~Stamp(1))==owner || first) && restore(w,mark);
                const bool visible=IsWindowVisible(w)!=FALSE;
                // Explorer creates a replacement tray hidden before sending its first
                // SHOW. Wait for that intent; capture pre-hidden bars on initial claim.
                if(!mark && !visible && leasedDisplays.count(monitor))return false;
                bool changed=(mark&~Stamp(1))!=owner;
                if(changed){
                    // Carry the original visibility across a rapid crash/restart handoff.
                    Stamp original=mark ? (mark&1) : Stamp(visible);
                    if(!SetPropW(w,NativeTaskbarOwnerProp,reinterpret_cast<HANDLE>(owner|original)))return false;
                }
                if(visible){
                    ShowWindowAsync(w,SW_HIDE);
                    changed=true;
                }
                return changed;
            });
        });
        // A QML shell's app bars must get the real screen edges: an auto-hide taskbar reserves
        // nothing. Re-applied on every sync, so an Explorer restart (TaskbarCreated -> Remap) or a
        // change made in Settings is corrected. Desktop Studio's own docks keep the work-area path.
        if(p.doc.get("_qmlShellExclusive").flag(false)){
            autoHideHeld=true;
            if(locked([&]{return autoHide.hold();})){
                changed=true;
                if(!profile.empty())appendLogLine(join(stateFolder(profile),L"runtime.log"),
                    L"taskbar: auto-hide switched on while a QML shell replaces the taskbar (restored when it stops)");
                announceWorkArea(false);
            }
        }else if(autoHideHeld || first)changed|=releaseAutoHide();
        leasedDisplays=std::move(docks);
        return changed;
    }
    // The folder that holds the runtime's logs and restart history: beside the active profile.
    static std::wstring stateFolder(const std::wstring &profileFile)
    {
        return profileFile.empty()?localDir():dirname(profileFile);
    }
    // How the recovery helper relaunches a crashed runtime: with the profile it was running.
    static std::wstring relaunchArguments(const std::wstring &profileFile)
    {
        return profileFile.empty()?std::wstring():L"--profile "+quote(profileFile);
    }
    static int watch(DWORD pid,Stamp stamp,const std::wstring &profileFile=L"")
    {
        if(!pid || !stamp || (stamp&1))return 2;
        const auto log=join(stateFolder(profileFile),L"runtime.log");
        HANDLE parent=OpenProcess(SYNCHRONIZE|PROCESS_QUERY_LIMITED_INFORMATION,FALSE,pid);
        HANDLE stop=OpenEventW(SYNCHRONIZE,FALSE,stopName(pid,stamp).c_str());
        bool crashed=false,died=false;
        std::wstring image;
        if(parent && processStamp(parent)==stamp && stop){
            // Read the runtime's path now: once the process has exited, QueryFullProcessImageNameW fails
            // (ERROR_GEN_FAILURE). arm() starts this helper from the runtime's own folder, so its own path
            // is the fallback.
            std::wstring path(32768,L'\0');DWORD size=DWORD(path.size());
            if(QueryFullProcessImageNameW(parent,0,path.data(),&size))image.assign(path.data(),size);
            else if((size=GetModuleFileNameW(nullptr,path.data(),DWORD(path.size())))>0 && size<path.size())image.assign(path.data(),size);
            HANDLE events[]={parent,stop};
            // A helper that starts late can find both signalled; a set stop event means a clean exit.
            if(WaitForMultipleObjects(2,events,FALSE,INFINITE)==WAIT_OBJECT_0 && WaitForSingleObject(stop,0)!=WAIT_OBJECT_0){
                // The renderer ended without a clean stop: a crash leaves an NTSTATUS error code.
                died=true;
                DWORD code=0;
                const bool known=GetExitCodeProcess(parent,&code)!=FALSE;
                crashed=known && code>=0xC0000000u;
                wchar_t text[160];
                swprintf(text,160,L"recovery: runtime %lu ended without a clean stop, exit code 0x%08lX (%ls)",pid,
                         known?code:0ul,!known?L"unknown":crashed?L"crash":code==1?L"ended from outside, e.g. Task Manager":
                         code==0xDEAD?L"ended by Runtime.exe --stop after it stopped responding":L"exited");
                appendLogLine(log,text);
            }
        }
        if(stop)CloseHandle(stop);
        if(parent)CloseHandle(parent);
        bool released=releaseWindows(stamp);
        // Explorer's auto-hide, unless a newer runtime already runs (it keeps the record).
        if(locked([]{return TaskbarAutoHide::releaseIfStopped();})){
            released=true;
            appendLogLine(log,L"recovery: Windows taskbar auto-hide restored");
        }
        if(died){
            // Let Explorer apply the queued show, then make it recompute the work areas: a reclaimed
            // work area would otherwise stay under the returning taskbar.
            if(released)Sleep(250);
            announceWorkArea(true);
        }
        // Bring the bars back after a crash, at most three times in ten minutes so a crash loop ends.
        if(crashed && image.empty())appendLogLine(log,L"recovery: could not relaunch; the runtime's path is unknown");
        if(crashed && !image.empty()){
            if(allowRestart(join(stateFolder(profileFile),L"restarts.txt"))){
                const bool started=launchExe(image,relaunchArguments(profileFile));
                appendLogLine(log,std::wstring(L"recovery: ")+(started?L"relaunched ":L"could not relaunch ")+image+
                              (profileFile.empty()?L"":L" with "+profileFile));
            }else{
                appendLogLine(log,L"recovery: not relaunched; three crashes within ten minutes");
                // A freshly updated build that never stayed up: offer the kept previous version.
                health::afterCrashLoop(stateFolder(profileFile),image,log);
            }
        }
        return 0;
    }
    static bool allowRestart(const std::wstring &file)
    {
        if(file.empty())return false;
        std::string text;
        readBytes(file,text,4096);
        const unsigned long long wall=static_cast<unsigned long long>(time(nullptr));
        std::vector<unsigned long long> recent;
        size_t at=0;
        while(at<text.size()){
            size_t end=text.find('\n',at);if(end==std::string::npos)end=text.size();
            unsigned long long t=strtoull(text.substr(at,end-at).c_str(),nullptr,10);
            if(t && wall-t<600)recent.push_back(t);
            at=end+1;
        }
        if(recent.size()>=3)return false;
        recent.push_back(wall);
        std::string out;for(auto t:recent)out+=std::to_string(t)+"\n";
        writeAtomic(file,out);
        return true;
    }
    static void restoreIfStopped()
    {
        // A whole-process-tree termination can also take out the recovery helper.
        // An explicit Safe Start or a new renderer can recover any remaining marks.
        HANDLE single=CreateMutexW(nullptr,FALSE,runtimeMutexName().c_str());
        if(!single)return;
        if(GetLastError()!=ERROR_ALREADY_EXISTS){
            // As after a crash: let the shows apply, then hand any reclaimed work area back. The
            // broadcast also repairs a work area left behind when the helper itself was killed.
            bool released=releaseWindows(0);
            // This call holds the runtime mutex itself, so no runtime holds the auto-hide record.
            released|=locked([]{return TaskbarAutoHide::system().release();});
            if(released)Sleep(250);
            announceWorkArea(true);
        }
        CloseHandle(single);
    }
    // Whether any Explorer taskbar on this desktop still carries a Desktop Studio hide mark.
    static bool anyMarked()
    {
        return visit([](HWND,Stamp mark,bool,bool){return mark!=0;});
    }
};

// Explorer auto-hide record/restore around a QML shell (TaskbarAutoHide), against a fake
// ABM_GETSTATE/ABM_SETSTATE and a temporary record: Explorer's real state is never touched.
// Codes 540-549.
inline int nativeTaskbarAutoHideSelfTest()
{
    wchar_t temp[MAX_PATH]{};
    GetTempPathW(MAX_PATH,temp);
    const auto record=join(temp,L"ds-autohide-selftest-"+std::to_wstring(GetCurrentProcessId())+L".txt");
    DeleteFileW(record.c_str());
    UINT state=ABS_ALWAYSONTOP;
    bool explorer=true;
    int sets=0;
    TaskbarAutoHide::Shell fake{[&](UINT &s){if(!explorer)return false;s=state;return true;},
                                [&](UINT s){if(!explorer)return false;state=s;++sets;return true;}};
    TaskbarAutoHide a{record,fake};
    auto exists=[&]{return GetFileAttributesW(record.c_str())!=INVALID_FILE_ATTRIBUTES;};
    int failed=0;
    // Hold records the original first, then switches auto-hide on; a second hold changes nothing.
    if(!a.hold() || state!=(ABS_ALWAYSONTOP|ABS_AUTOHIDE) || !exists() || sets!=1 || a.hold() || sets!=1)failed=540;
    // An Explorer restart (or Settings) turned it off: hold re-applies, keeping the first record.
    else if(state=ABS_ALWAYSONTOP,!a.hold() || state!=(ABS_ALWAYSONTOP|ABS_AUTOHIDE) || sets!=2)failed=541;
    // Release restores the original exactly and forgets the record; a second release is a no-op.
    else if(!a.release() || state!=ABS_ALWAYSONTOP || exists() || a.release() || sets!=3)failed=542;
    // Already auto-hide before: nothing recorded, nothing changed, nothing undone later.
    else if(state=ABS_ALWAYSONTOP|ABS_AUTOHIDE,sets=0,a.hold() || exists() || a.release() || sets || state!=(ABS_ALWAYSONTOP|ABS_AUTOHIDE))failed=543;
    // Explorer gone at release: the record stays for the next attempt.
    else if(state=0,sets=0,!a.hold() || state!=ABS_AUTOHIDE || (explorer=false,a.release()) || !exists() ||
            (explorer=true,!a.release()) || state!=0 || exists())failed=544;
    // A stale record from a crashed runtime (next start, guardian, --stop) is put back.
    else if(writeAtomic(record,"2\n",false),state=ABS_ALWAYSONTOP|ABS_AUTOHIDE,!a.release() || state!=ABS_ALWAYSONTOP || exists())failed=545;
    // The user switched auto-hide off meanwhile: release does not call Explorer, drops the record.
    else if(sets=0,!a.hold() || (state=ABS_ALWAYSONTOP,a.release()) || sets!=1 || exists())failed=546;
    // An unreadable record restores "not auto-hide"; a record that cannot be written means no change.
    else if(writeAtomic(record,"garbage",false),state=ABS_ALWAYSONTOP|ABS_AUTOHIDE,!a.release() || state!=ABS_ALWAYSONTOP)failed=547;
    else{
        // Its folder's parent does not exist, so the record cannot be written.
        TaskbarAutoHide nowhere{join(join(record+L".missing",L"folder"),L"record.txt"),fake};
        sets=0;
        if(nowhere.hold() || sets || state!=ABS_ALWAYSONTOP)failed=548;
    }
    // A lease that never held auto-hide (a harness or self-test runtime) leaves a record alone.
    if(!failed){
        state=ABS_ALWAYSONTOP;
        a.hold();
        NativeTaskbarLease lease;
        lease.autoHide=a;
        lease.close();
        if(state!=(ABS_ALWAYSONTOP|ABS_AUTOHIDE) || !exists())failed=549;
        a.release();
    }
    DeleteFileW(record.c_str());
    return failed;
}
