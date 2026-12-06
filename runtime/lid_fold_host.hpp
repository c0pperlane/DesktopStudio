#pragma once

// Lid fold (Appearance → Effects) runs in LidFold.exe: it watches the lid angle and folds the built-in screen
// shut in 3D as the lid closes. Like the video wallpaper it restarts when its settings change and stops while
// the session is locked or the display is off. Exit code 23 means this device has no lid angle sensor or can't
// draw the fold; retrying would not change that.
class LidFoldProcess
{
    HANDLE process=nullptr,stop=nullptr;
    unsigned generation=0,failures=0;
    ULONGLONG started=0;
    bool stopping=false;
    std::string desired;

    void release(){
        if(process)CloseHandle(process);
        if(stop)CloseHandle(stop);
        process=nullptr;stop=nullptr;stopping=false;
    }
    void scheduleRetry(){
        if(++failures<=3)oneShot(TimerLidFoldRetry,1000u << (failures-1));
    }
    void launch(){
        if(process || desired.empty() || timers[TimerLidFoldRetry] || failures>3)return;
        auto eventName=L"Local\\DesktopStudio.LidFold.Stop."+std::to_wstring(GetCurrentProcessId())+L"."+std::to_wstring(++generation);
        stop=CreateEventW(nullptr,TRUE,FALSE,eventName.c_str());
        PROCESS_INFORMATION child{};
        if(!stop || !launchExe(join(binDir(),L"LidFold.exe"),
            L"--parent "+std::to_wstring(GetCurrentProcessId())+L" --stop-event "+quote(eventName),&child)){
            lastError=GetLastError();release();scheduleRetry();return;
        }
        process=child.hProcess;started=GetTickCount64();lastError=0;
    }
  public:
    DWORD lastError=0;
    bool unsupported=false;
    HANDLE handle()const{return process;}
    // Off unless the profile turns it on: it draws over the whole built-in screen.
    static std::string signature(const Value &doc){
        return doc.get("lidFold").flag(false)?"on":std::string();
    }
    void sync(){
        const std::string config=(!harness && !preview && !ending && !locked && !screenOff && !unsupported)?signature(current.doc):std::string();
        if(config!=desired){
            desired=config;failures=0;setTick(TimerLidFoldRetry,false,0);
            if(process && !stopping){stopping=true;SetEvent(stop);}
        }
        launch();
    }
    void exited(){
        DWORD code=0;
        GetExitCodeProcess(process,&code);
        if(GetTickCount64()-started>60000)failures=0;
        const bool retry=!stopping && code!=23;
        // Until the runtime restarts (a new sensor or display may appear by then). LidFold.exe writes the
        // reason to lidfold.log and lidfold.json, where Studio shows it.
        if(!stopping && code==23)unsupported=true;
        lastError=stopping?0:code;
        release();
        if(unsupported){desired.clear();return;}
        if(!desired.empty() && retry)scheduleRetry();
        else launch();
    }
    void close(){
        desired.clear();
        if(stop)SetEvent(stop);
        release();
    }
};
LidFoldProcess lidFoldProcess;
