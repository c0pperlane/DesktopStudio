#include <windows.h>
#include <uiautomation.h>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <string>
#include <vector>
#include "../runtime/json.hpp"

namespace {
const wchar_t *primaryClass=L"Shell_TrayWnd", *secondaryClass=L"Shell_SecondaryTrayWnd";
const wchar_t *controlClass=L"DesktopStudio.Runtime.Control.1";
const wchar_t *fixtureShell=L"Desktop Studio taskbar fixture";
constexpr UINT RevealPrimary=WM_APP+101;
constexpr UINT ShellReady=WM_APP+102;
HWND primary;
HANDLE job;
std::wstring desktop,folder,profile;
std::vector<HANDLE> children;

void require(bool ok,const char* message) { if(!ok)throw std::runtime_error(message); }

DWORD owner(HWND w) { DWORD pid=0;GetWindowThreadProcessId(w,&pid);return pid; }

template<class Predicate> void untilFor(Predicate ready,ULONGLONG ms,const char *message) {
    ULONGLONG deadline=GetTickCount64()+ms;
    do { if(ready())return; Sleep(20); }while(GetTickCount64()<deadline);
    throw std::runtime_error(message);
}
template<class Predicate> void until(Predicate ready,const char *message) { untilFor(ready,9000,message); }
std::string readText(const std::wstring &file) {
    std::ifstream in{std::filesystem::path(file),std::ios::binary};
    return std::string((std::istreambuf_iterator<char>(in)),{});
}

HWND endpoint(const wchar_t *cls,DWORD pid) {
    for(HWND w=nullptr;(w=FindWindowExW(nullptr,w,cls,nullptr));)if(owner(w)==pid)return w;
    return nullptr;
}

LRESULT CALLBACK shellProc(HWND w,UINT msg,WPARAM wp,LPARAM lp) {
    if(msg==WM_COPYDATA)return TRUE;
    if(msg==ShellReady)return primary && IsWindow(primary);
    if(msg==RevealPrimary){ShowWindow(primary,SW_SHOWNOACTIVATE);return 1;}
    if(msg==WM_CLOSE && GetWindowLongPtrW(w,GWLP_USERDATA)){PostQuitMessage(0);return 0;}
    return DefWindowProcW(w,msg,wp,lp);
}

int fakeExplorer(bool delayedShow) {
    for(auto cls:{L"Progman",primaryClass,secondaryClass}){
        WNDCLASSW wc{};wc.hInstance=GetModuleHandleW(nullptr);wc.lpszClassName=cls;wc.lpfnWndProc=shellProc;
        require(RegisterClassW(&wc)!=0,"cannot register private Explorer classes");
    }
    HWND progman=CreateWindowExW(WS_EX_TOOLWINDOW,L"Progman",fixtureShell,WS_POPUP,0,0,1,1,nullptr,nullptr,GetModuleHandleW(nullptr),nullptr);
    require(progman!=nullptr,"cannot create the private shell");
    SetWindowLongPtrW(progman,GWLP_USERDATA,1);
    MONITORINFO mi{sizeof(mi)};
    require(GetMonitorInfoW(MonitorFromPoint({0,0},MONITOR_DEFAULTTOPRIMARY),&mi),"missing primary monitor");
    int x=mi.rcMonitor.left,y=mi.rcMonitor.bottom-40,width=mi.rcMonitor.right-x;
    primary=CreateWindowExW(WS_EX_TOOLWINDOW|WS_EX_NOACTIVATE,primaryClass,L"Native taskbar fixture",WS_POPUP|(delayedShow?0:WS_VISIBLE),x,y,width,40,nullptr,nullptr,GetModuleHandleW(nullptr),nullptr);
    HWND secondary=CreateWindowExW(WS_EX_TOOLWINDOW|WS_EX_NOACTIVATE,secondaryClass,L"Already hidden taskbar fixture",WS_POPUP,x,y,width,40,nullptr,nullptr,GetModuleHandleW(nullptr),nullptr);
    require(primary && secondary,"cannot create private taskbars");
    MSG m{};while(GetMessageW(&m,nullptr,0,0)>0){TranslateMessage(&m);DispatchMessageW(&m);}return 0;
}

// Answers Studio's first-run question the way a person does: invokes "Use the dock instead of the
// taskbar" through UI Automation. Runs as its own process started on the private desktop, so UI
// Automation sees that desktop's windows; no input is sent.
int chooseDock(DWORD studio) {
    static const CLSID automationClass={0xff48dba4,0x60ef,0x4201,{0xaa,0x87,0x54,0x10,0x3e,0xef,0x59,0x4e}};
    if(FAILED(CoInitializeEx(nullptr,COINIT_MULTITHREADED)))return 3;
    IUIAutomation *automation=nullptr;
    if(FAILED(CoCreateInstance(automationClass,nullptr,CLSCTX_INPROC_SERVER,__uuidof(IUIAutomation),reinterpret_cast<void**>(&automation))))return 3;
    VARIANT swId;VariantInit(&swId);swId.vt=VT_BSTR;swId.bstrVal=SysAllocString(L"SwitcherWidgetsBtn");
    IUIAutomationCondition *switcherBtn=nullptr;automation->CreatePropertyCondition(UIA_AutomationIdPropertyId,swId,&switcherBtn);
    VARIANT id;VariantInit(&id);id.vt=VT_BSTR;id.bstrVal=SysAllocString(L"WelcomeDockBtn");
    IUIAutomationCondition *button=nullptr;automation->CreatePropertyCondition(UIA_AutomationIdPropertyId,id,&button);
    int result=4;bool pickedMode=false;
    for(ULONGLONG deadline=GetTickCount64()+20000;result && button && GetTickCount64()<deadline;Sleep(200)){
        std::vector<HWND> windows;
        EnumWindows([](HWND w,LPARAM list)->BOOL{reinterpret_cast<std::vector<HWND>*>(list)->push_back(w);return TRUE;},reinterpret_cast<LPARAM>(&windows));
        for(HWND w:windows){
            if(owner(w)!=studio || !IsWindowVisible(w))continue;
            IUIAutomationElement *root=nullptr,*found=nullptr,*sw=nullptr;
            if(SUCCEEDED(automation->ElementFromHandle(w,&root)) && root){
                if(!pickedMode && switcherBtn && SUCCEEDED(root->FindFirst(TreeScope_Descendants,switcherBtn,&sw)) && sw){
                    IUIAutomationInvokePattern *invoke=nullptr;
                    if(SUCCEEDED(sw->GetCurrentPatternAs(UIA_InvokePatternId,__uuidof(IUIAutomationInvokePattern),reinterpret_cast<void**>(&invoke))) && invoke){
                        if(SUCCEEDED(invoke->Invoke()))pickedMode=true;
                        invoke->Release();
                    }
                    sw->Release();
                    root->Release();
                    if(pickedMode)break;
                    continue;
                }
                if(SUCCEEDED(root->FindFirst(TreeScope_Descendants,button,&found)) && found){
                    IUIAutomationInvokePattern *invoke=nullptr;
                    if(SUCCEEDED(found->GetCurrentPatternAs(UIA_InvokePatternId,__uuidof(IUIAutomationInvokePattern),reinterpret_cast<void**>(&invoke))) && invoke){
                        if(SUCCEEDED(invoke->Invoke()))result=0;
                        invoke->Release();
                    }
                    found->Release();
                }
                root->Release();
            }
            if(!result)break;
        }
    }
    if(switcherBtn)switcherBtn->Release();
    if(button)button->Release();
    VariantClear(&swId);VariantClear(&id);automation->Release();CoUninitialize();
    return result;
}

HANDLE spawn(const std::wstring& path,const std::wstring& args) {
    auto command=L"\""+path+L"\" "+args;
    STARTUPINFOW info{sizeof(info)};info.lpDesktop=desktop.data();
    PROCESS_INFORMATION child{};
    require(CreateProcessW(path.c_str(),command.data(),nullptr,nullptr,FALSE,CREATE_SUSPENDED,nullptr,folder.c_str(),&info,&child),"could not launch fixture process");
    if(!AssignProcessToJobObject(job,child.hProcess)){
        TerminateProcess(child.hProcess,1);CloseHandle(child.hThread);CloseHandle(child.hProcess);throw std::runtime_error("cannot isolate fixture process");
    }
    children.push_back(child.hProcess);ResumeThread(child.hThread);CloseHandle(child.hThread);return child.hProcess;
}

void setLayout(bool replace,bool dock) {
    std::wstring next=profile+L".next";
    std::ofstream out{std::filesystem::path(next)};
    out<<R"({"name":"Native taskbar fixture","version":1,"reserveEdge":false,"hideWindowsTaskbar":)"<<(replace?"true":"false");
    out<<R"(,"widgets":[{"id":"tasks","enabled":)"<<(dock?"true":"false")<<R"(,"type":"tasks","surface":"dock","monitor":0,"group":"center","order":0}]})";
    out.close();require(out.good() && MoveFileExW(next.c_str(),profile.c_str(),MOVEFILE_REPLACE_EXISTING|MOVEFILE_WRITE_THROUGH),"cannot update fixture layout");
}

struct Shell {
    HANDLE proc;
    DWORD pid;
    HWND progman,bar,hidden;
};

Shell startShell(bool delayedShow=false) {
    HANDLE proc=spawn(folder+L"\\NativeTaskbarTest.exe",delayedShow?L"--explorer-delayed":L"--explorer");
    Shell s{proc,GetProcessId(proc)};
    until([&]{s.progman=endpoint(L"Progman",s.pid);s.bar=endpoint(primaryClass,s.pid);s.hidden=endpoint(secondaryClass,s.pid);return s.progman && s.bar && s.hidden;},"private shell did not initialize");
    DWORD_PTR ready=0;
    require(SendMessageTimeoutW(s.progman,ShellReady,0,0,SMTO_ABORTIFHUNG,3000,&ready) && ready,"private shell did not start pumping messages");
    return s;
}

void trace(const Shell& s,const char *phase) {
    auto mark=reinterpret_cast<ULONG_PTR>(GetPropW(s.bar,L"DesktopStudio.NativeTaskbar.Owner.1"));
    std::cout<<phase<<" pid="<<s.pid<<" visible="<<IsWindowVisible(s.bar)<<" marker="<<mark<<" bit="<<(mark&1)<<"\n"<<std::flush;
}
void waitHidden(const Shell& s,const char *message) {
    until([&]{return IsWindow(s.bar) && !IsWindowVisible(s.bar) && GetPropW(s.bar,L"DesktopStudio.NativeTaskbar.Owner.1");},message);
}
void waitRestored(const Shell& s,const char *message) {
    until([&]{return IsWindow(s.bar) && IsWindowVisible(s.bar);},message);
    require(IsWindow(s.hidden) && !IsWindowVisible(s.hidden),"a taskbar that was originally hidden was shown");
}
void run() {
    setLayout(true,true);
    Shell s=startShell();
    waitRestored(s,"the private Explorer did not start visible");
    auto runtime=[&](){return spawn(folder+L"\\Runtime.exe",L"--profile \""+profile+L"\"");};
    auto getControl=[&](HANDLE rt){HWND w=nullptr;until([&]{w=endpoint(controlClass,GetProcessId(rt));return w!=nullptr;},"runtime did not initialize");return w;};
    HANDLE rt=runtime();HWND control=getControl(rt);
    waitHidden(s,"startup did not hide the native taskbar");
    trace(s,"first acquisition");
    DWORD_PTR ack=0;
    require(SendMessageTimeoutW(s.progman,RevealPrimary,0,0,SMTO_ABORTIFHUNG,2000,&ack) && ack==1,"the shell did not attempt a taskbar reveal");
    waitHidden(s,"the shell's reveal remained visible");
    setLayout(false,true);waitRestored(s,"disabling the setting failed to restore the taskbar");
    setLayout(true,true);waitHidden(s,"re-enabling the setting failed");
    setLayout(true,false);waitRestored(s,"removing the last replacement dock did not restore the taskbar");
    setLayout(true,true);waitHidden(s,"re-enabling the replacement dock failed");

    require(PostMessageW(s.progman,WM_CLOSE,0,0) && WaitForSingleObject(s.proc,5000)==WAIT_OBJECT_0,"old private Explorer failed to exit");
    DWORD oldPid=s.pid;s=startShell(true);require(s.pid!=oldPid,"Explorer was not replaced by a new process");
    require(SendMessageTimeoutW(control,RegisterWindowMessageW(L"TaskbarCreated"),0,0,SMTO_ABORTIFHUNG,2000,&ack),"cannot notify runtime of Explorer restart");
    // Explorer can create its taskbar hidden, finish initialization, then show it.
    // Let the renderer observe that first window before the shell requests visibility.
    Sleep(450);
    require(SendMessageTimeoutW(s.progman,RevealPrimary,0,0,SMTO_ABORTIFHUNG,2000,&ack) && ack==1,"restarted shell failed to show its new taskbar");
    waitHidden(s,"recreated taskbar from a new Explorer PID was not hidden");
    trace(s,"successor acquisition");
    require(PostMessageW(control,WM_CLOSE,0,0) && WaitForSingleObject(rt,8000)==WAIT_OBJECT_0,"runtime did not exit normally");
    trace(s,"after clean exit");
    waitRestored(s,"normal exit failed to restore Explorer");
    std::cout<<"PASS startup, forced reveal, live switch, dock removal, new Explorer PID and clean exit\n";

    rt=runtime();getControl(rt);waitHidden(s,"second launch did not suppress the taskbar");
    require(TerminateProcess(rt,77) && WaitForSingleObject(rt,5000)==WAIT_OBJECT_0,"cannot simulate isolated runtime crash");
    waitRestored(s,"recovery helper did not restore the taskbar after an abrupt crash");
    std::cout<<"PASS abrupt runtime exit restores only previously visible Explorer taskbars\n";

    // A crash (an NTSTATUS exit) is relaunched with the same --profile, at most three times in ten
    // minutes; the restart history and the recovery log stay beside the profile.
    rt=runtime();getControl(rt);waitHidden(s,"crash fixture did not suppress the taskbar");
    DWORD last=GetProcessId(rt);
    for(int crash=1;crash<=4;++crash){
        HANDLE victim=OpenProcess(PROCESS_TERMINATE|SYNCHRONIZE,FALSE,last);
        require(victim && TerminateProcess(victim,0xC0000005) && WaitForSingleObject(victim,5000)==WAIT_OBJECT_0,"cannot simulate a runtime crash");
        CloseHandle(victim);
        if(crash<=3){
            HWND next=nullptr;
            untilFor([&]{next=FindWindowW(controlClass,nullptr);return next && owner(next)!=last;},15000,"a crashed runtime was not relaunched");
            last=owner(next);
            HANDLE relaunched=OpenProcess(SYNCHRONIZE,FALSE,last);require(relaunched!=nullptr,"cannot follow the relaunched runtime");children.push_back(relaunched);
            waitHidden(s,"the relaunched runtime did not hide the taskbar again");
        }else{
            waitRestored(s,"the fourth crash left the taskbar hidden");
            Sleep(3000);
            require(!FindWindowW(controlClass,nullptr),"a fourth crash within ten minutes was relaunched");
        }
    }
    require(std::filesystem::exists(folder+L"\\restarts.txt"),"the restart history is not kept beside the profile");
    auto log=readText(folder+L"\\runtime.log");
    require(log.find("relaunched")!=std::string::npos && log.find("taskbar-layout.json")!=std::string::npos,"the relaunch did not carry --profile");
    require(log.find("not relaunched")!=std::string::npos,"the crash-loop stop was not logged");
    std::cout<<"PASS crashes relaunch with the original profile and a crash loop stops after three\n";

    // A hung runtime: --stop ends it, the taskbar comes back, and --stop reports success only then.
    SetEnvironmentVariableW(L"DESKTOPSTUDIO_TEST_HANG",L"1");
    rt=runtime();
    SetEnvironmentVariableW(L"DESKTOPSTUDIO_TEST_HANG",nullptr);
    control=getControl(rt);waitHidden(s,"hang fixture did not suppress the taskbar");
    require(PostMessageW(control,RegisterWindowMessageW(L"DesktopStudio.Test.HangRuntime.1"),0,0),"cannot hang the fixture runtime");
    untilFor([&]{return IsHungAppWindow(control)!=FALSE;},15000,"the fixture runtime did not hang");
    HANDLE stopper=spawn(folder+L"\\Runtime.exe",L"--profile \""+profile+L"\" --stop");
    require(WaitForSingleObject(stopper,45000)==WAIT_OBJECT_0,"Runtime.exe --stop did not finish against a hung runtime");
    DWORD stopCode=1;GetExitCodeProcess(stopper,&stopCode);
    require(stopCode==0,"Runtime.exe --stop reported that a taskbar is still hidden");
    require(WaitForSingleObject(rt,2000)==WAIT_OBJECT_0,"the hung runtime is still running after --stop");
    waitRestored(s,"--stop left the taskbar hidden behind a hung runtime");
    std::cout<<"PASS --stop ends a hung runtime and releases the taskbar\n";

    // A corrupt layout.json falls back to Studio's last good save instead of exiting.
    require(CopyFileW(profile.c_str(),(profile+L".lastgood").c_str(),FALSE),"cannot create the last good layout");
    {std::ofstream bad{std::filesystem::path(profile),std::ios::trunc};bad<<"{\"version\":1,\"widgets\":[";}
    rt=runtime();control=getControl(rt);
    waitHidden(s,"a corrupt layout did not fall back to the last good layout");
    require(readText(folder+L"\\runtime.log").find("started from taskbar-layout.json.lastgood")!=std::string::npos,"the fallback was not logged");
    require(PostMessageW(control,WM_CLOSE,0,0) && WaitForSingleObject(rt,8000)==WAIT_OBJECT_0,"fallback runtime did not exit normally");
    waitRestored(s,"fallback runtime did not restore Explorer");
    setLayout(true,true);
    std::cout<<"PASS a corrupt layout starts from the last good layout\n";

    const std::wstring fresh=folder+L"\\first-run\\layout.json";
    require(!std::filesystem::exists(fresh),"fresh editor fixture already has a profile");
    HANDLE studio=spawn(folder+L"\\Studio.exe",L"--profile \""+fresh+L"\"");
    HWND tray=nullptr;
    const auto title=L"Desktop Studio Editor | "+folder+L"\\Studio.exe | "+fresh;
    until([&]{tray=FindWindowW(nullptr,title.c_str());return tray && owner(tray)==GetProcessId(studio);},"fresh editor did not acquire its tray endpoint");
    until([&]{return std::filesystem::exists(fresh);},"fresh editor did not save its first profile");
    std::ifstream stream{std::filesystem::path(fresh)};
    std::string contents((std::istreambuf_iterator<char>(stream)),{});
    stream.close();auto layout=json::parse(contents);
    require(layout.get("hideWindowsTaskbar").flag() && layout.get("matchWindowsTaskbarSize").flag(),"new Studio layout omitted the replacement taskbar defaults");
    // A new profile asks before its dock replaces the taskbar: nothing hides it until the answer.
    Sleep(1500);
    require(!FindWindowW(controlClass,L"Desktop Studio Runtime") && IsWindowVisible(s.bar),"fresh Studio replaced the taskbar before asking");
    HANDLE chooser=spawn(folder+L"\\NativeTaskbarTest.exe",L"--choose-dock "+std::to_wstring(GetProcessId(studio)));
    DWORD chose=1;
    require(WaitForSingleObject(chooser,30000)==WAIT_OBJECT_0 && GetExitCodeProcess(chooser,&chose) && chose==0,"could not answer the first-run taskbar question");
    until([&]{control=FindWindowW(controlClass,L"Desktop Studio Runtime");return control!=nullptr;},"fresh Studio did not start the runtime after choosing the dock");
    HANDLE editorRuntime=OpenProcess(SYNCHRONIZE,FALSE,owner(control));require(editorRuntime!=nullptr,"cannot verify Studio runtime");children.push_back(editorRuntime);
    waitHidden(s,"fresh editor did not activate its replacement taskbar");
    require(PostMessageW(tray,WM_COMMAND,MAKEWPARAM(2,0),0),"could not dispatch Quit to editor tray");
    require(WaitForSingleObject(studio,8000)==WAIT_OBJECT_0 && WaitForSingleObject(editorRuntime,8000)==WAIT_OBJECT_0,"Studio Quit left a running desktop or editor");
    waitRestored(s,"fresh Studio Quit did not restore native Explorer");
    require(json::parse(readText(fresh)).get("taskbarChoice").str()=="dock","the first-run choice was not saved in the profile");
    std::cout<<"PASS fresh Studio asks first, starts its replacement runtime on the dock choice and Quit restores Explorer\n";
}
}

int wmain(int argc,wchar_t **argv) {
    if(argc==2 && (std::wstring(argv[1])==L"--explorer" || std::wstring(argv[1])==L"--explorer-delayed")){
        try{return fakeExplorer(std::wstring(argv[1])==L"--explorer-delayed");}catch(const std::exception& e){std::cerr<<e.what()<<"\n";return 2;}
    }
    if(argc==3 && std::wstring(argv[1])==L"--choose-dock")return chooseDock(wcstoul(argv[2],nullptr,10));
    if(argc!=2)return 2;
    folder=argv[1];profile=folder+L"\\taskbar-layout.json";
    desktop=L"DesktopStudio-Native-Taskbar-Test-"+std::to_wstring(GetCurrentProcessId());
    HDESK original=GetThreadDesktop(GetCurrentThreadId());
    HDESK isolated=CreateDesktopW(desktop.c_str(),nullptr,nullptr,0,GENERIC_ALL,nullptr);
    int result=0;
    try{
        require(isolated && SetThreadDesktop(isolated),"could not enter private test desktop");
        require(!FindWindowW(primaryClass,nullptr) && !FindWindowW(L"Progman",nullptr),"private desktop unexpectedly contains a shell");
        job=CreateJobObjectW(nullptr,nullptr);JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits{};
        limits.BasicLimitInformation.LimitFlags=JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
        require(job && SetInformationJobObject(job,JobObjectExtendedLimitInformation,&limits,sizeof(limits)),"cannot isolate child processes");
        run();
    }catch(const std::exception& e){std::cerr<<"FAIL "<<e.what()<<"\n";result=1;}
    if(job)CloseHandle(job);
    for(HANDLE h:children){WaitForSingleObject(h,2000);CloseHandle(h);}
    SetThreadDesktop(original);if(isolated)CloseDesktop(isolated);
    return result;
}

