#include <windows.h>
#include <dwmapi.h>
#include <vector>
#include <new>
// MinGW's WinRT projection specializes IReference twice for unsigned char
// (UInt8 and Boolean). This translation unit uses neither specialization.
#ifdef __MINGW32__
#define ____FIReference_1_boolean_INTERFACE_DEFINED__
#endif

#include <windows.ui.composition.h>
#include <dispatcherqueue.h>
#include <roapi.h>
#include <wrl/client.h>
#include <wrl/wrappers/corewrappers.h>

// Draw the system backdrop below the tile's painted contents. Win32's accent
// policy applies to a whole window even when SetWindowRgn excludes its corners.
namespace StudioBackdrop {
namespace comp = ABI::Windows::UI::Composition;
using Microsoft::WRL::ComPtr;

// These two interfaces are missing from the LLVM-MinGW composition headers.
struct Compositor3 : IInspectable {
    virtual HRESULT STDMETHODCALLTYPE CreateHostBackdropBrush(IInspectable **brush) = 0;
};
inline constexpr IID compositor3Id = {0xc9dd8ef0,0x6eb1,0x4e3c,{0xa6,0x58,0x67,0x5d,0x9c,0x64,0xd4,0xab}};
struct DesktopInterop : IUnknown {
    virtual HRESULT STDMETHODCALLTYPE CreateDesktopWindowTarget(HWND hwnd, BOOL top, IInspectable **target) = 0;
    virtual HRESULT STDMETHODCALLTYPE EnsureOnThread(DWORD thread) = 0;
};
inline constexpr IID desktopInteropId = {0x29e691fa,0x4567,0x4dca,{0xb3,0x19,0xd0,0xf2,0x07,0xeb,0x68,0x07}};

struct Device {
    ComPtr<ABI::Windows::System::IDispatcherQueueController> queue;
    ComPtr<comp::ICompositor> compositor;
    ComPtr<DesktopInterop> desktop;
    ComPtr<comp::ICompositionBrush> brush;
    bool ready() {
        if(brush)return true;
        if(!queue){
            DispatcherQueueOptions options{sizeof(options),DQTYPE_THREAD_CURRENT,DQTAT_COM_NONE};
            // An embedding host can already own the thread's dispatcher.
            // Activating the compositor below tests either queue.
            CreateDispatcherQueueController(options,&queue);
        }
        Microsoft::WRL::Wrappers::HStringReference name(L"Windows.UI.Composition.Compositor");
        ComPtr<IInspectable> object,backdrop;
        ComPtr<Compositor3> factory;
        return SUCCEEDED(RoActivateInstance(name.Get(),&object)) &&
            SUCCEEDED(object.As(&compositor)) &&
            SUCCEEDED(object->QueryInterface(desktopInteropId,reinterpret_cast<void**>(desktop.ReleaseAndGetAddressOf()))) &&
            SUCCEEDED(object->QueryInterface(compositor3Id,reinterpret_cast<void**>(factory.GetAddressOf()))) &&
            SUCCEEDED(factory->CreateHostBackdropBrush(&backdrop)) && SUCCEEDED(backdrop.As(&brush));
    }
};
inline Device &device(){static Device shared;return shared;}
}

// One retained visual per horizontal band of the region. GDI already merges
// identical scanlines, including a single rectangle for the whole straight body.
class HostBackdrop {
    using Device=StudioBackdrop::Device;
    template<class T> using Ptr=Microsoft::WRL::ComPtr<T>;
    HWND hwnd=nullptr;
    Ptr<StudioBackdrop::comp::ICompositionTarget> target;
    Ptr<StudioBackdrop::comp::IVisualCollection> children;
    std::vector<Ptr<StudioBackdrop::comp::IVisual>> bands;
    std::vector<RECT> previous;

    bool attach(HWND window,Device &d) {
        BOOL enable=TRUE;
        if(FAILED(DwmSetWindowAttribute(window,DWMWA_USE_HOSTBACKDROPBRUSH,&enable,sizeof(enable))))return false;
        hwnd=window;
        Ptr<IInspectable> raw;
        Ptr<StudioBackdrop::comp::IContainerVisual> root;
        Ptr<StudioBackdrop::comp::IVisual> visual;
        return SUCCEEDED(d.desktop->CreateDesktopWindowTarget(window,FALSE,&raw)) &&
               SUCCEEDED(raw.As(&target)) && SUCCEEDED(d.compositor->CreateContainerVisual(&root)) &&
               SUCCEEDED(root.As(&visual)) && SUCCEEDED(root->get_Children(&children)) &&
               SUCCEEDED(target->put_Root(visual.Get()));
    }
    bool setBands(Device &d, const RECT *rects, size_t count) {
        while(bands.size()>count){
            if(FAILED(children->Remove(bands.back().Get())))return false;
            bands.pop_back();
        }
        for(size_t i=0;i<count;++i){
            const RECT &r=rects[i];
            if(i==bands.size()){
                Ptr<StudioBackdrop::comp::ISpriteVisual> sprite;
                Ptr<StudioBackdrop::comp::IVisual> visual;
                if(FAILED(d.compositor->CreateSpriteVisual(&sprite)) || FAILED(sprite->put_Brush(d.brush.Get())) ||
                   FAILED(sprite.As(&visual)) || FAILED(children->InsertAtTop(visual.Get())))return false;
                bands.emplace_back(std::move(visual));
            } else if(i<previous.size() && EqualRect(&r,&previous[i]))continue;
            if(FAILED(bands[i]->put_Offset({float(r.left),float(r.top),0.f})) ||
               FAILED(bands[i]->put_Size({float(r.right-r.left),float(r.bottom-r.top)})))return false;
        }
        previous.assign(rects,rects+count);
        return true;
    }
public:
    HostBackdrop()=default;
    HostBackdrop(const HostBackdrop&)=delete;
    HostBackdrop& operator=(const HostBackdrop&)=delete;
    ~HostBackdrop(){close();}
    bool update(HWND window, HRGN region) {
        if(!window || !region){close();return false;}
        if(hwnd!=window)close();
        DWORD bytes=GetRegionData(region,0,nullptr);
        if(!bytes){close();return false;}
        std::vector<DWORD> storage((bytes+sizeof(DWORD)-1)/sizeof(DWORD));
        auto data=reinterpret_cast<RGNDATA*>(storage.data());
        if(!GetRegionData(region,bytes,data) || !data->rdh.nCount){close();return false;}
        auto &d=StudioBackdrop::device();
        if(!d.ready() || (!children && !attach(window,d)) ||
           !setBands(d,reinterpret_cast<const RECT*>(data->Buffer),data->rdh.nCount)){
            close();return false;
        }
        return true;
    }
    void close() {
        if(target)target->put_Root(nullptr);
        previous.clear();bands.clear();children.Reset();target.Reset();
        if(hwnd && IsWindow(hwnd)){
            BOOL enable=FALSE;DwmSetWindowAttribute(hwnd,DWMWA_USE_HOSTBACKDROPBRUSH,&enable,sizeof(enable));
        }
        hwnd=nullptr;
    }
};

extern "C" __declspec(dllexport) void WINAPI StudioBackdropClose(void **handle) noexcept {
    if(handle){
        delete static_cast<HostBackdrop*>(*handle);
        *handle=nullptr;
    }
}
extern "C" __declspec(dllexport) BOOL WINAPI StudioBackdropUpdate(void **handle,HWND window,HRGN region) noexcept {
    if(!handle)return FALSE;
    try{
        if(!*handle)*handle=new HostBackdrop;
        if(static_cast<HostBackdrop*>(*handle)->update(window,region))return TRUE;
    }catch(const std::bad_alloc&){}
    StudioBackdropClose(handle);
    return FALSE;
}
