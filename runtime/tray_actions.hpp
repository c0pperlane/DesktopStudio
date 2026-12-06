#pragma once
#include <uiautomation.h>
#include <shlwapi.h>

// Presses a running app's notification-area button in Explorer's taskbar through UI Automation:
// Invoke for a left click, or ShowContextMenu for the app's own right-click menu. Windows 11
// marks app icons with the automation ID "NotifyItemIcon"; system buttons such as
// "Show Hidden Icons", the clock or volume use "SystemTrayIcon" and are never matched.

inline std::wstring trayButtonLabel(std::wstring name)
{
    auto end=name.find_first_of(L"\r\n");
    if(end!=std::wstring::npos)name.resize(end);
    std::wstring clean;
    for(wchar_t c:name)if(c>=32 && c!=0x200E && c!=0x200F)clean+=c;
    size_t first=clean.find_first_not_of(L' '),last=clean.find_last_not_of(L' ');
    return first==std::wstring::npos?std::wstring():clean.substr(first,last-first+1);
}

inline std::wstring trayVersionString(const std::vector<BYTE> &data,const wchar_t *field)
{
    struct Translation{WORD language,codePage;} *translations=nullptr;
    UINT length=0;
    if(data.empty() || !VerQueryValueW(data.data(),L"\\VarFileInfo\\Translation",reinterpret_cast<void**>(&translations),&length) ||
       length<sizeof(Translation))return {};
    wchar_t key[96];
    swprintf(key,96,L"\\StringFileInfo\\%04x%04x\\%ls",translations->language,translations->codePage,field);
    wchar_t *value=nullptr;
    if(!VerQueryValueW(data.data(),key,reinterpret_cast<void**>(&value),&length) || !value)return {};
    return trayButtonLabel(value);
}

// A Microsoft Store (packaged) app: its package, the Application entry that runs this executable,
// and the name Windows shows for it. The executable's own version info often carries only an
// internal name (WhatsApp's is "WhatsApp.Root").
struct TrayPackage { std::wstring fullName, family, appId, displayName; };
inline std::wstring trayManifestAttribute(const std::wstring &tag,const wchar_t *name)
{
    const std::wstring key=std::wstring(L" ")+name+L"=\"";
    auto at=tag.find(key);
    if(at==std::wstring::npos)return {};
    at+=key.size();
    auto end=tag.find(L'"',at);
    return end==std::wstring::npos?std::wstring():tag.substr(at,end-at);
}
inline bool trayPackage(const std::wstring &path,TrayPackage &out)
{
    auto lower=path;for(auto &c:lower)c=wchar_t(std::towlower(c));
    const auto marker=lower.find(L"\\windowsapps\\");
    if(marker==std::wstring::npos)return false;
    const auto start=marker+13,end=path.find(L'\\',start);
    if(end==std::wstring::npos)return false;
    out.fullName=path.substr(start,end-start);
    HANDLE file=CreateFileW((path.substr(0,end)+L"\\AppxManifest.xml").c_str(),GENERIC_READ,FILE_SHARE_READ,nullptr,OPEN_EXISTING,0,nullptr);
    if(file==INVALID_HANDLE_VALUE)return false;
    std::string bytes;DWORD size=GetFileSize(file,nullptr),read=0;
    if(size!=INVALID_FILE_SIZE && size<(4u<<20)){bytes.resize(size);if(!ReadFile(file,bytes.data(),size,&read,nullptr))read=0;bytes.resize(read);}
    CloseHandle(file);
    if(bytes.empty())return false;
    std::wstring xml(size_t(MultiByteToWideChar(CP_UTF8,0,bytes.data(),int(bytes.size()),nullptr,0)),L'\0');
    MultiByteToWideChar(CP_UTF8,0,bytes.data(),int(bytes.size()),xml.data(),int(xml.size()));
    // Family name = package name + "_" + publisher id, both parts of the full name.
    const auto underscore=out.fullName.find(L'_'),publisher=out.fullName.rfind(L'_');
    if(underscore==std::wstring::npos)return false;
    out.family=out.fullName.substr(0,underscore)+L"_"+out.fullName.substr(publisher+1);
    // The <Application> that runs this executable, and its visual display name.
    const auto exe=path.substr(path.find_last_of(L"\\/")+1);
    for(size_t at=0;(at=xml.find(L"<Application ",at))!=std::wstring::npos;++at){
        const auto close=xml.find(L'>',at);
        if(close==std::wstring::npos)break;
        const auto tag=xml.substr(at,close-at);
        auto executable=trayManifestAttribute(tag,L"Executable");
        auto slash=executable.find_last_of(L"\\/");
        if(slash!=std::wstring::npos)executable=executable.substr(slash+1);
        if(_wcsicmp(executable.c_str(),exe.c_str()))continue;
        out.appId=trayManifestAttribute(tag,L"Id");
        const auto visual=xml.find(L"VisualElements",close);
        const auto next=xml.find(L"<Application ",close);
        if(visual!=std::wstring::npos && (next==std::wstring::npos || visual<next)){
            const auto visualEnd=xml.find(L'>',visual);
            out.displayName=trayManifestAttribute(xml.substr(visual,visualEnd-visual),L"DisplayName");
        }
        break;
    }
    if(out.displayName.empty()){
        const auto open=xml.find(L"<DisplayName>"),close=xml.find(L"</DisplayName>");
        if(open!=std::wstring::npos && close>open)out.displayName=xml.substr(open+13,close-open-13);
    }
    // Localised names are resource references; resolve them as Windows does.
    if(out.displayName.rfind(L"ms-resource:",0)==0){
        const auto resource=out.displayName.substr(12);
        const auto packageName=out.fullName.substr(0,underscore);
        wchar_t resolved[256]{};
        for(auto reference:{L"@{"+out.fullName+L"?ms-resource://"+packageName+L"/Resources/"+resource+L"}",
                            L"@{"+out.fullName+L"?ms-resource://"+packageName+L"/"+resource+L"}",
                            L"@{"+out.fullName+L"?"+out.displayName+L"}"}){
            if(SUCCEEDED(SHLoadIndirectString(reference.c_str(),resolved,256,nullptr)) && resolved[0]){out.displayName=resolved;break;}
        }
        if(out.displayName.rfind(L"ms-resource:",0)==0)out.displayName.clear();
    }
    return true;
}

// Names a tray button may carry for an app, most specific first. The vendor's first word
// (such as "NVIDIA") is the last resort for helpers whose button names their product line.
inline std::vector<std::wstring> trayButtonCandidates(const std::wstring &path,const std::wstring &tip)
{
    std::vector<std::wstring> names;
    auto add=[&](std::wstring value){
        value=trayButtonLabel(value);
        if(value.size()<3)return;
        for(auto &existing:names)if(!_wcsicmp(existing.c_str(),value.c_str()))return;
        names.push_back(value);
    };
    add(tip);
    TrayPackage package;
    if(trayPackage(path,package))add(package.displayName);
    std::vector<BYTE> data;
    DWORD handle=0,size=path.empty()?0:GetFileVersionInfoSizeW(path.c_str(),&handle);
    if(size){data.resize(size);if(!GetFileVersionInfoW(path.c_str(),0,size,data.data()))data.clear();}
    add(trayVersionString(data,L"FileDescription"));
    add(trayVersionString(data,L"ProductName"));
    auto base=path.substr(path.find_last_of(L"\\/")+1);
    if(base.size()>4 && !_wcsicmp(base.c_str()+base.size()-4,L".exe"))base.resize(base.size()-4);
    add(base);
    for(auto vendor:{trayVersionString(data,L"CompanyName"),trayVersionString(data,L"ProductName")}){
        auto space=vendor.find(L' ');
        if(space!=std::wstring::npos)vendor.resize(space);
        if(vendor.size()>=4)add(vendor);
    }
    // Internal names such as "WhatsApp.Root" or "Spotify.Helper": the part before the first dot.
    const auto collected=names;
    for(auto name:collected){
        auto dot=name.find(L'.');
        if(dot==std::wstring::npos || dot<3)continue;
        name.resize(dot);
        if(_wcsicmp(name.c_str(),L"Microsoft") && _wcsicmp(name.c_str(),L"Windows") && _wcsicmp(name.c_str(),L"com"))add(name);
    }
    return names;
}

// When no tray button can be pressed, open the app itself rather than a list: a Store app through
// its app ID (re-activating a running one brings it forward), a desktop app by restoring its window.
inline bool activateTrayApp(const std::wstring &path)
{
    TrayPackage package;
    if(trayPackage(path,package) && !package.appId.empty()){
        AllowSetForegroundWindow(ASFW_ANY);
        const auto target=L"shell:AppsFolder\\"+package.family+L"!"+package.appId;
        return reinterpret_cast<INT_PTR>(ShellExecuteW(nullptr,L"open",target.c_str(),nullptr,nullptr,SW_SHOWNORMAL))>32;
    }
    struct Search{std::wstring path;HWND best=nullptr;} search{path};
    EnumWindows([](HWND window,LPARAM data)->BOOL{
        auto &s=*reinterpret_cast<Search*>(data);
        if(GetWindow(window,GW_OWNER) || !(GetWindowLongPtrW(window,GWL_STYLE)&WS_CAPTION) ||
           (GetWindowLongPtrW(window,GWL_EXSTYLE)&WS_EX_TOOLWINDOW) || !GetWindowTextLengthW(window))return TRUE;
        DWORD pid=0;GetWindowThreadProcessId(window,&pid);
        HANDLE process=OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION,FALSE,pid);
        if(!process)return TRUE;
        wchar_t image[MAX_PATH];DWORD size=MAX_PATH;
        const bool same=QueryFullProcessImageNameW(process,0,image,&size) && !_wcsicmp(image,s.path.c_str());
        CloseHandle(process);
        if(same){s.best=window;return FALSE;}
        return TRUE;
    },reinterpret_cast<LPARAM>(&search));
    if(!search.best)return false;
    if(IsIconic(search.best) || !IsWindowVisible(search.best))ShowWindow(search.best,SW_RESTORE);
    AllowSetForegroundWindow(ASFW_ANY);
    SetForegroundWindow(search.best);
    return true;
}

// Index of the best button for the candidates: a name that starts with one, then one that contains it.
inline int trayButtonMatch(const std::vector<std::wstring> &buttons,const std::vector<std::wstring> &candidates)
{
    auto lower=[](std::wstring s){for(auto &c:s)c=wchar_t(std::towlower(c));return s;};
    for(int pass=0;pass<2;++pass)
        for(auto &candidate:candidates){
            const auto want=lower(candidate);
            for(size_t i=0;i<buttons.size();++i){
                const auto have=lower(buttons[i]);
                if(pass==0?have.rfind(want,0)==0:have.find(want)!=std::wstring::npos)return int(i);
            }
        }
    return -1;
}

// The visible top-level windows right now, so the ones a tray click opens can be told apart.
inline std::set<HWND> trayVisibleWindows()
{
    std::set<HWND> found;
    EnumWindows([](HWND w,LPARAM list)->BOOL{
        if(IsWindowVisible(w))reinterpret_cast<std::set<HWND>*>(list)->insert(w);
        return TRUE;
    },reinterpret_cast<LPARAM>(&found));
    return found;
}
// After an app was asked for its tray menu: bring the menu it opens in front of Desktop Studio's
// bars. Native menus are topmost already but may lack the foreground (then they cannot be dismissed
// by clicking elsewhere); menus many apps draw themselves (Steam, Qt and web-based apps) are plain
// popup windows that would open underneath an always-on-top bar. Only windows that appeared since
// `before` and belong to the app (or are a native menu) are touched.
inline void raiseTrayMenu(const std::wstring &appPath,const std::set<HWND> &before)
{
    std::map<DWORD,bool> appProcess;
    auto ownedByApp=[&](HWND w){
        DWORD pid=0;GetWindowThreadProcessId(w,&pid);
        auto at=appProcess.find(pid);
        if(at!=appProcess.end())return at->second;
        bool same=false;
        if(!appPath.empty())
            if(HANDLE process=OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION,FALSE,pid)){
                wchar_t image[MAX_PATH*2];DWORD size=DWORD(std::size(image));
                same=QueryFullProcessImageNameW(process,0,image,&size) && !_wcsicmp(image,appPath.c_str());
                CloseHandle(process);
            }
        return appProcess[pid]=same;
    };
    ULONGLONG found=0;
    const ULONGLONG start=GetTickCount64();
    // Up to 1.5 s for the menu to appear; keep it in front a little longer once it has.
    while(GetTickCount64()-start<1500 && !(found && GetTickCount64()-found>400)){
        for(HWND w:trayVisibleWindows()){
            if(before.count(w))continue;
            wchar_t cls[32]{};GetClassNameW(w,cls,32);
            const bool nativeMenu=!wcscmp(cls,L"#32768");
            const LONG_PTR style=GetWindowLongPtrW(w,GWL_STYLE);
            // A menu-like window of the app: a popup without a title bar.
            const bool appPopup=!nativeMenu && (style&WS_POPUP) && !(style&WS_CAPTION) && ownedByApp(w);
            if(!nativeMenu && !appPopup)continue;
            if(!found)found=GetTickCount64();
            if(!(GetWindowLongPtrW(w,GWL_EXSTYLE)&WS_EX_TOPMOST) || nativeMenu)
                SetWindowPos(w,HWND_TOPMOST,0,0,0,0,SWP_NOMOVE|SWP_NOSIZE|SWP_NOACTIVATE);
            // A menu opened without the foreground cannot be dismissed by clicking elsewhere.
            HWND front=GetForegroundWindow();DWORD menuOwner=0,active=0;
            GetWindowThreadProcessId(w,&menuOwner);
            if(front)GetWindowThreadProcessId(front,&active);
            if(nativeMenu && menuOwner!=active)SetForegroundWindow(w);
        }
        Sleep(50);
    }
}
// With `labels`, only lists the app buttons Windows currently shows (nothing is pressed or opened).
// `appPath` lets the app's own menu be brought in front of the bars; `why` says what went wrong.
inline bool trayButtonAction(const std::vector<std::wstring> &candidates,bool context,std::vector<std::wstring> *report=nullptr,
                             const std::wstring &appPath={},std::wstring *why=nullptr)
{
    if(candidates.empty() && !report)return false;
    static const GUID automation8{0xe22ad333,0xb25f,0x460c,{0x83,0xd0,0x05,0x81,0x10,0x73,0x95,0xc9}};
    static const GUID automation{0xff48dba4,0x60ef,0x4201,{0xaa,0x87,0x54,0x10,0x3e,0xef,0x59,0x4e}};
    IUIAutomation *uia=nullptr;
    if(FAILED(CoCreateInstance(automation8,nullptr,CLSCTX_INPROC_SERVER,IID_PPV_ARGS(&uia))) &&
       FAILED(CoCreateInstance(automation,nullptr,CLSCTX_INPROC_SERVER,IID_PPV_ARGS(&uia))))return false;
    IUIAutomation2 *timeouts=nullptr;
    if(SUCCEEDED(uia->QueryInterface(IID_PPV_ARGS(&timeouts)))){
        timeouts->put_ConnectionTimeout(1500);timeouts->put_TransactionTimeout(1500);timeouts->Release();
    }
    auto condition=[&](const wchar_t *value){
        VARIANT id{};id.vt=VT_BSTR;id.bstrVal=SysAllocString(value);
        IUIAutomationCondition *made=nullptr;
        if(FAILED(uia->CreatePropertyCondition(UIA_AutomationIdPropertyId,id,&made)))made=nullptr;
        VariantClear(&id);
        return made;
    };
    IUIAutomationCondition *apps=condition(L"NotifyItemIcon"),*system=condition(L"SystemTrayIcon"),*either=nullptr;
    if(apps && system)uia->CreateOrCondition(apps,system,&either);
    std::vector<IUIAutomationElement*> elements;
    std::vector<std::wstring> labels;
    IUIAutomationElement *chevron=nullptr;
    // Windows 11 hosts the taskbar and the overflow flyout in XAML islands; query each island directly.
    // App icons are "NotifyItemIcon"; the "Show Hidden Icons" chevron is the system button before them.
    auto collect=[&]{
        for(auto *element:elements)element->Release();
        elements.clear();labels.clear();
        if(!either)return;
        for(HWND owner:{FindWindowW(L"Shell_TrayWnd",nullptr),FindWindowW(L"TopLevelWindowForOverflowXamlIsland",nullptr)}){
            if(!owner)continue;
            std::vector<HWND> hosts;
            EnumChildWindows(owner,[](HWND child,LPARAM list)->BOOL{
                wchar_t name[64]{};GetClassNameW(child,name,64);
                if(!wcscmp(name,L"Windows.UI.Input.InputSite.WindowClass"))reinterpret_cast<std::vector<HWND>*>(list)->push_back(child);
                return TRUE;
            },reinterpret_cast<LPARAM>(&hosts));
            for(HWND host:hosts){
                IUIAutomationElement *root=nullptr;IUIAutomationElementArray *found=nullptr;
                if(SUCCEEDED(uia->ElementFromHandle(host,&root)) && root &&
                   SUCCEEDED(root->FindAll(TreeScope_Descendants,either,&found)) && found){
                    int count=0;found->get_Length(&count);
                    bool seenApp=false;
                    for(int i=0;i<count;++i){
                        IUIAutomationElement *element=nullptr;BSTR name=nullptr,id=nullptr;
                        if(SUCCEEDED(found->GetElement(i,&element)) && element &&
                           SUCCEEDED(element->get_CurrentAutomationId(&id)) && id){
                            if(!wcscmp(id,L"NotifyItemIcon")){
                                seenApp=true;
                                if(SUCCEEDED(element->get_CurrentName(&name)) && name){
                                    labels.push_back(trayButtonLabel(name));elements.push_back(element);element=nullptr;
                                }
                            }else if(!seenApp && !chevron && owner==FindWindowW(L"Shell_TrayWnd",nullptr)){
                                chevron=element;element=nullptr;
                            }
                        }
                        if(id)SysFreeString(id);
                        if(name)SysFreeString(name);
                        if(element)element->Release();
                    }
                }
                if(found)found->Release();
                if(root)root->Release();
            }
        }
    };
    collect();
    // Explorer's automation tree can come back empty while it is busy: ask again before giving up.
    for(int attempt=0;attempt<3 && labels.empty() && !report;++attempt){Sleep(200);collect();}
    if(report){
        *report=labels;
        if(chevron)chevron->Release();
        for(auto *made:{apps,system,either})if(made)made->Release();
        for(auto *element:elements)element->Release();
        uia->Release();
        return false;
    }
    int index=trayButtonMatch(labels,candidates);
    // A button can be missing for a moment while its app updates it; look once more.
    if(index<0 && !labels.empty()){Sleep(250);collect();index=trayButtonMatch(labels,candidates);}
    // Icons hidden in the overflow only exist once Windows has built its overflow flyout.
    // Open it once through the chevron; afterwards its buttons stay reachable while closed.
    if(index<0 && chevron && !FindWindowW(L"TopLevelWindowForOverflowXamlIsland",nullptr)){
        IUIAutomationInvokePattern *open=nullptr;
        if(SUCCEEDED(chevron->GetCurrentPatternAs(UIA_InvokePatternId,IID_PPV_ARGS(&open))) && open){
            open->Invoke();
            for(int wait=0;wait<20 && !FindWindowW(L"TopLevelWindowForOverflowXamlIsland",nullptr);++wait)Sleep(50);
            Sleep(150);
            collect();
            index=trayButtonMatch(labels,candidates);
            if(index<0)open->Invoke();
            open->Release();
        }
    }
    if(chevron)chevron->Release();
    for(auto *made:{apps,system,either})if(made)made->Release();
    bool done=false;
    if(index>=0){
        auto *element=elements[size_t(index)];
        // The app opens its menu or window from Explorer's tray callback. It may only take the
        // foreground if we pass on the permission our click gave us; a tray menu opened in the
        // background cannot be dismissed by clicking elsewhere.
        AllowSetForegroundWindow(ASFW_ANY);
        if(context){
            const auto before=trayVisibleWindows();
            IUIAutomationElement3 *menu=nullptr;
            if(SUCCEEDED(element->QueryInterface(IID_PPV_ARGS(&menu)))){
                done=SUCCEEDED(menu->ShowContextMenu());
                // Explorer occasionally refuses while it is busy; one more try.
                if(!done){Sleep(200);done=SUCCEEDED(menu->ShowContextMenu());}
                menu->Release();
            }
            if(done)raiseTrayMenu(appPath,before);
            else if(why)*why=L"Explorer did not open the menu of \""+labels[size_t(index)]+L"\"";
        }else{
            IUIAutomationInvokePattern *invoke=nullptr;
            if(SUCCEEDED(element->GetCurrentPatternAs(UIA_InvokePatternId,IID_PPV_ARGS(&invoke))) && invoke){
                done=SUCCEEDED(invoke->Invoke());invoke->Release();
            }
        }
    }
    if(index<0 && why){
        std::wstring shown;
        for(auto &label:labels)shown+=(shown.empty()?L"":L" | ")+label;
        std::wstring wanted;
        for(auto &name:candidates)wanted+=(wanted.empty()?L"":L" | ")+name;
        *why=labels.empty()?L"Explorer listed no tray buttons":L"no button matched ["+wanted+L"] among ["+shown+L"]";
    }
    for(auto *element:elements)element->Release();
    uia->Release();
    return done;
}
