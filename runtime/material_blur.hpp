#pragma once
#include "host_backdrop.hpp"

inline bool windowsTransparencyEffects()
{
    DWORD value=1,size=sizeof(value);
    if(RegGetValueW(HKEY_CURRENT_USER,L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize",
                    L"EnableTransparency",RRF_RT_REG_DWORD,nullptr,&value,&size)!=ERROR_SUCCESS)return true;
    return value!=0;
}

// Live-Blur: DWM blurs whatever is behind the window, live, as apps move underneath. The accent
// policy blurs the whole window rectangle, so a blur-behind region clips it to the tile's exact
// shape (rounded, melt or flush). Unlike the host-backdrop brush, this draws real content on 26H2.
class LiveBlur
{
    HWND window=nullptr;
    struct AccentPolicy{int state,flags;DWORD gradient;int animation;};
    struct CompositionData{int attribute;void *data;SIZE_T size;};
    static bool accent(HWND w,int state)
    {
        using Set=BOOL(WINAPI*)(HWND,CompositionData*);
        static const auto set=reinterpret_cast<Set>(GetProcAddress(GetModuleHandleW(L"user32.dll"),"SetWindowCompositionAttribute"));
        if(!set)return false;
        AccentPolicy policy{state,0,0,0};
        CompositionData data{19 /*WCA_ACCENT_POLICY*/,&policy,sizeof(policy)};
        return set(w,&data)!=FALSE;
    }
    static std::vector<LiveBlur*> &all(){static std::vector<LiveBlur*> list;return list;}
public:
    LiveBlur()=default;
    LiveBlur(const LiveBlur&)=delete;
    LiveBlur& operator=(const LiveBlur&)=delete;
    ~LiveBlur(){close();}
    // DWM keeps a blur it has drawn until the window's blur is switched off and on again, so
    // content appearing behind needs this nudge (measured on 26H2: re-applying alone does nothing).
    void refresh(){if(window && IsWindow(window)){accent(window,0);accent(window,3);}}
    static void refreshAll(){for(auto *blur:all())blur->refresh();}
    static bool anyActive(){return !all().empty();}
    // Whether a screen rectangle overlaps any live blur.
    static bool overlaps(const RECT &area)
    {
        for(auto *blur:all()){
            RECT r{},overlap{};
            if(blur->window && GetWindowRect(blur->window,&r) && IntersectRect(&overlap,&r,&area))return true;
        }
        return false;
    }
    bool update(HWND target,HRGN shape)
    {
        if(window && window!=target)close();
        if(!accent(target,3 /*ACCENT_ENABLE_BLURBEHIND*/))return false;
        DWM_BLURBEHIND region{DWM_BB_ENABLE|DWM_BB_BLURREGION,TRUE,shape,FALSE};
        if(FAILED(DwmEnableBlurBehindWindow(target,&region))){accent(target,0);return false;}
        window=target;
        if(std::find(all().begin(),all().end(),this)==all().end())all().push_back(this);
        return true;
    }
    void close()
    {
        all().erase(std::remove(all().begin(),all().end(),this),all().end());
        if(!window)return;
        if(IsWindow(window)){
            accent(window,0 /*ACCENT_DISABLED*/);
            DWM_BLURBEHIND off{DWM_BB_ENABLE,FALSE,nullptr,FALSE};
            DwmEnableBlurBehindWindow(window,&off);
        }
        window=nullptr;
    }
};

class WidgetBackdrop
{
    LiveBlur visual;
    HWND underlay=nullptr;
    static LRESULT CALLBACK underlayProc(HWND hwnd,UINT msg,WPARAM wp,LPARAM lp)
    {
        switch(msg){
        case WM_NCHITTEST:return HTTRANSPARENT;
        case WM_MOUSEACTIVATE:return MA_NOACTIVATE;
        case WM_ERASEBKGND:return 1;
        }
        return DefWindowProcW(hwnd,msg,wp,lp);
    }
    static HWND createUnderlay(HWND tile)
    {
        static const wchar_t name[]=L"DesktopStudio.Runtime.WidgetBackdrop.1";
        static const ATOM registered=[]{
            WNDCLASSW wc{};
            wc.hInstance=GetModuleHandleW(nullptr);wc.lpszClassName=name;wc.lpfnWndProc=underlayProc;
            return RegisterClassW(&wc);
        }();
        RECT r{};
        if(!registered || !GetWindowRect(tile,&r))return nullptr;
        // A content-free window directly below the tile carries DWM's blur. DWM draws black under
        // windows with composition content or layering, so this one has neither. It is shaped like
        // the tile, which covers it entirely, so it never sees a click.
        DWORD flags=WS_EX_TOOLWINDOW|WS_EX_NOACTIVATE|WS_EX_TRANSPARENT|WS_EX_NOREDIRECTIONBITMAP;
        flags|=GetWindowLongPtrW(tile,GWL_EXSTYLE)&WS_EX_TOPMOST;
        return CreateWindowExW(flags,name,L"",WS_POPUP,r.left,r.top,r.right-r.left,r.bottom-r.top,
                               nullptr,nullptr,GetModuleHandleW(nullptr),nullptr);
    }
public:
    ~WidgetBackdrop(){close();}
    void close()
    {
        visual.close();
        if(underlay){DestroyWindow(underlay);underlay=nullptr;}
    }
    void sync(HWND tile)
    {
        RECT r{},at{};
        if(!underlay || !GetWindowRect(tile,&r))return;
        const bool show=IsWindowVisible(tile)!=FALSE;
        const bool shown=IsWindowVisible(underlay)!=FALSE;
        if(!show && !shown)return;
        UINT flags=SWP_NOACTIVATE|SWP_NOOWNERZORDER|(show?SWP_SHOWWINDOW:SWP_HIDEWINDOW);
        if(GetWindowRect(underlay,&at)){
            if(at.left==r.left && at.top==r.top)flags|=SWP_NOMOVE;
            if(at.right-at.left==r.right-r.left && at.bottom-at.top==r.bottom-r.top)flags|=SWP_NOSIZE;
        }
        if(GetWindow(tile,GW_HWNDNEXT)==underlay)flags|=SWP_NOZORDER;
        constexpr UINT stationary=SWP_NOMOVE|SWP_NOSIZE|SWP_NOZORDER;
        if(show==shown && (flags&stationary)==stationary)return;
        SetWindowPos(underlay,tile,r.left,r.top,r.right-r.left,r.bottom-r.top,flags);
        // Something else is behind the bar now; let DWM blur it.
        if(show && (flags&(SWP_NOMOVE|SWP_NOSIZE))!=(SWP_NOMOVE|SWP_NOSIZE))visual.refresh();
    }
    bool update(HWND tile,HRGN mask)
    {
        // The blur always lives on the underlay: on the tile itself DWM draws it black.
        if(!underlay)underlay=createUnderlay(tile);
        if(!underlay)return false;
        HRGN shape=CreateRectRgn(0,0,0,0);
        if(shape && CombineRgn(shape,mask,nullptr,RGN_COPY)!=ERROR){
            if(!SetWindowRgn(underlay,shape,FALSE))DeleteObject(shape);
        }else if(shape)DeleteObject(shape);
        if(!visual.update(underlay,mask)){close();return false;}
        sync(tile);
        return true;
    }
};
