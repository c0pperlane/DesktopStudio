#pragma once

// The right-click menu of one running-app button, modelled on the Windows taskbar's:
// the app's name starts a new window, then pinning, window state and closing.

inline std::wstring taskAppName(const Task &app)
{
    std::vector<BYTE> data;
    DWORD handle=0,size=app.path.empty()?0:GetFileVersionInfoSizeW(app.path.c_str(),&handle);
    if(size){data.resize(size);if(!GetFileVersionInfoW(app.path.c_str(),0,size,data.data()))data.clear();}
    auto name=trayVersionString(data,L"FileDescription");
    if(name.size()<2)name=trayVersionString(data,L"ProductName");
    if(name.size()<2){
        name=filebase(app.path);
        auto dot=name.find_last_of(L'.');
        if(dot!=std::wstring::npos && dot>0)name.resize(dot);
    }
    if(name.empty())name=app.title;
    // Menu text treats '&' as a mnemonic marker.
    std::wstring safe;
    for(wchar_t c:name){if(c==L'&')safe+=L'&';safe+=c;}
    return safe;
}

inline bool taskAppLaunchable(const Task &app)
{
    return !app.path.empty() && GetFileAttributesW(app.path.c_str())!=INVALID_FILE_ATTRIBUTES &&
           _wcsicmp(filebase(app.path).c_str(),L"ApplicationFrameHost.exe")!=0;
}

// The id of the dock launcher on this display that already starts this app, if any.
inline std::string pinnedLauncherFor(const Profile &profile,unsigned screen,const std::wstring &path)
{
    for(const auto &w:profile.widgets)
        if(w.type=="launcher" && w.surface=="dock" && w.monitor==int(screen) && !w.path.empty() &&
           _wcsicmp(w.path.c_str(),path.c_str())==0)
            return w.id;
    return {};
}

inline void closeTaskWindows(const std::vector<Task> &windows)
{
    for(const auto &window:windows)
        if(IsWindow(window.handle))PostMessageW(window.handle,WM_SYSCOMMAND,SC_CLOSE,0);
}

inline void showTaskFileLocation(const Task &app)
{
    std::wstring args=L"/select,"+quote(app.path);
    ShellExecuteW(nullptr,L"open",L"explorer.exe",args.c_str(),nullptr,SW_SHOWNORMAL);
}
