#pragma once

template<class Report> void checkTaskOrderCoverage(Report add)
{
    const auto saved=tasks;
    const HWND savedActive=lastApp;
    auto left=reinterpret_cast<HMONITOR>(1), right=reinterpret_cast<HMONITOR>(2);
    auto window=[](int id){return reinterpret_cast<HWND>(static_cast<INT_PTR>(id));};
    auto app=[&](int id,HMONITOR monitor,const wchar_t *path) {
        return Task{window(id),monitor,std::to_wstring(id),path};
    };
    Task a1=app(301,left,L"A.exe"), a2=app(302,left,L"a.exe"), b=app(303,left,L"B.exe"),
         c=app(304,left,L"C.exe"), a3=app(305,left,L"A.exe"), remote=app(307,right,L"Other.exe");
    auto order=[&](HMONITOR monitor){
        std::vector<HWND> handles;
        for(const auto &group:grouped(tasks,monitor))
            for(const auto &task:group)handles.push_back(task.handle);
        return handles;
    };
    tasks.clear();
    lastApp=nullptr;
    applyTaskSnapshot({a1,b,a2,remote},b.handle);
    a2.title=L"New title";
    // EnumWindows reports front-to-back. Focus changes, minimize/restore and raising
    // a sibling window can each return the very same windows in a different sequence.
    applyTaskSnapshot({b,a2,remote,a1},a2.handle);
    add("taskOrderIgnoresForegroundAndZOrder",order(left)==std::vector<HWND>{a1.handle,a2.handle,b.handle});
    auto groups=grouped(tasks,left);
    add("taskForegroundAndTitleUpdate",lastApp==a2.handle && groups.size()==2 &&
        groups[0].size()==2 && groups[0][1].title==a2.title &&
        taskGroupActive(groups[0],lastApp) && !taskGroupActive(groups[1],lastApp));
    a1.minimized=true;
    applyTaskSnapshot({remote,b,a2,a1},b.handle);
    groups=grouped(tasks,left);
    bool keptMinimized=groups.size()==2 && groups[0].front().handle==a1.handle &&
        groups[0].front().minimized && taskGroupActive(groups[1],lastApp);
    a1.minimized=false;
    applyTaskSnapshot({a1,remote,b,a2},nullptr);
    groups=grouped(tasks,left);
    add("taskOrderAcrossMinimizeRestore",keptMinimized && groups[0].front().handle==a1.handle &&
        !groups[0].front().minimized && !lastApp);
    const Task *unchanged=tasks.data();
    applyTaskSnapshot({a2,b,a1,remote},nullptr);
    add("taskOrderIgnoresUnchangedSnapshot",tasks.data()==unchanged);
    applyTaskSnapshot({c,b,a2,a3,remote},c.handle);
    add("taskOrderSurvivesFirstWindowClosing",order(left)==std::vector<HWND>{a2.handle,a3.handle,b.handle,c.handle});
    applyTaskSnapshot({c,b,remote},nullptr);
    applyTaskSnapshot({a1,c,b,remote},a1.handle);
    add("taskReopenedGroupAppends",order(left)==std::vector<HWND>{b.handle,c.handle,a1.handle});
    b.monitor=right;
    applyTaskSnapshot({b,c,remote,a1},b.handle);
    add("taskOrderMonitorTransfer",order(right)==std::vector<HWND>{remote.handle,b.handle} &&
         order(left)==std::vector<HWND>{c.handle,a1.handle});
    bool hadTimer=timers[TimerVisibility], events=true;
    tasks.clear();
    b.monitor=left;
    a1.processStart=40;
    a2.processStart=20;
    b.processStart=10;
    applyTaskSnapshot({b,a2,a1,c},a1.handle);
    const auto firstStartup=order(left);
    tasks.clear();
    applyTaskSnapshot({c,a1,b,a2},c.handle);
    add("taskStartupIndependentOfFocus",order(left)==firstStartup &&
        firstStartup==std::vector<HWND>{b.handle,a2.handle,a1.handle,c.handle});
    tasks.clear();
    applyTaskSnapshot({c},c.handle);
    applyTaskSnapshot({b,a2,a1,c},b.handle);
    const auto simultaneous=order(left);
    tasks.clear();
    applyTaskSnapshot({c},c.handle);
    applyTaskSnapshot({a1,c,b,a2},a2.handle);
    add("taskCoalescedArrivalsIndependentOfFocus",order(left)==simultaneous);
    for (DWORD event : {EVENT_SYSTEM_FOREGROUND,EVENT_SYSTEM_MINIMIZESTART,EVENT_SYSTEM_MINIMIZEEND,
                        EVENT_OBJECT_REORDER,EVENT_OBJECT_DESTROY})
    {
        setTick(TimerVisibility,false,0);
        winEvent(nullptr,event,control,OBJID_WINDOW,CHILDID_SELF,0,0);
        events &= timers[TimerVisibility];
    }
    setTick(TimerVisibility,hadTimer,65);
    add("taskWindowEventsScheduleRefresh",events);
    tasks=saved;
    lastApp=savedActive;
}
