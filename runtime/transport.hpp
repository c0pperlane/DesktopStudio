#pragma once
#include "layout.hpp"
struct DirectoryWatch
{
    HANDLE dir = INVALID_HANDLE_VALUE, event = nullptr;
    OVERLAPPED ov{};
    std::array<DWORD, 8192> buffer{};
    bool armed = false;
    std::wstring path; // The folder last passed to start(), so a failed re-arm can reopen it.
    ~DirectoryWatch()
    {
        close();
    }
    void close()
    {
        if (dir != INVALID_HANDLE_VALUE)
        {
            if (armed)
            {
                CancelIoEx(dir, &ov);
                DWORD count;
                GetOverlappedResult(dir, &ov, &count, TRUE);
            }
            CloseHandle(dir);
            dir = INVALID_HANDLE_VALUE;
        }
        if (event)
        {
            CloseHandle(event);
            event = nullptr;
        }
        armed = false;
    }
    // Returns whether the watch is armed.
    bool start(const std::wstring &folder)
    {
        close();
        path = folder;
        dir = CreateFileW(folder.c_str(), FILE_LIST_DIRECTORY,
                          FILE_SHARE_WRITE | FILE_SHARE_READ | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING,
                          FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OVERLAPPED, nullptr);
        if (dir == INVALID_HANDLE_VALUE)
            return false;
        event = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        arm();
        return armed;
    }
    // Reopen the folder (it may have been deleted and recreated). Returns whether it is armed again.
    bool restart()
    {
        if (path.empty())
            return false;
        const std::wstring folder = path;
        return start(folder);
    }
    void arm()
    {
        if (!event || dir == INVALID_HANDLE_VALUE)
            return;
        ResetEvent(event);
        ov = {};
        ov.hEvent = event;
        armed = ReadDirectoryChangesW(dir, buffer.data(), DWORD(sizeof(buffer)), FALSE,
                                      FILE_NOTIFY_CHANGE_LAST_WRITE | FILE_NOTIFY_CHANGE_FILE_NAME, nullptr,
                                      &ov, nullptr) != FALSE;
    }
    std::set<std::wstring> changes()
    {
        std::set<std::wstring> result;
        DWORD bytes = 0;
        if (GetOverlappedResult(dir, &ov, &bytes, FALSE))
        {
            if (!bytes)
                result.insert(L"*");
            for (DWORD off = 0; off < bytes;)
            {
                auto p = (FILE_NOTIFY_INFORMATION *)((BYTE *)buffer.data() + off);
                result.insert(std::wstring(p->FileName, p->FileNameLength / sizeof(wchar_t)));
                if (!p->NextEntryOffset)
                    break;
                off += p->NextEntryOffset;
            }
        }
        else if (GetLastError() == ERROR_IO_INCOMPLETE)
            return result; // Still pending: keep the outstanding request.
        else
            result.insert(L"*"); // The change list was lost: treat every file as changed.
        armed = false;
        arm();
        // The folder handle can go bad (folder deleted or recreated): reopen it once right away.
        if (!armed)
            restart();
        return result;
    }
    bool changed(const std::wstring &name)
    {
        auto updates = changes();
        for (auto &s : updates)
            if (s == L"*" || _wcsicmp(s.c_str(), name.c_str()) == 0)
                return true;
        return false;
    }
};
struct Helpers
{
    std::wstring mediaDir, addonDir;
    PROCESS_INFORMATION media{}, addons{};
    DirectoryWatch mediaWatch, addonWatch;
    HANDLE audioMapping = nullptr;
    const BYTE *audio = nullptr;
    std::string mDemand, aDemand;
    bool needMedia = false, needAddons = false;
    unsigned mediaRestarts = 0, addonRestarts = 0, mediaDemandFailures = 0;
    void publishMediaDemand()
    {
        if (writeAtomic(join(mediaDir, L"demand.json"), mDemand, false))
            mediaDemandFailures = 0;
        else
            mediaDemandFailures = std::min(8u, mediaDemandFailures + 1);
    }
    bool retryNeeded() const
    {
        return mediaDemandFailures || (needMedia && !media.hProcess && mediaRestarts < 3) ||
               (needAddons && !addons.hProcess && addonRestarts < 3);
    }
    void retry()
    {
        if (mediaDemandFailures) publishMediaDemand();
        if (needMedia && !mediaDemandFailures && !media.hProcess && mediaRestarts < 3)
        {
            mediaRestarts++;
            ensureProc(L"Media.exe", L"--run", mediaDir, media);
        }
        if (needAddons && !addons.hProcess && addonRestarts < 3)
        {
            addonRestarts++;
            ensureProc(L"Addons.exe", L"--serve", addonDir, addons);
        }
    }
    Value mediaState, addonState;
    bool allowOnlineLyrics=true;
    void acceptMediaSnapshot(Value next)
    {
        if(!mediaState.get("title").str().empty()){
            const auto state=next.get("trackState").str(),mode=next.get("lyricMode").str();
            if(next.get("title").str().empty() && (state=="connecting" || state=="reading" ||
                (state.empty() && next.get("status").str()=="Off")))return;
            if(mode=="searching" || mode=="disabled"){
                bool same=true;
                for(auto key:{"source","title","artist","album","recordingLength"})
                    same &= next.get(key).str()==mediaState.get(key).str();
                const auto oldMode=mediaState.get("lyricMode").str();
                if(same && (oldMode=="synced" || oldMode=="plain" || oldMode=="no-timeline" || oldMode=="instrumental"))
                    for(auto key:{"lyricMode","lyricStatus","lyricSource","plainLyrics","current","previous","next",
                                  "following","lyricGap","cueIndex","previousLines","nextLines"})
                        next[key]=mediaState.get(key);
            }
        }
        mediaState=std::move(next);
    }
    bool visual = false;
    void init(const std::wstring &home)
    {
        mediaDir = join(home, L"media-session");
        addonDir = join(home, L"addons-session");
        CreateDirectoryW(mediaDir.c_str(), nullptr);
        mediaWatch.start(mediaDir);
    }
    static void stopProc(PROCESS_INFORMATION &p)
    {
        if (p.hProcess)
        {
            CloseHandle(p.hProcess);
            p = {};
        }
    }
    void unmap()
    {
        if (audio)
            UnmapViewOfFile(audio);
        audio = nullptr;
        if (audioMapping)
            CloseHandle(audioMapping);
        audioMapping = nullptr;
    }
    void ensureProc(const wchar_t *name, const wchar_t *arg, const std::wstring &dir, PROCESS_INFORMATION &pi)
    {
        if (pi.hProcess)
        {
            if (WaitForSingleObject(pi.hProcess, 0) != WAIT_OBJECT_0)
                return;
            stopProc(pi);
        }
        launchExe(join(binDir(), name),
                  std::wstring(arg) + L" " + quote(dir) + L" --parent " +
                      std::to_wstring(GetCurrentProcessId()),
                  &pi);
    }
    void demand(bool playback, bool lyrics, bool viz, int fps, const std::set<std::string> &ids,
                const Value &config,bool artwork)
    {
        for(auto it=addonState.object.begin();it!=addonState.object.end();){
            const auto &widgets=config.get("widgets").array;
            if(std::none_of(widgets.begin(),widgets.end(),[&](const Value &w){return w.get("type").str()=="addon" && w.get("addonId").str()==it->first;}))
                it=addonState.object.erase(it);
            else ++it;
        }
        Value m;
        m["media"] = playback || lyrics;
        m["artwork"] = artwork;
        m["lyrics"] = lyrics;
        m["visualizer"] = viz;
        m["fps"] = fps;
        const auto& gain = config.get("visualizerGain");
        const auto& smoothing = config.get("visualizerSmoothing");
        m["gain"] = gain.kind == Value::Number ? std::clamp(gain.number, .25, 4.0) : 1.0;
        m["smoothing"] = smoothing.kind == Value::Number ? std::clamp(smoothing.number, 0.0, .95) : .4;
        m["device"] = config.get("audioDevice").str();
        m["preferredSource"] = config.get("mediaSource").str();
        m["online"] = config.get("onlineLyrics").flag(true);
        // Which online lyric services Media.exe may ask (null: Media.exe's default, every service).
        m["lyricProviders"] = config.get("lyricProviders");
        // The services that existed when that list was saved; Media.exe switches on newer ones once.
        m["lyricProvidersKnown"] = config.get("lyricProvidersKnown");
        const auto preferred=m.get("preferredSource").str();
        if((!preferred.empty() && preferred!=mediaState.get("source").str()) ||
           allowOnlineLyrics!=m.get("online").flag(true))mediaState=Value();
        allowOnlineLyrics=m.get("online").flag(true);
        std::string encoded = json::dump(m);
        if (encoded != mDemand && (playback || lyrics || viz || !mDemand.empty()))
        {
            needMedia = playback || lyrics || viz;
            mediaRestarts = 0;
            bool first = mDemand.empty();
            mDemand = encoded;
            CreateDirectoryW(mediaDir.c_str(), nullptr);
            if (first)
            {
                DeleteFileW(join(mediaDir, L"state.json").c_str());
                mediaWatch.start(mediaDir);
            }
            mediaDemandFailures = 0;
            publishMediaDemand();
            if (needMedia && !mediaDemandFailures)
                ensureProc(L"Media.exe", L"--run", mediaDir, media);
            else if (!needMedia && media.hProcess)
            {
                // No visible widget, task-list lyric window or inspector needs playback. End the helper
                // so its Windows media subscription and audio capture do not outlive the last consumer.
                // The cached snapshot stays available for an immediate redraw if a consumer returns.
                command("stop");
                stopProc(media);
            }
            visual = viz;
            if (!viz)
                unmap();
        }
        Value a;
        a["ids"].kind = Value::Array;
        for (auto &i : ids)
            a["ids"].array.emplace_back(i);
        encoded = json::dump(a);
        if (encoded != aDemand && (!ids.empty() || !aDemand.empty()))
        {
            needAddons = !ids.empty();
            addonRestarts = 0;
            bool first = aDemand.empty();
            aDemand = encoded;
            CreateDirectoryW(addonDir.c_str(), nullptr);
            if (first)
            {
                DeleteFileW(join(addonDir, L"values.json").c_str());
                addonWatch.start(addonDir);
            }
            writeAtomic(join(addonDir, L"demand.json"), encoded, false);
            if (!ids.empty())
                ensureProc(L"Addons.exe", L"--serve", addonDir, addons);
        }
    }
    void command(const std::string &action)
    {
        if (!media.hProcess)
            return;
        Value m;
        m["action"] = action;
        m["id"] = std::to_string(GetTickCount64()) + "-" + std::to_string(++commands);
        writeAtomic(join(mediaDir, L"command.json"), json::dump(m), false);
    }
    void reconnectPlayer()
    {
        if (!needMedia) return;
        if (media.hProcess && WaitForSingleObject(media.hProcess, 0)==WAIT_TIMEOUT)
            command("reconnectPlayer");
        else
        {
            unmap();
            mediaRestarts=0;
            ensureProc(L"Media.exe",L"--run",mediaDir,media);
        }
    }
    unsigned commands = 0;
    void activateAddon(const std::string &addon, const std::string &widget)
    {
        if (!addons.hProcess) return;
        auto dir = join(addonDir, L"input");
        CreateDirectoryW(dir.c_str(), nullptr);
        FILETIME now;
        GetSystemTimeAsFileTime(&now);
        ULARGE_INTEGER stamp;
        stamp.LowPart = now.dwLowDateTime;
        stamp.HighPart = now.dwHighDateTime;
        auto file = std::to_wstring(stamp.QuadPart) + L"-" + std::to_wstring(++commands) + L".json";
        Value event;
        event["id"] = addon;
        event["instance"] = widget;
        event["action"] = "click";
        writeAtomic(join(dir, file), json::dump(event), false);
    }
    bool load(bool isMedia, DWORD *ioError = nullptr)
    {
        std::string src;
        if (!readBytes(join(isMedia ? mediaDir : addonDir, isMedia ? L"state.json" : L"values.json"), src,
                       1024 * 1024, ioError))
            return false;
        try
        {
            auto next=json::parse(src);
            if (isMedia && next.kind!=Value::Object) return false;
            if (isMedia && media.hProcess && next.get("workerPid").kind==Value::Number &&
                DWORD(next.get("workerPid").integer())!=media.dwProcessId) return false;
            if(isMedia)acceptMediaSnapshot(std::move(next));
            else {
                if(next.kind!=Value::Object)return false;
                for(auto &item:next.object)if(item.second.kind==Value::Object)addonState[item.first]=std::move(item.second);
            }
            return true;
        }
        catch (...)
        {
            return false;
        }
    }
    bool frame(std::array<BYTE, 32> &bands, std::array<BYTE, 128> &wave, DWORD &sequence)
    {
        if (!visual || !media.hProcess)
            return false;
        if (!audio)
        {
            auto name = L"Local\\DesktopStudio.Audio." + std::to_wstring(media.dwProcessId);
            audioMapping = OpenFileMappingW(FILE_MAP_READ, FALSE, name.c_str());
            if (!audioMapping)
                return false;
            audio = (BYTE *)MapViewOfFile(audioMapping, FILE_MAP_READ, 0, 0, 256);
            if (!audio)
            {
                unmap();
                return false;
            }
        }
        DWORD now = *(volatile DWORD *)audio;
        if (sequence == now)
            return false;
        MemoryBarrier();
        std::copy(audio + 4, audio + 36, bands.begin());
        std::copy(audio + 36, audio + 164, wave.begin());
        MemoryBarrier();
        if (now != *(volatile DWORD *)audio)
            return false;
        sequence = now;
        return true;
    }
    void close()
    {
        command("stop");
        if (addons.hProcess)
            writeAtomic(join(addonDir, L"demand.json"), "{\"ids\":[]}", false);
        unmap();
        stopProc(media);
        stopProc(addons);
    }
};
