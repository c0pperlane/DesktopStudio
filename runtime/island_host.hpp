#pragma once

// The message loop waits on the child handle along with its other providers.
// An island that is disabled, locked or sleeping owns no Windows subscriptions.
class IslandProcess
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
        if(++failures<=3)oneShot(TimerIslandRetry,500u << (failures-1));
    }
    void launch(){
        if(process || desired.empty() || timers[TimerIslandRetry] || failures>3)return;
        auto eventName=L"Local\\DesktopStudio.Island.Stop."+std::to_wstring(GetCurrentProcessId())+L"."+std::to_wstring(++generation);
        stop=CreateEventW(nullptr,TRUE,FALSE,eventName.c_str());
        PROCESS_INFORMATION child{};
        if(!stop || !launchExe(join(binDir(),L"Panels.exe"),L"--island --profile "+quote(layoutFile)+
            L" --parent "+std::to_wstring(GetCurrentProcessId())+L" --stop-event "+quote(eventName)+islandAnchorArgs(),&child)){
            lastError=GetLastError();release();scheduleRetry();return;
        }
        process=child.hProcess;started=GetTickCount64();lastError=0;
    }
  public:
    DWORD lastError=0;
    HANDLE handle()const{return process;}
    void sync(){
        const std::string config=(!harness && !ending && !locked && !screenOff && !current.islandSignature.empty())?current.islandSignature+utf8(islandAnchorArgs())+"|"+compositor.effectiveGpuTag():std::string();
        if(config!=desired){
            desired=config;failures=0;setTick(TimerIslandRetry,false,0);
            if(process && !stopping){stopping=true;SetEvent(stop);}
        }
        launch();
    }
    void exited(){
        DWORD code=0;
        GetExitCodeProcess(process,&code);
        if(GetTickCount64()-started>60000)failures=0;
        bool retry=!stopping && code!=23;
        lastError=retry?code:0;
        release();
        if(!desired.empty() && retry)scheduleRetry();
        else launch();
    }
    void close(){
        desired.clear();
        if(stop)SetEvent(stop);
        release();
    }
};
IslandProcess islandProcess;
