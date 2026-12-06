#pragma once
#include <tlhelp32.h>
#include <functional>

// Windows 11 keeps a snapshot of every notification icon it has shown under
// HKCU\Control Panel\NotifyIconSettings: the owning executable, a PNG of the
// icon and whether the user keeps it on the taskbar (IsPromoted). The tray
// widget shows the promoted icons whose executable is running.
struct TrayIcon
{
    std::wstring path, tip;
    TaskPixels pixels;
    // From the live feed (tray_feed.hpp): the app's own callback window and message. Zero without it.
    DWORD liveWindow = 0;
    UINT liveId = 0, liveCallback = 0, liveVersion = 0;
};

// One row: a leading overflow arrow (only when the overflow has icons, as on the Windows
// taskbar) followed by square icon cells.
struct TrayRow
{
    float icon = 0, cell = 0, left = 0, inset = 0;
    int shown = 0;
    bool arrow = true;
    TrayRow(float width, float height, int count, bool withArrow = true) : arrow(withArrow)
    {
        icon = std::min(std::clamp(std::round(height * .44f), 14.f, 24.f), std::max(1.f, height - 4));
        cell = std::round(icon * 1.6f);
        inset = std::min(6.f, std::max(0.f, width * .08f));
        int room = std::max(0, int((width - 2 * inset + .01f) / cell) - (arrow ? 1 : 0));
        shown = std::min(count, room);
        left = std::max(inset, std::floor((width - cell * (shown + (arrow ? 1 : 0))) / 2));
    }
    // Left edge of cell i, where cell 0 is the arrow and cells 1.. are icons.
    float x(int i) const { return left + (i - (arrow ? 0 : 1)) * cell; }
    static int width(float height, int count, bool withArrow = true)
    {
        TrayRow row(0, height, 0);
        return int(std::ceil(row.cell * (count + (withArrow ? 1 : 0)) + 12));
    }
};

inline std::wstring trayLower(std::wstring text)
{
    for (auto &c : text) c = wchar_t(std::towlower(c));
    return text;
}

inline std::wstring trayBaseName(const std::wstring &path)
{
    auto slash = path.find_last_of(L"\\/");
    return trayLower(slash == std::wstring::npos ? path : path.substr(slash + 1));
}

// Paths under a known folder start with the folder's GUID, such as
// {6D809377-6AF0-444B-8957-A3773F02200E}\App\app.exe for Program Files.
inline std::wstring trayExecutablePath(std::wstring raw)
{
    if (raw.size() > 38 && raw[0] == L'{' && raw[37] == L'}')
    {
        GUID id{};
        if (SUCCEEDED(CLSIDFromString(raw.substr(0, 38).c_str(), &id)))
        {
            PWSTR folder = nullptr;
            if (SUCCEEDED(SHGetKnownFolderPath(id, KF_FLAG_DONT_VERIFY, nullptr, &folder)) && folder)
                raw = std::wstring(folder) + raw.substr(38);
            CoTaskMemFree(folder);
        }
    }
    return raw;
}

inline TaskPixels decodeTrayIcon(const std::vector<BYTE> &png, int size)
{
    if (png.empty()) return {};
    IWICImagingFactory *factory = nullptr;
    if (FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&factory))))
        return {};
    IWICStream *stream = nullptr;
    IWICBitmapDecoder *decoder = nullptr;
    IWICBitmapFrameDecode *frame = nullptr;
    IWICBitmapSource *premultiplied = nullptr;
    TaskPixels pixels;
    if (SUCCEEDED(factory->CreateStream(&stream)) &&
        SUCCEEDED(stream->InitializeFromMemory(const_cast<BYTE *>(png.data()), DWORD(png.size()))) &&
        SUCCEEDED(factory->CreateDecoderFromStream(stream, nullptr, WICDecodeMetadataCacheOnLoad, &decoder)) &&
        SUCCEEDED(decoder->GetFrame(0, &frame)) &&
        // Premultiply before resampling so transparent RGB cannot bleed into the edge.
        SUCCEEDED(WICConvertBitmapSource(GUID_WICPixelFormat32bppPBGRA, frame, &premultiplied)))
        pixels = taskIconPixels(factory, premultiplied, size);
    release(premultiplied);
    release(frame);
    release(decoder);
    release(stream);
    release(factory);
    return pixels;
}

class TrayIconSource
{
    struct Cached
    {
        std::vector<BYTE> png;
        int size = 0;
        TaskPixels pixels;
    };
    std::map<std::wstring, Cached> cache;

    static std::wstring text(HKEY key, LPCWSTR name)
    {
        DWORD bytes = 0;
        if (RegGetValueW(key, nullptr, name, RRF_RT_REG_SZ, nullptr, nullptr, &bytes) != ERROR_SUCCESS || bytes < 2)
            return {};
        std::wstring value(bytes / sizeof(wchar_t), L'\0');
        if (RegGetValueW(key, nullptr, name, RRF_RT_REG_SZ, nullptr, value.data(), &bytes) != ERROR_SUCCESS)
            return {};
        value.resize(wcslen(value.c_str()));
        return value;
    }
  public:
    static std::set<std::wstring> runningExecutables()
    {
        std::set<std::wstring> names;
        HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
        if (snapshot == INVALID_HANDLE_VALUE) return names;
        PROCESSENTRY32W entry{sizeof(entry)};
        for (BOOL more = Process32FirstW(snapshot, &entry); more; more = Process32NextW(snapshot, &entry))
            names.insert(trayLower(entry.szExeFile));
        CloseHandle(snapshot);
        return names;
    }

  public:
    std::vector<TrayIcon> icons;
    // Running apps whose icons sit in the overflow; with none, the bar hides its arrow.
    int overflowCount = 0;
    // tray.json beside the profile: icons dragged onto the bar ("shown") or into the overflow ("hidden"),
    // by lower-case executable name. They take precedence over Windows' own IsPromoted setting.
    std::wstring overridesPath;
    // Live icons and tooltips from Explorer (tray_feed.hpp) replace the registry's one-time snapshot.
    std::function<bool(const std::wstring &path,int size,TrayIcon &out)> live;
    // tray.json also keeps the order icons were dragged into ("order"), shared by the bar and the overflow.
    static void readOverrides(const std::wstring &file,std::set<std::wstring> &shown,std::set<std::wstring> &hidden,
                              std::vector<std::wstring> *order=nullptr)
    {
        std::string text;
        if(file.empty() || !readBytes(file,text,256*1024))return;
        try{
            auto doc=json::parse(text);
            for(auto &v:doc.get("shown").array)if(v.kind==json::Value::String)shown.insert(trayLower(wide(v.string)));
            for(auto &v:doc.get("hidden").array)if(v.kind==json::Value::String)hidden.insert(trayLower(wide(v.string)));
            if(order)for(auto &v:doc.get("order").array)
                if(v.kind==json::Value::String && std::find(order->begin(),order->end(),trayLower(wide(v.string)))==order->end())
                    order->push_back(trayLower(wide(v.string)));
        }catch(const std::exception &){}
    }
    static bool writeOverrides(const std::wstring &file,const std::set<std::wstring> &shown,const std::set<std::wstring> &hidden,
                               const std::vector<std::wstring> &order)
    {
        json::Value doc,shownList,hiddenList,orderList;
        shownList.kind=hiddenList.kind=orderList.kind=json::Value::Array;
        for(auto &name:shown)shownList.array.push_back(utf8(name));
        for(auto &name:hidden)hiddenList.array.push_back(utf8(name));
        for(auto &name:order)orderList.array.push_back(utf8(name));
        doc["shown"]=shownList;doc["hidden"]=hiddenList;doc["order"]=orderList;
        return writeAtomic(file,json::dump(doc));
    }
    // Moves an app between the bar and the overflow. Returns false if the file could not be written.
    static bool writeOverride(const std::wstring &file,const std::wstring &path,bool show)
    {
        std::set<std::wstring> shown,hidden;std::vector<std::wstring> order;
        readOverrides(file,shown,hidden,&order);
        const auto base=trayBaseName(path);
        if(base.empty())return false;
        shown.erase(base);hidden.erase(base);
        (show?shown:hidden).insert(base);
        return writeOverrides(file,shown,hidden,order);
    }
    // Places an app's icon just before another one (the current icon order completes the list).
    static bool writeOrder(const std::wstring &file,const std::vector<std::wstring> &current,const std::wstring &moved,const std::wstring &before)
    {
        std::set<std::wstring> shown,hidden;std::vector<std::wstring> order;
        readOverrides(file,shown,hidden,&order);
        for(auto &name:current)if(std::find(order.begin(),order.end(),name)==order.end())order.push_back(name);
        const auto item=trayBaseName(moved),target=trayBaseName(before);
        if(item.empty() || item==target)return false;
        order.erase(std::remove(order.begin(),order.end(),item),order.end());
        auto at=std::find(order.begin(),order.end(),target);
        order.insert(at,item);
        return writeOverrides(file,shown,hidden,order);
    }

    static bool sameFolderAsThisProgram(const std::wstring &path)
    {
        wchar_t self[MAX_PATH]{};
        if (!GetModuleFileNameW(nullptr, self, MAX_PATH)) return false;
        std::wstring mine = self, other = path;
        auto cut = [](std::wstring &p) { auto at = p.find_last_of(L"\\/"); p = at == std::wstring::npos ? L"" : p.substr(0, at); };
        cut(mine); cut(other);
        return !mine.empty() && _wcsicmp(mine.c_str(), other.c_str()) == 0;
    }
    // Returns true when the visible set or any icon image changed.
    bool refresh(int pixels)
    {
        std::vector<TrayIcon> next;
        std::set<std::wstring> shown,hidden;std::vector<std::wstring> order;
        readOverrides(overridesPath,shown,hidden,&order);
        int overflow=0;
        HKEY root = nullptr;
        if (RegOpenKeyExW(HKEY_CURRENT_USER, L"Control Panel\\NotifyIconSettings", 0, KEY_READ, &root) == ERROR_SUCCESS)
        {
            auto running = runningExecutables();
            std::set<std::wstring> seen,overflowSeen;
            wchar_t name[256];
            for (DWORD i = 0;; ++i)
            {
                DWORD length = DWORD(std::size(name));
                LONG status = RegEnumKeyExW(root, i, name, &length, nullptr, nullptr, nullptr, nullptr);
                if (status == ERROR_NO_MORE_ITEMS) break;
                if (status != ERROR_SUCCESS) continue;
                HKEY item = nullptr;
                if (RegOpenKeyExW(root, name, 0, KEY_READ, &item) != ERROR_SUCCESS) continue;
                DWORD promoted = 0, size = sizeof(promoted);
                RegGetValueW(item, nullptr, L"IsPromoted", RRF_RT_REG_DWORD, nullptr, &promoted, &size);
                auto path = trayExecutablePath(text(item, L"ExecutablePath"));
                auto base = trayBaseName(path);
                // Desktop Studio's editor and renderer hand one notification icon back and forth,
                // but Windows remembers both executables. Show them as the single app they are.
                if (base == L"studio.exe" && sameFolderAsThisProgram(path)) base = L"runtime.exe";
                // Explorer is always running, so its entries cannot tell whether an icon is present.
                const bool onBar=shown.count(base) || (promoted && !hidden.count(base));
                if(!onBar && !base.empty() && base!=L"explorer.exe" && running.count(base))overflowSeen.insert(base);
                if (onBar && !base.empty() && base != L"explorer.exe" && running.count(base) && seen.insert(base).second)
                {
                    std::vector<BYTE> png;
                    DWORD bytes = 0;
                    if (RegGetValueW(item, nullptr, L"IconSnapshot", RRF_RT_REG_BINARY, nullptr, nullptr, &bytes) == ERROR_SUCCESS &&
                        bytes > 0 && bytes < (1u << 20))
                    {
                        png.resize(bytes);
                        if (RegGetValueW(item, nullptr, L"IconSnapshot", RRF_RT_REG_BINARY, nullptr, png.data(), &bytes) != ERROR_SUCCESS)
                            png.clear();
                        else
                            png.resize(bytes);
                    }
                    auto &cached = cache[base];
                    if (cached.png != png || cached.size != pixels)
                    {
                        cached.png = std::move(png);
                        cached.size = pixels;
                        cached.pixels = decodeTrayIcon(cached.png, pixels);
                    }
                    TrayIcon icon{path, text(item, L"InitialTooltip"), cached.pixels};
                    // The snapshot is only a fallback: Windows writes it once and never updates it.
                    if (live) live(path, pixels, icon);
                    if (icon.pixels) next.push_back(icon);
                }
                RegCloseKey(item);
            }
            RegCloseKey(root);
            // An app counts once, and not at all when one of its icons is already on the bar.
            for(auto &base:seen)overflowSeen.erase(base);
            overflow=int(overflowSeen.size());
        }
        // Icons the user arranged come first in their order; the rest keep Windows' order.
        auto rank=[&](const TrayIcon &icon){
            auto at=std::find(order.begin(),order.end(),trayBaseName(icon.path));
            return at==order.end()?order.size():size_t(at-order.begin());
        };
        std::stable_sort(next.begin(),next.end(),[&](const TrayIcon &a,const TrayIcon &b){return rank(a)<rank(b);});
        bool changed = next.size() != icons.size() || (overflow > 0) != (overflowCount > 0);
        for (size_t i = 0; !changed && i < next.size(); ++i)
            changed = next[i].pixels != icons[i].pixels || _wcsicmp(next[i].path.c_str(), icons[i].path.c_str()) != 0 ||
                      next[i].tip != icons[i].tip || next[i].liveCallback != icons[i].liveCallback || next[i].liveWindow != icons[i].liveWindow;
        icons = std::move(next);
        overflowCount = overflow;
        return changed;
    }
};
