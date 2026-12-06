#pragma once
#include "platform.hpp"
constexpr UINT msgVolume = WM_APP + 21, msgDevice = WM_APP + 22;
struct VolumeObserver : IAudioEndpointVolumeCallback, IMMNotificationClient
{
    volatile LONG refs = 1;
    HWND receiver = nullptr;
    IMMDeviceEnumerator *devices = nullptr;
    IAudioEndpointVolume *volume = nullptr;
    bool listening = false;
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID id, void **out) override
    {
        if (!out)
            return E_POINTER;
        *out = nullptr;
        if (id == __uuidof(IUnknown) || id == __uuidof(IAudioEndpointVolumeCallback))
            *out = static_cast<IAudioEndpointVolumeCallback *>(this);
        else if (id == __uuidof(IMMNotificationClient))
            *out = static_cast<IMMNotificationClient *>(this);
        else
            return E_NOINTERFACE;
        AddRef();
        return S_OK;
    }
    ULONG STDMETHODCALLTYPE AddRef() override
    {
        return InterlockedIncrement(&refs);
    }
    ULONG STDMETHODCALLTYPE Release() override
    {
        return InterlockedDecrement(&refs);
    }
    HRESULT STDMETHODCALLTYPE OnNotify(PAUDIO_VOLUME_NOTIFICATION_DATA) override
    {
        PostMessageW(receiver, msgVolume, 0, 0);
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE OnDeviceStateChanged(LPCWSTR, DWORD) override
    {
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE OnDeviceAdded(LPCWSTR) override
    {
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE OnDeviceRemoved(LPCWSTR) override
    {
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE OnDefaultDeviceChanged(EDataFlow flow, ERole role, LPCWSTR) override
    {
        if (flow == eRender && role == eMultimedia)
            PostMessageW(receiver, msgDevice, 0, 0);
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE OnPropertyValueChanged(LPCWSTR, const PROPERTYKEY) override
    {
        return S_OK;
    }
    void reconnect()
    {
        if (volume)
        {
            volume->UnregisterControlChangeNotify(this);
            release(volume);
        }
        if (!devices)
            return;
        IMMDevice *d = nullptr;
        if (FAILED(devices->GetDefaultAudioEndpoint(eRender, eMultimedia, &d)))
            return;
        d->Activate(__uuidof(IAudioEndpointVolume), CLSCTX_ALL, nullptr, (void **)&volume);
        d->Release();
        if (volume)
            volume->RegisterControlChangeNotify(this);
    }
    void enable(bool on, HWND h)
    {
        if (listening == on)
            return;
        receiver = h;
        listening = on;
        if (!on)
        {
            if (volume)
            {
                volume->UnregisterControlChangeNotify(this);
                release(volume);
            }
            if (devices)
            {
                devices->UnregisterEndpointNotificationCallback(this);
                release(devices);
            }
            return;
        }
        if (SUCCEEDED(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_INPROC_SERVER,
                                       __uuidof(IMMDeviceEnumerator), (void **)&devices)))
        {
            devices->RegisterEndpointNotificationCallback(this);
            reconnect();
        }
    }
    std::wstring get()
    {
        float lv = 0;
        BOOL mute = FALSE;
        if (!volume || FAILED(volume->GetMasterVolumeLevelScalar(&lv)))
            return L"\u2014";
        volume->GetMute(&mute);
        return mute ? L"Muted" : number(lv * 100) + L"%";
    }
    // The level (0-100) and mute state for the speaker icon; false without an output device.
    bool level(int &percent, bool &mute)
    {
        float lv = 0;
        BOOL muted = FALSE;
        if (!volume || FAILED(volume->GetMasterVolumeLevelScalar(&lv)))
            return false;
        volume->GetMute(&muted);
        percent = int(std::lround(std::clamp(lv, 0.f, 1.f) * 100));
        mute = muted != FALSE;
        return true;
    }
    void toggle()
    {
        BOOL m;
        if (volume && SUCCEEDED(volume->GetMute(&m)))
            volume->SetMute(!m, nullptr);
    }
    void adjust(int step)
    {
        float f;
        if (volume && SUCCEEDED(volume->GetMasterVolumeLevelScalar(&f)))
            volume->SetMasterVolumeLevelScalar(std::clamp(f + float(step) * .025f, 0.f, 1.f), nullptr);
    }
};
struct Task
{
    HWND handle;
    HMONITOR monitor;
    std::wstring title, path;
    bool minimized = false;
    DWORD processId = 0;
    uint64_t processStart = 0;
};

inline bool taskGroupActive(const std::vector<Task> &group, HWND foreground)
{
    return foreground && std::any_of(group.begin(),group.end(),
                                     [foreground](const Task &t){return t.handle==foreground;});
}

// The shell enumerates windows from front to back. Keep a separate order for each
// monitor's app groups and, within each group, for its surviving window handles.
inline std::vector<Task> orderedTaskSnapshot(const std::vector<Task> &previous, std::vector<Task> observed)
{
    using AppKey = std::pair<HMONITOR,std::wstring>;
    auto compareApps=[](const AppKey &a, const AppKey &b){
        if (a.first!=b.first) return std::less<HMONITOR>{}(a.first,b.first);
        return _wcsicmp(a.second.c_str(),b.second.c_str())<0;
    };
    std::map<AppKey,size_t,decltype(compareApps)> appOrder(compareApps);
    auto groupRank=[&](const Task &t){
        return appOrder.emplace(AppKey{t.monitor,t.path},appOrder.size()).first->second;
    };
    using Rank = std::pair<size_t,size_t>;
    std::map<HWND,Rank> oldWindows;
    for (size_t i=0;i<previous.size();++i)
        oldWindows.emplace(previous[i].handle,Rank{groupRank(previous[i]),i});

    std::vector<std::pair<Rank,size_t>> positions;
    positions.reserve(observed.size());
    std::vector<size_t> arrivals;
    for (size_t i=0;i<observed.size();++i)
    {
        const Task &t=observed[i];
        auto old=oldWindows.find(t.handle);
        auto group=appOrder.find({t.monitor,t.path});
        if (old!=oldWindows.end() && group!=appOrder.end() && old->second.first==group->second &&
            previous[old->second.second].processId==t.processId)
            positions.push_back({old->second,i});
        else arrivals.push_back(i);
    }
    // A startup scan, resume or coalesced shell event may discover several windows
    // together. Process birth is available even if other windows currently cover them.
    std::sort(arrivals.begin(),arrivals.end(),[&](size_t i,size_t j){
        const Task &a=observed[i], &b=observed[j];
        if (a.processStart!=b.processStart)
            return a.processStart && (!b.processStart || a.processStart<b.processStart);
        int pathOrder=_wcsicmp(a.path.c_str(),b.path.c_str());
        if (pathOrder!=0) return pathOrder<0;
        return std::less<HWND>{}(a.handle,b.handle);
    });
    for (size_t i=0;i<arrivals.size();++i)
    {
        size_t index=arrivals[i];
        positions.push_back({{groupRank(observed[index]),previous.size()+i},index});
    }
    std::sort(positions.begin(),positions.end());
    std::vector<Task> result;
    result.reserve(positions.size());
    for (const auto &p:positions) result.push_back(std::move(observed[p.second]));
    return result;
}
struct TaskProcess
{
    std::wstring path;
    uint64_t started=0;
};
inline TaskProcess taskProcess(DWORD pid)
{
    TaskProcess result;
    HANDLE app=OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION,FALSE,pid);
    if (app)
    {
        wchar_t name[2048]; DWORD n=2048;
        if (QueryFullProcessImageNameW(app,0,name,&n)) result.path.assign(name,n);
        FILETIME creation,exit,kernel,user;
        if (GetProcessTimes(app,&creation,&exit,&kernel,&user))
            result.started=(uint64_t(creation.dwHighDateTime)<<32)|creation.dwLowDateTime;
        CloseHandle(app);
    }
    if (result.path.empty()) result.path=std::to_wstring(pid);
    return result;
}
struct TaskScan
{
    std::map<HWND,const Task*> known;
    std::map<DWORD,TaskProcess> newProcesses;
    std::vector<Task> windows;

    explicit TaskScan(const std::vector<Task> &previous)
    {
        for (const auto &t:previous) known.emplace(t.handle,&t);
    }
};
inline BOOL CALLBACK collectTask(HWND w, LPARAM ptr)
{
    if (!IsWindowVisible(w) || cloaked(w) || shellWindow(w))
        return TRUE;
    DWORD pid = 0;
    GetWindowThreadProcessId(w, &pid);
    if (pid == GetCurrentProcessId())
        return TRUE;
    LONG_PTR style = GetWindowLongPtrW(w, GWL_EXSTYLE);
    if (style & WS_EX_TOOLWINDOW || (!(style & WS_EX_APPWINDOW) && GetWindow(w, GW_OWNER)))
        return TRUE;
    auto title = wintext(w);
    if (title.empty())
        return TRUE;
    auto &scan=*reinterpret_cast<TaskScan*>(ptr);
    Task t{w,MonitorFromWindow(w,MONITOR_DEFAULTTONEAREST),std::move(title),{},IsIconic(w)!=FALSE,pid};
    auto old=scan.known.find(w);
    if (old!=scan.known.end() && old->second->processId==pid)
    {
        t.path=old->second->path;
        t.processStart=old->second->processStart;
    }
    else
    {
        auto entry=scan.newProcesses.try_emplace(pid);
        if (entry.second) entry.first->second=taskProcess(pid);
        t.path=entry.first->second.path;
        t.processStart=entry.first->second.started;
    }
    scan.windows.push_back(std::move(t));
    return TRUE;
}
inline void toggleTask(HWND w)
{
    if (!IsWindow(w))
        return;
    if (IsIconic(w))
    {
        ShowWindowAsync(w, SW_RESTORE);
        SetForegroundWindow(w);
    }
    else if (w == GetForegroundWindow())
        ShowWindowAsync(w, SW_MINIMIZE);
    else
        SetForegroundWindow(w);
}
template <class Shown>
inline std::vector<std::vector<Task>> groupedWhere(const std::vector<Task> &tasks, Shown shown)
{
    std::vector<std::vector<Task>> groups;
    for (auto &t : tasks)
    {
        if (!shown(t.monitor))
            continue;
        auto it = std::find_if(groups.begin(), groups.end(), [&](auto &g) {
            return _wcsicmp(g.front().path.c_str(), t.path.c_str()) == 0;
        });
        if (it == groups.end())
            groups.push_back({t});
        else
            it->push_back(t);
    }
    return groups;
}
inline std::vector<std::vector<Task>> grouped(const std::vector<Task> &tasks, HMONITOR monitor)
{
    return groupedWhere(tasks, [&](HMONITOR m) { return m == monitor; });
}
inline std::vector<std::vector<Task>> grouped(const std::vector<Task> &tasks, const std::set<HMONITOR> &shown)
{
    return groupedWhere(tasks, [&](HMONITOR m) { return shown.count(m) != 0; });
}
