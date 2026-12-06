#pragma once
#include <appmodel.h>
#include <propkey.h>
#include <propsys.h>
#include <wincodec.h>
#include <deque>
#include <mutex>

// Must not share a value with the runtime's other control messages: WM_APP+8 is Studio's
// PreviewTaskGroups request, which swallowed this notification so freshly read app icons
// were only painted after the next window-list change.
constexpr UINT TaskIconsReady=WM_APP+140;
struct TaskIconPixels
{
    int size=0;
    std::vector<uint32_t> bgra;
};
using TaskPixels=std::shared_ptr<const TaskIconPixels>;

inline HBITMAP taskMenuBitmap(const TaskIconPixels &icon)
{
    BITMAPINFO desc{};
    desc.bmiHeader.biSize=sizeof(BITMAPINFOHEADER);
    desc.bmiHeader.biWidth=icon.size;desc.bmiHeader.biHeight=-icon.size;
    desc.bmiHeader.biPlanes=1;desc.bmiHeader.biBitCount=32;
    void *bits=nullptr;
    HBITMAP bmp=CreateDIBSection(nullptr,&desc,DIB_RGB_COLORS,&bits,nullptr,0);
    if(bmp)std::memcpy(bits,icon.bgra.data(),icon.bgra.size()*sizeof(uint32_t));
    return bmp;
}

// WM_GETICON, executable resources, and the shell image factory run on a worker.
// Both the Direct2D dock and the window menu share the immutable premultiplied pixels.
inline TaskPixels taskIconPixels(IWICImagingFactory *factory,IWICBitmapSource *image,int size)
{
    if(!image)return {};
    IWICFormatConverter *convert=nullptr;
    IWICBitmapScaler *scale=nullptr;
    TaskPixels result;
    if(SUCCEEDED(factory->CreateBitmapScaler(&scale)) &&
       SUCCEEDED(scale->Initialize(image,size,size,WICBitmapInterpolationModeFant)) &&
       SUCCEEDED(factory->CreateFormatConverter(&convert)) &&
       SUCCEEDED(convert->Initialize(scale,GUID_WICPixelFormat32bppPBGRA,WICBitmapDitherTypeNone,nullptr,0,WICBitmapPaletteTypeCustom))){
        auto pixels=std::make_shared<TaskIconPixels>();
        pixels->size=size;pixels->bgra.resize(size*size);
        if(SUCCEEDED(convert->CopyPixels(nullptr,size*4,size*size*4,reinterpret_cast<BYTE *>(pixels->bgra.data()))) &&
           std::any_of(pixels->bgra.begin(),pixels->bgra.end(),[](uint32_t p){return (p>>24)!=0;}))result=pixels;
    }
    release(convert);release(scale);
    return result;
}

template<class GetImage>
inline TaskPixels shellTaskArtwork(IWICImagingFactory *factory,int size,GetImage getImage)
{
    // AppsFolder can bake a Windows tile color into the icon. Its logo thumbnail
    // retains straight alpha, including partial coverage on antialiased edges.
    for(auto kind:{SIIGBF_THUMBNAILONLY,SIIGBF_ICONONLY}){
        HBITMAP bitmap=nullptr;
        TaskPixels pixels;
        if(SUCCEEDED(getImage(kind,&bitmap)) && bitmap){
            IWICBitmap *image=nullptr;
            auto alpha=kind==SIIGBF_THUMBNAILONLY?WICBitmapUseAlpha:WICBitmapUsePremultipliedAlpha;
            if(SUCCEEDED(factory->CreateBitmapFromHBITMAP(bitmap,nullptr,alpha,&image))){
                if(kind==SIIGBF_THUMBNAILONLY){
                    // Premultiply before resampling so transparent RGB cannot bleed into the edge.
                    IWICBitmapSource *premultiplied=nullptr;
                    if(SUCCEEDED(WICConvertBitmapSource(GUID_WICPixelFormat32bppPBGRA,image,&premultiplied)))
                        pixels=taskIconPixels(factory,premultiplied,size);
                    release(premultiplied);
                }else pixels=taskIconPixels(factory,image,size);
            }
            release(image);
        }
        if(bitmap)DeleteObject(bitmap);
        if(pixels)return pixels;
    }
    return {};
}

inline TaskPixels packagedTaskIcon(IWICImagingFactory *factory,HWND window,int size)
{
    if(!window)return nullptr;
    std::wstring appId;
    IPropertyStore *properties=nullptr;
    if(SUCCEEDED(SHGetPropertyStoreForWindow(window,IID_PPV_ARGS(&properties)))){
        PROPVARIANT id{};
        if(SUCCEEDED(properties->GetValue(PKEY_AppUserModel_ID,&id)) && id.vt==VT_LPWSTR && id.pwszVal)
            appId=id.pwszVal;
        PropVariantClear(&id);properties->Release();
    }
    if(appId.empty()){
        DWORD pid=0;GetWindowThreadProcessId(window,&pid);
        HANDLE process=OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION,FALSE,pid);
        if(process){
            wchar_t id[256];UINT32 length=std::size(id);
            if(GetApplicationUserModelId(process,&length,id)==ERROR_SUCCESS)appId=id;
            CloseHandle(process);
        }
    }
    if(appId.empty() || appId.size()>256 || appId.find_first_of(L"\\/:")!=std::wstring::npos)return nullptr;
    IShellItemImageFactory *images=nullptr;
    TaskPixels pixels;
    if(SUCCEEDED(SHCreateItemFromParsingName((L"shell:AppsFolder\\"+appId).c_str(),nullptr,IID_PPV_ARGS(&images)))){
        pixels=shellTaskArtwork(factory,size,[&](SIIGBF kind,HBITMAP *bitmap){
            return images->GetImage({size,size},kind,bitmap);
        });
        images->Release();
    }
    return pixels;
}

inline TaskPixels readTaskIcon(const Task &task,int size,UINT dpi)
{
    IWICImagingFactory *factory=nullptr;
    if(FAILED(CoCreateInstance(CLSID_WICImagingFactory,nullptr,CLSCTX_INPROC_SERVER,IID_PPV_ARGS(&factory))))return {};
    TaskPixels pixels;
    auto useIcon=[&](HICON icon){
        if(!icon)return;
        IWICBitmap *image=nullptr;
        if(SUCCEEDED(factory->CreateBitmapFromHICON(icon,&image)))pixels=taskIconPixels(factory,image,size);
        release(image);DestroyIcon(icon);
    };
    DWORD currentPid=0;
    if(task.handle && GetWindowThreadProcessId(task.handle,&currentPid) &&
       (!task.processId || currentPid==task.processId)){
        for(WPARAM kind:{size<=20?ICON_SMALL:ICON_BIG,size<=20?ICON_BIG:ICON_SMALL}){
            DWORD_PTR result=0;
            if(!SendMessageTimeoutW(task.handle,WM_GETICON,kind,dpi,SMTO_ABORTIFHUNG|SMTO_BLOCK,70,&result))break;
            if(result)useIcon(CopyIcon(reinterpret_cast<HICON>(result)));
            if(pixels)break;
        }
        if(!pixels)pixels=packagedTaskIcon(factory,task.handle,size);
        if(!pixels){
            auto cls=reinterpret_cast<HICON>(GetClassLongPtrW(task.handle,size<=20?GCLP_HICONSM:GCLP_HICON));
            if(cls)useIcon(CopyIcon(cls));
        }
    }
    if(!pixels && task.path.size()>4 && task.path[1]==L':' &&
        _wcsicmp(task.path.c_str()+task.path.size()-4,L".exe")==0){
        HICON executable=nullptr;
        PrivateExtractIconsW(task.path.c_str(),0,size,size,&executable,nullptr,1,0);
        useIcon(executable);
    }
    release(factory);
    return pixels;
}

class TaskIconCache
{
    struct Key{
        HWND window;
        std::wstring path;
        int size;
        UINT dpi;
        DWORD processId;
        uint64_t processStart;
        bool operator<(const Key &other)const{
            if(window!=other.window)return std::less<HWND>{}(window,other.window);
            if(processId!=other.processId)return processId<other.processId;
            if(processStart!=other.processStart)return processStart<other.processStart;
            if(size!=other.size)return size<other.size;
            if(dpi!=other.dpi)return dpi<other.dpi;
            return _wcsicmp(path.c_str(),other.path.c_str())<0;
        }
    };
    struct Entry{TaskPixels pixels;unsigned long long used;bool pending;};
    struct State{
        std::mutex mutex;
        std::map<Key,Entry> entries;
        std::deque<Key> work;
        HWND notify=nullptr;
        bool busy=false,posted=false,closed=false;
        unsigned long long used=0;
    };
    std::shared_ptr<State> state=std::make_shared<State>();
    static void CALLBACK drain(PTP_CALLBACK_INSTANCE,void *argument)
    {
        std::unique_ptr<std::shared_ptr<State>> owner(static_cast<std::shared_ptr<State>*>(argument));
        auto &s=**owner;
        HRESULT com=CoInitializeEx(nullptr,COINIT_APARTMENTTHREADED);
        for(;;){
            Key key;
            {
                std::lock_guard<std::mutex> guard(s.mutex);
                if(s.work.empty() || s.closed){s.busy=false;break;}
                key=std::move(s.work.front());s.work.pop_front();
            }
            TaskPixels pixels;
            if(SUCCEEDED(com) || com==RPC_E_CHANGED_MODE)
                pixels=readTaskIcon({key.window,nullptr,L"",key.path,false,key.processId,key.processStart},key.size,key.dpi);
            std::lock_guard<std::mutex> guard(s.mutex);
            auto it=s.entries.find(key);
            if(it==s.entries.end() || s.closed)continue;
            it->second.pending=false;it->second.pixels=pixels;
            if(pixels && s.notify && !s.posted)s.posted=PostMessageW(s.notify,TaskIconsReady,0,0)!=FALSE;
        }
        if(SUCCEEDED(com))CoUninitialize();
    }
public:
    void destination(HWND window){std::lock_guard<std::mutex> lock(state->mutex);state->notify=window;}
    void acknowledge(){std::lock_guard<std::mutex> lock(state->mutex);state->posted=false;}
    void close(){
        std::lock_guard<std::mutex> lock(state->mutex);
        state->closed=true;state->notify=nullptr;state->entries.clear();state->work.clear();
    }
    TaskPixels get(const Task &task,int physicalSize,UINT dpi=96){
        if(!task.handle && (task.path.size()<3 || task.path[1]!=L':'))return {};
        Key key{task.handle,task.path,std::clamp(physicalSize,8,128),dpi,task.processId,task.processStart};
        auto &s=*state;
        std::lock_guard<std::mutex> lock(s.mutex);
        if(s.closed)return {};
        auto found=s.entries.find(key);
        if(found!=s.entries.end()){found->second.used=++s.used;return found->second.pixels;}
        if(s.entries.size()>=192){
            auto oldest=s.entries.end();
            for(auto it=s.entries.begin();it!=s.entries.end();++it)
                if(!it->second.pending && (oldest==s.entries.end() || it->second.used<oldest->second.used))oldest=it;
            if(oldest==s.entries.end())return {};
            s.entries.erase(oldest);
        }
        s.entries.emplace(key,Entry{{},++s.used,true});s.work.push_back(key);
        if(!s.busy){
            auto job=std::make_unique<std::shared_ptr<State>>(state);
            if(TrySubmitThreadpoolCallback(drain,job.get(),nullptr)){s.busy=true;job.release();}
            else{s.entries.erase(key);s.work.pop_back();}
        }
        return {};
    }
};

// D2D bitmaps belong to one render target. Weak pixel identities avoid retaining
// icons after eviction from the CPU cache.
class TaskTileBitmaps
{
    std::map<std::weak_ptr<const TaskIconPixels>,ID2D1Bitmap*,std::owner_less<std::weak_ptr<const TaskIconPixels>>> images;
public:
    ~TaskTileBitmaps(){clear();}
    void clear(){for(auto &entry:images)release(entry.second);images.clear();}
    ID2D1Bitmap *get(ID2D1RenderTarget *target,const TaskPixels &pixels){
        if(!pixels)return nullptr;
        auto found=images.find(pixels);
        if(found!=images.end())return found->second;
        for(auto it=images.begin();it!=images.end();){
            if(it->first.expired()){release(it->second);it=images.erase(it);}else ++it;
        }
        ID2D1Bitmap *bitmap=nullptr;
        auto props=D2D1::BitmapProperties(D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM,D2D1_ALPHA_MODE_PREMULTIPLIED));
        if(FAILED(target->CreateBitmap(D2D1::SizeU(pixels->size,pixels->size),pixels->bgra.data(),pixels->size*4,props,&bitmap)))return nullptr;
        images.emplace(pixels,bitmap);
        return bitmap;
    }
};
