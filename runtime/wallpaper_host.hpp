#pragma once

// A video wallpaper plays in a Panels.exe host parented behind the desktop icons. Like the
// Dynamic Island it is restarted when its settings change and stopped while the session is
// locked or the display is off, so a covered or unused wallpaper decodes nothing.
class WallpaperProcess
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
        if(++failures<=3)oneShot(TimerWallpaperRetry,1000u << (failures-1));
    }
    void launch(){
        if(process || desired.empty() || timers[TimerWallpaperRetry] || failures>3)return;
        auto eventName=L"Local\\DesktopStudio.Wallpaper.Stop."+std::to_wstring(GetCurrentProcessId())+L"."+std::to_wstring(++generation);
        stop=CreateEventW(nullptr,TRUE,FALSE,eventName.c_str());
        PROCESS_INFORMATION child{};
        if(!stop || !launchExe(join(binDir(),L"Panels.exe"),L"--wallpaper --profile "+quote(layoutFile)+
            L" --parent "+std::to_wstring(GetCurrentProcessId())+L" --stop-event "+quote(eventName),&child)){
            lastError=GetLastError();release();scheduleRetry();return;
        }
        process=child.hProcess;started=GetTickCount64();lastError=0;
    }
  public:
    DWORD lastError=0;
    HANDLE handle()const{return process;}
    static std::string signature(const Value &doc){
        const auto &paper=doc.get("wallpaper");
        if(paper.get("kind").str()!="video" || paper.get("path").str().empty())return {};
        return json::dump(paper);
    }
    static std::string displayTopologySignature(){
        std::string s;
        for(const auto &d:monitors){
            s+=utf8(d.name)+"@"+std::to_string(d.monitor.left)+","+std::to_string(d.monitor.top)+","+
               std::to_string(d.monitor.right)+","+std::to_string(d.monitor.bottom)+"/"+std::to_string(d.dpi)+";";
        }
        return s;
    }
    void sync(){
        const std::string sig=signature(current.doc);
        const std::string config=(!harness && !preview && !ending && !locked && !screenOff && !sig.empty())?sig+"|"+compositor.effectiveGpuTag()+"|"+displayTopologySignature():std::string();
        if(config!=desired){
            desired=config;failures=0;setTick(TimerWallpaperRetry,false,0);
            if(process && !stopping){stopping=true;SetEvent(stop);}
        }
        launch();
    }
    void exited(){
        DWORD code=0;
        GetExitCodeProcess(process,&code);
        if(GetTickCount64()-started>60000)failures=0;
        // Exit code 3 means the video could not be opened. Retrying would not change that.
        const bool unusable=!stopping && code==3,retry=!stopping && !unusable;
        lastError=stopping?0:code;
        release();
        if(unusable){failures=4;return;}
        if(!desired.empty() && retry)scheduleRetry();
        else launch();
    }
    void close(){
        desired.clear();
        if(stop)SetEvent(stop);
        release();
    }
};
WallpaperProcess wallpaperProcess;
