#pragma once

// Runtime and WPF use the same compositor implementation. The fallback when
// the system cannot supply a backdrop is the normal transparent widget tint.
class HostBackdrop {
    struct Api {
        using Update=BOOL(WINAPI*)(void**,HWND,HRGN);
        using Close=void(WINAPI*)(void**);
        Update update=nullptr;
        Close close=nullptr;
        Api(){
            const auto dll=LoadLibraryExW(L"StudioBackdrop.dll",nullptr,
                                          LOAD_LIBRARY_SEARCH_APPLICATION_DIR|LOAD_LIBRARY_SEARCH_SYSTEM32);
            if(!dll)return;
            update=reinterpret_cast<Update>(GetProcAddress(dll,"StudioBackdropUpdate"));
            close=reinterpret_cast<Close>(GetProcAddress(dll,"StudioBackdropClose"));
        }
    };
    static const Api &api(){static Api instance;return instance;}
    void *state=nullptr;
public:
    HostBackdrop()=default;
    HostBackdrop(const HostBackdrop&)=delete;
    HostBackdrop& operator=(const HostBackdrop&)=delete;
    ~HostBackdrop(){close();}
    bool update(HWND window,HRGN region){
        const auto &brush=api();
        return brush.update && brush.close && brush.update(&state,window,region);
    }
    void close(){if(state)api().close(&state);}
};
