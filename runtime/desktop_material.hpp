#pragma once
#include <wrl/client.h>

// A desktop child cannot request a DWM backdrop. Build one small, blurred
// wallpaper bitmap per active monitor. All image I/O and filtering run off the UI thread.
namespace DesktopMaterial {
using Microsoft::WRL::ComPtr;
constexpr UINT readyMessage=WM_APP+115;
struct Image {
    UINT width=0,height=0;
    std::vector<DWORD> pixels;
};
struct View { RECT monitor,desktop;UINT dpi; };
struct Picture { Image reduced;UINT width=0,height=0; };

inline bool decode(const wchar_t *path,Picture &photo)
{
    ComPtr<IWICImagingFactory> factory;
    ComPtr<IWICBitmapDecoder> decoder;
    ComPtr<IWICBitmapFrameDecode> frame;
    ComPtr<IWICBitmapScaler> scaler;
    ComPtr<IWICFormatConverter> converter;
    if(FAILED(CoCreateInstance(CLSID_WICImagingFactory,nullptr,CLSCTX_INPROC_SERVER,IID_PPV_ARGS(&factory))) ||
       FAILED(factory->CreateDecoderFromFilename(path,nullptr,GENERIC_READ,WICDecodeMetadataCacheOnDemand,&decoder)) ||
       FAILED(decoder->GetFrame(0,&frame)) || FAILED(frame->GetSize(&photo.width,&photo.height)) ||
       !photo.width || !photo.height || FAILED(factory->CreateBitmapScaler(&scaler)) ||
       FAILED(factory->CreateFormatConverter(&converter)))return false;
    double scale=std::min(1.,2048./std::max(photo.width,photo.height));
    auto &image=photo.reduced;
    image.width=std::max(1L,std::lround(photo.width*scale));
    image.height=std::max(1L,std::lround(photo.height*scale));
    if(FAILED(scaler->Initialize(frame.Get(),image.width,image.height,WICBitmapInterpolationModeFant)) ||
       FAILED(converter->Initialize(scaler.Get(),GUID_WICPixelFormat32bppPBGRA,WICBitmapDitherTypeNone,
                                    nullptr,0,WICBitmapPaletteTypeCustom)))return false;
    image.pixels.resize(size_t(image.width)*image.height);
    return SUCCEEDED(converter->CopyPixels(nullptr,4*image.width,UINT(image.pixels.size()*4),
                                         reinterpret_cast<BYTE*>(image.pixels.data())));
}

struct Placement {
    double x,y,w,h;
    bool tile;
    Placement(const View &view,const Picture &pic,DESKTOP_WALLPAPER_POSITION mode)
    {
        RECT area=mode==DWPOS_SPAN?view.desktop:view.monitor;
        const double aw=widthOf(area),ah=heightOf(area);
        w=pic.width;h=pic.height;tile=mode==DWPOS_TILE;
        if(mode==DWPOS_STRETCH){w=aw;h=ah;}
        if(mode==DWPOS_FILL || mode==DWPOS_FIT || mode==DWPOS_SPAN){
            double scale=mode==DWPOS_FIT?std::min(aw/w,ah/h):std::max(aw/w,ah/h);
            w*=scale;h*=scale;
        }
        x=area.left+(tile?0:(aw-w)/2);y=area.top+(tile?0:(ah-h)/2);
    }
    DWORD at(const Image &image,double px,double py,DWORD bg)const
    {
        double u=(px-x)/w,v=(py-y)/h;
        if(tile){u-=std::floor(u);v-=std::floor(v);}
        else if(u<0 || v<0 || u>=1 || v>=1)return bg;
        DWORD color=image.pixels[std::min(image.height-1,UINT(v*image.height))*image.width+
                                 std::min(image.width-1,UINT(u*image.width))];
        unsigned transparent=255-(color>>24);
        if(!transparent)return color;
        DWORD result=0xff000000;
        for(int bit:{0,8,16})result|=(((color>>bit)&255)+(((bg>>bit)&255)*transparent+127)/255)<<bit;
        return result;
    }
};

inline void smooth(Image &image)
{
    // Three separable box passes approximate a Gaussian at the reduced resolution.
    const int w=int(image.width),h=int(image.height),radius=2;
    std::vector<DWORD> scratch(image.pixels.size());
    for(int pass=0;pass<6;pass++){
        bool horizontal=(pass%2)==0;
        auto &src=horizontal?image.pixels:scratch,&dst=horizontal?scratch:image.pixels;
        int length=horizontal?w:h,lines=horizontal?h:w;
        int step=horizontal?1:w;
        for(int i=0;i<lines;i++){
            int origin=horizontal?i*w:i;
            auto pixel=[&](int at){return src[origin+std::clamp(at,0,length-1)*step];};
            unsigned b=0,g=0,r=0;
            auto add=[&](DWORD c){b+=c&255;g+=(c>>8)&255;r+=(c>>16)&255;};
            auto remove=[&](DWORD c){b-=c&255;g-=(c>>8)&255;r-=(c>>16)&255;};
            for(int k=-radius;k<=radius;k++)add(pixel(k));
            for(int j=0;j<length;j++){
                dst[origin+j*step]=0xff000000|((r+2)/5<<16)|((g+2)/5<<8)|((b+2)/5);
                remove(pixel(j-radius));add(pixel(j+radius+1));
            }
        }
    }
}

struct ForeignSurface { RECT monitor;DWORD shellPid;HWND found=nullptr; };
inline BOOL CALLBACK foreignChild(HWND w,LPARAM param)
{
    auto &scan=*reinterpret_cast<ForeignSurface*>(param);
    DWORD pid=0;GetWindowThreadProcessId(w,&pid);
    if(pid==scan.shellPid || pid==GetCurrentProcessId() || !IsWindowVisible(w))return TRUE;
    RECT r{},overlap{};
    if(GetWindowRect(w,&r) && IntersectRect(&overlap,&r,&scan.monitor) &&
       widthOf(overlap)>=widthOf(scan.monitor)*.9 && heightOf(overlap)>=heightOf(scan.monitor)*.9){
        scan.found=w;return FALSE;
    }
    return TRUE;
}
inline BOOL CALLBACK wallpaperHost(HWND w,LPARAM param)
{
    auto cls=classname(w);
    if(cls==L"WorkerW" || cls==L"Progman")EnumChildWindows(w,foreignChild,param);
    return !reinterpret_cast<ForeignSurface*>(param)->found;
}
inline std::shared_ptr<Image> load(const View &view,HWND *liveHost=nullptr)
{
    ForeignSurface scan{view.monitor,0};
    GetWindowThreadProcessId(GetShellWindow(),&scan.shellPid);EnumWindows(wallpaperHost,(LPARAM)&scan);
    if(scan.found){
        if(liveHost)*liveHost=scan.found;
        return {}; // A live wallpaper host supersedes the registered static picture.
    }
    ComPtr<IDesktopWallpaper> shell;
    if(FAILED(CoCreateInstance(CLSID_DesktopWallpaper,nullptr,CLSCTX_ALL,IID_PPV_ARGS(&shell))))return {};
    DESKTOP_WALLPAPER_POSITION mode;COLORREF color;UINT count=0;
    if(FAILED(shell->GetPosition(&mode)) || FAILED(shell->GetBackgroundColor(&color)) ||
       FAILED(shell->GetMonitorDevicePathCount(&count)))return {};
    Picture photo;
    bool loaded=false;
    for(UINT i=0;i<count && !loaded;i++){
        PWSTR monitor=nullptr,file=nullptr;RECT area{};
        if(SUCCEEDED(shell->GetMonitorDevicePathAt(i,&monitor)) && monitor &&
           SUCCEEDED(shell->GetMonitorRECT(monitor,&area)) && EqualRect(&area,&view.monitor) &&
           SUCCEEDED(shell->GetWallpaper(monitor,&file)) && file && *file)
            loaded=decode(file,photo);
        CoTaskMemFree(monitor);CoTaskMemFree(file);
    }
    if(!loaded || IsRectEmpty(&view.monitor))return {};
    const int w=widthOf(view.monitor),h=heightOf(view.monitor);
    double stride=std::max({4.*view.dpi/96.,w/1536.,h/1536.});
    auto result=std::make_shared<Image>();
    result->width=UINT(std::ceil(w/stride));result->height=UINT(std::ceil(h/stride));
    result->pixels.resize(size_t(result->width)*result->height);
    Placement pos(view,photo,mode);
    DWORD bg=0xff000000|DWORD(GetRValue(color)<<16)|DWORD(GetGValue(color)<<8)|GetBValue(color);
    for(UINT y=0;y<result->height;y++)for(UINT x=0;x<result->width;x++)
        result->pixels[y*result->width+x]=pos.at(photo.reduced,view.monitor.left+(x+.5)*w/result->width,
                                                view.monitor.top+(y+.5)*h/result->height,bg);
    smooth(*result);
    return result;
}

class Cache {
    struct State {
        std::mutex mutex;
        std::map<std::wstring,std::shared_ptr<Image>> images;
        std::map<std::wstring,HWND> liveHosts;
        uint64_t version=0;
    };
    std::shared_ptr<State> state=std::make_shared<State>();
    struct Job {std::shared_ptr<State> state;std::wstring device;View view;uint64_t version;HWND notify;};
    static void CALLBACK work(PTP_CALLBACK_INSTANCE,void *arg){
        std::unique_ptr<Job> job(static_cast<Job*>(arg));
        {
            std::lock_guard<std::mutex> lock(job->state->mutex);
            if(job->state->version!=job->version)return;
        }
        HRESULT hr=CoInitializeEx(nullptr,COINIT_MULTITHREADED);
        std::shared_ptr<Image> image;
        HWND host=nullptr;
        if(SUCCEEDED(hr)){
            try{image=load(job->view,&host);}catch(const std::bad_alloc&){}
            CoUninitialize();
        }
        std::lock_guard<std::mutex> lock(job->state->mutex);
        if(job->state->version!=job->version)return;
        job->state->images[job->device]=image;
        if(host)job->state->liveHosts[job->device]=host;
        if(image)PostMessageW(job->notify,readyMessage,0,0);
    }
public:
    uint64_t version=0;
    bool requested=false;
    bool changedHost(HWND window,DWORD event,const std::vector<Display> &displays){
        if(!requested || (event!=EVENT_OBJECT_DESTROY && event!=EVENT_OBJECT_HIDE &&
                          event!=EVENT_OBJECT_SHOW && event!=EVENT_OBJECT_LOCATIONCHANGE))return false;
        const bool removing=event==EVENT_OBJECT_HIDE || event==EVENT_OBJECT_DESTROY;
        if(!removing){
            HWND root=GetAncestor(window,GA_ROOT);
            if(root==window || !root)return false;
            auto cls=classname(root);
            if(cls!=L"WorkerW" && cls!=L"Progman")return false;
        }
        std::lock_guard<std::mutex> lock(state->mutex);
        DWORD shellPid=0;
        if(!removing)GetWindowThreadProcessId(GetShellWindow(),&shellPid);
        for(auto &d:displays){
            auto old=state->liveHosts.find(d.name);
            bool was=old!=state->liveHosts.end() && old->second==window;
            ForeignSurface scan{d.monitor,shellPid};
            if(!removing)foreignChild(window,reinterpret_cast<LPARAM>(&scan));
            if(was!=(scan.found!=nullptr))return true;
        }
        return false;
    }
    void clear(){
        std::lock_guard<std::mutex> lock(state->mutex);
        requested=false;state->version=++version;state->images.clear();state->liveHosts.clear();
    }
    std::shared_ptr<Image> get(const Display &d,RECT desktop,HWND notify){
        std::lock_guard<std::mutex> lock(state->mutex);
        requested=true;
        auto [entry,inserted]=state->images.try_emplace(d.name);
        if(inserted){
            auto job=std::make_unique<Job>(Job{state,d.name,{d.monitor,desktop,d.dpi},version,notify});
            if(TrySubmitThreadpoolCallback(work,job.get(),nullptr))job.release();
            else state->images.erase(entry);
            return {};
        }
        return entry->second;
    }
};
}
