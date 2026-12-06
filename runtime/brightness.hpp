#pragma once
struct BrightnessListener {
    static constexpr UINT Ready=WM_APP+45, Changed=Ready+1, Step=Ready+2;
    PROCESS_INFORMATION child{};HANDLE stop{};HWND receiver{};
    int value=-1,pending=0,wheelRemainder=0;unsigned generation=0;
    void close(){
        if(stop){SetEvent(stop);CloseHandle(stop);stop=nullptr;}
        if(child.hProcess){CloseHandle(child.hProcess);child={};}
        receiver=nullptr;pending=0;wheelRemainder=0;
    }
    void enable(bool want,HWND owner){
        if(child.hProcess && WaitForSingleObject(child.hProcess,0)==WAIT_OBJECT_0)close();
        if(!want){close();return;}
        if(child.hProcess)return;
        auto name=L"Local\\DesktopStudio.Brightness."+std::to_wstring(GetCurrentProcessId())+L"."+std::to_wstring(++generation);
        stop=CreateEventW(nullptr,TRUE,FALSE,name.c_str());
        if(!stop)return;
        if(!launchExe(join(binDir(),L"Panels.exe"),L"--brightness-worker --window "+std::to_wstring(reinterpret_cast<INT_PTR>(owner))+
            L" --parent "+std::to_wstring(GetCurrentProcessId())+L" --stop-event "+quote(name),&child))close();
    }
    void adjust(int delta){
        wheelRemainder+=delta;pending=std::clamp(pending+5*(wheelRemainder/WHEEL_DELTA),-100,100);wheelRemainder%=WHEEL_DELTA;
        if(receiver && pending && PostMessageW(receiver,Step,pending,0))pending=0;
    }
    bool ready(WPARAM pid,LPARAM handle){
        DWORD actual=0;HWND candidate=reinterpret_cast<HWND>(handle);GetWindowThreadProcessId(candidate,&actual);
        if(!child.hProcess || pid!=child.dwProcessId || actual!=pid)return false;
        receiver=candidate;adjust(0);return true;
    }
} brightness;
