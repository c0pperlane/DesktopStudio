#pragma once
#include <netioapi.h>
#include <mutex>

// Four local-only readouts: VPN status, camera/microphone in use, lock keys with the input
// language, and free space on fixed drives. None of them polls in a loop:
// - VPN: the live tray feed's tooltips (tray_feed.hpp), else a VPN-like network adapter,
//   re-read when the feed or an IP interface changes (NotifyIpInterfaceChange). With Mullvad installed,
//   its CLI's event stream (`mullvad status --json listen`) on a background thread comes first.
// - Camera/mic: Windows' CapabilityAccessManager consent store, watched with RegNotifyChangeKeyValue.
// - Lock keys/language: re-read after a lock/modifier key goes up (raw input) or the foreground changes.
// - Storage: every five minutes and on WM_DEVICECHANGE.

inline std::wstring lowered(std::wstring s)
{
    for (auto &c : s) c = wchar_t(std::towlower(c));
    return s;
}
inline std::wstring trimmed(const std::wstring &s, const wchar_t *junk = L" \t\r\n.,:;-–—")
{
    auto a = s.find_first_not_of(junk);
    if (a == std::wstring::npos) return {};
    auto b = s.find_last_not_of(L" \t\r\n.,;");
    return s.substr(a, b - a + 1);
}

// ---------------------------------------------------------------- VPN
enum class VpnState { unknown, disconnected, connecting, connected };
struct VpnStatus
{
    VpnState state = VpnState::unknown;
    std::wstring app, location, source; // source: "mullvad", "tray", "adapter" or "remembered"
    std::wstring note;                   // A caption that says more than the state ("Reconnecting…", "Blocked").
    TrayIcon icon;                       // The VPN app's live tray icon (clicks open its menu).
    bool operator==(const VpnStatus &o) const
    {
        return state == o.state && app == o.app && location == o.location && source == o.source && note == o.note &&
               icon.liveWindow == o.icon.liveWindow && icon.liveId == o.icon.liveId;
    }
    bool operator!=(const VpnStatus &o) const { return !(*this == o); }
};
// Known VPN clients by executable name, with the name shown for them.
inline std::wstring vpnAppName(const std::wstring &path)
{
    auto slash = path.find_last_of(L"\\/");
    const auto exe = lowered(slash == std::wstring::npos ? path : path.substr(slash + 1));
    static const std::pair<const wchar_t *, const wchar_t *> known[] = {
        {L"mullvad", L"Mullvad VPN"}, {L"wireguard", L"WireGuard"}, {L"nordvpn", L"NordVPN"},
        {L"protonvpn", L"Proton VPN"}, {L"expressvpn", L"ExpressVPN"}, {L"openvpn", L"OpenVPN"},
        {L"surfshark", L"Surfshark"}, {L"windscribe", L"Windscribe"}, {L"pia-client", L"Private Internet Access"},
        {L"cyberghost", L"CyberGhost"}, {L"ivpn", L"IVPN"}, {L"tunnelbear", L"TunnelBear"},
        {L"hotspotshield", L"Hotspot Shield"}, {L"hsscp", L"Hotspot Shield"}, {L"forticlient", L"FortiClient"},
        {L"vpnui", L"Cisco Secure Client"}, {L"pangps", L"GlobalProtect"}, {L"tailscale", L"Tailscale"}};
    for (auto &k : known)
        if (exe.find(k.first) != std::wstring::npos) return k.second;
    if (exe.find(L"vpn") != std::wstring::npos)
    {
        auto base = slash == std::wstring::npos ? path : path.substr(slash + 1);
        if (base.size() > 4 && !_wcsicmp(base.c_str() + base.size() - 4, L".exe")) base.resize(base.size() - 4);
        return base;
    }
    return {};
}
// Reads a VPN client's tooltip such as "Connected. Frankfurt, Germany", "Mullvad VPN\nDisconnected"
// or "Connecting to Stockholm...". Returns unknown when the text says neither.
inline VpnState parseVpnTip(const std::wstring &tip, std::wstring &location)
{
    location.clear();
    const auto low = lowered(tip);
    auto has = [&](const wchar_t *w) { return low.find(w); };
    // Negatives first: "disconnected" contains "connected", "inactive" contains "active".
    for (auto off : {L"disconnected", L"not connected", L"unsecured", L"unprotected", L"disconnecting", L"blocked",
                     L"inactive", L"deactivated"})
        if (has(off) != std::wstring::npos) return VpnState::disconnected;
    VpnState state = VpnState::unknown;
    size_t at = std::wstring::npos, length = 0;
    for (auto word : {L"reconnecting", L"connecting", L"connected", L"secured", L"protected", L"activated", L"active"})
    {
        at = has(word);
        if (at != std::wstring::npos)
        {
            length = wcslen(word);
            state = wcsstr(word, L"connecting") ? VpnState::connecting : VpnState::connected;
            break;
        }
    }
    if (state == VpnState::unknown) return state;
    // The location follows the state word: "Connected. Frankfurt, Germany", "Connected to Oslo", "Active in: Zurich".
    std::wstring rest = tip.substr(at + length);
    auto lowRest = lowered(rest);
    auto lead = lowRest.find_first_not_of(L" \t.,:;-–—");
    if (lead != std::wstring::npos)
        for (auto prefix : {L"to ", L"in ", L"to:", L"in:"})
            if (lowRest.compare(lead, 3, prefix) == 0)
            {
                rest = rest.substr(lead + 3);
                break;
            }
    // Only the first line: later lines usually repeat the app name or an IP address.
    auto line = rest.find_first_of(L"\r\n");
    std::wstring first = trimmed(rest.substr(0, line));
    if (first.empty() && line != std::wstring::npos) first = trimmed(rest.substr(line));
    line = first.find_first_of(L"\r\n");
    location = trimmed(first.substr(0, line));
    while (!location.empty() && (location.back() == L'.' || location.back() == L'…')) location.pop_back();
    return state;
}
// Adapters VPN clients install: WireGuard/Wintun, OpenVPN TAP, Mullvad and others naming themselves "VPN",
// and Windows' own VPN connections (RAS, which appear as PPP interfaces). IPv6 transition tunnels
// (Teredo, ISATAP, 6to4, IP-HTTPS) are part of Windows, not VPNs, even though they are tunnels.
inline bool vpnAdapterLike(const std::wstring &description, ULONG ifType = 0, ULONG tunnelType = 0)
{
    const auto low = lowered(description);
    for (auto w : {L"teredo", L"isatap", L"6to4", L"ip-https", L"iphttps"})
        if (low.find(w) != std::wstring::npos) return false;
    if (tunnelType == TUNNEL_TYPE_TEREDO || tunnelType == TUNNEL_TYPE_ISATAP || tunnelType == TUNNEL_TYPE_6TO4 ||
        tunnelType == TUNNEL_TYPE_IPHTTPS)
        return false;
    if (ifType == IF_TYPE_PPP) return true;
    for (auto w : {L"wireguard", L"wintun", L"tap-windows", L"tap-", L"mullvad", L"openvpn", L"vpn", L"tunnel"})
        if (low.find(w) != std::wstring::npos) return true;
    return false;
}
struct VpnAdapter
{
    bool found = false, up = false;
    std::wstring name, description;
};
inline VpnAdapter readVpnAdapter()
{
    VpnAdapter best;
    ULONG size = 16 * 1024;
    std::vector<unsigned char> buffer;
    ULONG result = ERROR_BUFFER_OVERFLOW;
    for (int attempt = 0; attempt < 3 && result == ERROR_BUFFER_OVERFLOW; ++attempt)
    {
        buffer.resize(size);
        result = GetAdaptersAddresses(AF_UNSPEC,
                                      GAA_FLAG_SKIP_ANYCAST | GAA_FLAG_SKIP_MULTICAST | GAA_FLAG_SKIP_DNS_SERVER |
                                          GAA_FLAG_SKIP_UNICAST,
                                      nullptr, reinterpret_cast<IP_ADAPTER_ADDRESSES *>(buffer.data()), &size);
    }
    if (result != NO_ERROR) return best;
    for (auto *a = reinterpret_cast<IP_ADAPTER_ADDRESSES *>(buffer.data()); a; a = a->Next)
    {
        if (!a->Description || !vpnAdapterLike(a->Description, a->IfType, ULONG(a->TunnelType))) continue;
        const bool up = a->OperStatus == IfOperStatusUp;
        if (best.found && (best.up || !up)) continue;
        best.found = true;
        best.up = up;
        best.description = a->Description;
        best.name = a->FriendlyName ? a->FriendlyName : L"";
    }
    return best;
}
// Combines the tray feed (preferred: it knows the location) with the adapter fallback.
inline VpnStatus resolveVpn(const std::vector<TrayLive> &items, const VpnAdapter &adapter)
{
    VpnStatus status;
    for (auto &item : items)
    {
        if (item.state & NIS_HIDDEN) continue;
        auto app = vpnAppName(item.path);
        if (app.empty()) continue;
        std::wstring location;
        auto state = parseVpnTip(item.tip, location);
        // Keep the first client that says something; an app with an empty tooltip is a weak match.
        if (status.source == L"tray" && (status.state != VpnState::unknown || state == VpnState::unknown)) continue;
        status.state = state;
        status.app = app;
        status.location = location;
        status.source = L"tray";
        status.icon.path = item.path;
        status.icon.tip = item.tip;
        status.icon.liveWindow = item.hwnd;
        status.icon.liveId = item.uid;
        status.icon.liveCallback = item.callback;
        status.icon.liveVersion = item.version;
    }
    if (status.state == VpnState::unknown && adapter.found)
    {
        // An adapter knows no place: its friendly name ("Ethernet 3") is not a location.
        status.state = adapter.up ? VpnState::connected : VpnState::disconnected;
        if (status.app.empty()) status.app = adapter.description;
        status.location.clear();
        if (status.source.empty()) status.source = L"adapter";
    }
    return status;
}
// WireGuard and Wintun clients delete their adapter on disconnect: once a VPN has been seen this run,
// finding nothing (or only that app with an unclear tooltip) means it is disconnected, not missing.
inline void rememberVpn(VpnStatus &status, std::wstring &last)
{
    if (status.state != VpnState::unknown)
    {
        if (!status.app.empty()) last = status.app;
        return;
    }
    if (last.empty() || !(status.app.empty() || status.app == last)) return;
    status.state = VpnState::disconnected;
    status.app = last;
    status.location.clear();
    if (status.source.empty()) status.source = L"remembered";
}
inline std::wstring vpnCaption(const VpnStatus &v)
{
    if (!v.note.empty()) return v.note;
    switch (v.state)
    {
    case VpnState::connected: return L"Connected";
    case VpnState::connecting: return L"Connecting…";
    case VpnState::disconnected: return L"Disconnected";
    default: return v.app.empty() ? L"No VPN found" : L"Status unknown";
    }
}
class VpnWatch
{
    HANDLE notification = nullptr;
    static void WINAPI changed(void *context, MIB_IPINTERFACE_ROW *, MIB_NOTIFICATION_TYPE)
    {
        auto *self = static_cast<VpnWatch *>(context);
        if (self->window && !self->pending.exchange(true)) PostMessageW(self->window, self->message, 0, 0);
    }

  public:
    HWND window = nullptr;
    UINT message = 0;
    std::atomic<bool> pending{false};
    VpnAdapter adapter;
    VpnStatus status;
    std::wstring lastApp; // The last VPN seen this run (rememberVpn).
    bool watching() const { return notification != nullptr; }
    void start(HWND w, UINT m)
    {
        if (notification) return;
        window = w;
        message = m;
        adapter = readVpnAdapter();
        NotifyIpInterfaceChange(AF_UNSPEC, changed, this, FALSE, &notification);
    }
    void stop()
    {
        if (notification) CancelMibChangeNotify2(notification);
        notification = nullptr;
    }
    ~VpnWatch() { stop(); }
};

// ---------------------------------------------------------------- Mullvad VPN
// Mullvad's CLI (mullvad.exe, installed with the app) speaks for its daemon. `mullvad status --json listen`
// prints the current tunnel state as one JSON line and then one line per change, so a background reader
// follows it without polling. Only the state and the relay's city and country are kept: the CLI's IP
// addresses, host names and endpoints are never stored, logged or shown.
struct MullvadReading
{
    bool ok = false;
    VpnState state = VpnState::unknown;
    std::wstring note; // Caption beyond the plain state: "Reconnecting…", "Blocked", ...
    std::wstring city, country;
    bool operator==(const MullvadReading &o) const
    {
        return ok == o.ok && state == o.state && note == o.note && city == o.city && country == o.country;
    }
    bool operator!=(const MullvadReading &o) const { return !(*this == o); }
};
// Tunnel states (TunnelState in mullvad-types, tagged "state" with "details"):
//   {"state":"connected"|"connecting","details":{"endpoint":{...},"location":{"city":..,"country":..,...}}}
//   {"state":"disconnected","details":{"location":{...},"locked_down":false}}
//   {"state":"disconnecting","details":"nothing"|"block"|"reconnect"}
//   {"state":"error","details":{"cause":...,"block_failure":null}}   (blocking unless block_failure is set)
inline MullvadReading parseMullvadJson(const std::string &line)
{
    MullvadReading r;
    json::Value v;
    try
    {
        v = json::parse(line);
    }
    catch (...)
    {
        return r;
    }
    auto field = [](const json::Value &o, const char *key) -> const json::Value * {
        if (o.kind != json::Value::Object) return nullptr;
        auto it = o.object.find(key);
        return it == o.object.end() ? nullptr : &it->second;
    };
    auto text = [&](const json::Value *o, const char *key) {
        auto *f = o ? field(*o, key) : nullptr;
        return f && f->kind == json::Value::String ? wide(f->string) : std::wstring();
    };
    const auto *state = field(v, "state");
    if (!state || state->kind != json::Value::String) return r;
    static const json::Value none;
    const auto *found = field(v, "details");
    const auto &details = found ? *found : none;
    if (state->string == "connected" || state->string == "connecting")
    {
        r.state = state->string == "connected" ? VpnState::connected : VpnState::connecting;
        const auto *location = field(details, "location");
        r.city = text(location, "city");
        r.country = text(location, "country");
    }
    else if (state->string == "disconnected")
    {
        // Lockdown mode blocks all traffic while disconnected: say so rather than a plain "Disconnected".
        r.state = VpnState::disconnected;
        const auto *locked = field(details, "locked_down");
        if (locked && locked->kind == json::Value::Boolean && locked->boolean) r.note = L"Blocked (lockdown mode)";
    }
    else if (state->string == "disconnecting")
    {
        r.state = VpnState::connecting;
        const std::string after = details.kind == json::Value::String ? details.string : "nothing";
        r.note = after == "reconnect" ? L"Reconnecting…" : after == "block" ? L"Blocking…" : L"Disconnecting…";
    }
    else if (state->string == "error")
    {
        bool blocking = true;
        const auto *says = field(details, "is_blocking");
        const auto *failure = field(details, "block_failure");
        if (says && says->kind == json::Value::Boolean) blocking = says->boolean;
        else if (failure && failure->kind != json::Value::Null) blocking = false;
        r.state = blocking ? VpnState::connecting : VpnState::disconnected;
        r.note = blocking ? L"Blocked" : L"Error, not blocking";
    }
    else
        return r;
    r.ok = true;
    return r;
}
// The plain-text form, for CLIs without --json. A state line ("Connected", "Connecting", "Disconnected",
// "Disconnecting...", "Blocked: <cause>") followed by indented details such as
// "    Visible location:       Germany, Frankfurt. IPv4: ..." (country first; the address is dropped).
class MullvadTextStream
{
  public:
    MullvadReading reading;
    // Returns true when the line changed the reading.
    bool feed(const std::string &raw)
    {
        const auto line = wide(raw);
        const auto text = trimmed(line, L" \t\r\n");
        if (text.empty()) return false;
        const auto before = reading;
        if (line[0] == L' ' || line[0] == L'\t')
        {
            const auto low = lowered(text);
            const wchar_t *key = L"visible location:";
            if (low.compare(0, wcslen(key), key) != 0 || !reading.ok || reading.state == VpnState::disconnected)
                return false;
            auto place = text.substr(wcslen(key));
            auto cut = lowered(place).find(L"ipv");
            if (cut != std::wstring::npos) place.resize(cut);
            place = trimmed(place, L" \t.,");
            while (!place.empty() && (place.back() == L'.' || place.back() == L' ')) place.pop_back();
            auto comma = place.find(L',');
            reading.country = trimmed(place.substr(0, comma), L" \t");
            reading.city = comma == std::wstring::npos ? std::wstring() : trimmed(place.substr(comma + 1), L" \t");
            return reading != before;
        }
        const auto low = lowered(text);
        auto starts = [&](const wchar_t *w) { return low.compare(0, wcslen(w), w) == 0; };
        MullvadReading next;
        next.ok = true;
        if (starts(L"disconnecting")) next.state = VpnState::connecting, next.note = L"Disconnecting…";
        else if (starts(L"disconnected"))
        {
            next.state = VpnState::disconnected;
            if (low.find(L"lockdown") != std::wstring::npos || low.find(L"block") != std::wstring::npos)
                next.note = L"Blocked (lockdown mode)";
        }
        else if (starts(L"reconnecting")) next.state = VpnState::connecting, next.note = L"Reconnecting…";
        else if (starts(L"connecting")) next.state = VpnState::connecting;
        else if (starts(L"connected")) next.state = VpnState::connected;
        else if (starts(L"blocked")) next.state = VpnState::connecting, next.note = L"Blocked";
        // "Error: <cause>" (a tunnel error that does not block) reads like the CLI's own failures, such as
        // a stopped daemon, so plain text leaves it to the generic readers; the JSON form tells them apart.
        else return false;
        reading = next;
        return reading != before;
    }
};
inline MullvadReading parseMullvadText(const std::string &out)
{
    MullvadTextStream stream;
    size_t at = 0;
    while (at <= out.size())
    {
        auto end = out.find('\n', at);
        stream.feed(out.substr(at, end == std::string::npos ? std::string::npos : end - at));
        if (end == std::string::npos) break;
        at = end + 1;
    }
    return stream.reading;
}
// What the widget shows for a Mullvad reading. The tray icon is kept so its menu still opens.
inline VpnStatus mullvadStatus(const MullvadReading &r, const VpnStatus &tray)
{
    VpnStatus s;
    s.state = r.state;
    s.app = L"Mullvad VPN";
    s.note = r.note;
    s.source = L"mullvad";
    // The relay's place while the tunnel is up or coming up; never the real location when disconnected.
    if (r.state != VpnState::disconnected)
        s.location = r.city.empty() ? r.country : r.country.empty() ? r.city : r.city + L", " + r.country;
    if (tray.app == L"Mullvad VPN") s.icon = tray.icon;
    return s;
}
// Click hints for a Mullvad-backed widget: "toggle" (default), "app" or "none".
inline std::wstring vpnClickHint(const VpnStatus &v, const std::string &click)
{
    if (v.source != L"mullvad" || click == "none") return {};
    if (click == "app") return L"click to open Mullvad";
    return v.state == VpnState::disconnected ? L"click to connect" : L"click to disconnect";
}
// "VPN, Mullvad, Connected, Frankfurt, Germany, click to disconnect".
inline std::wstring vpnSpokenName(const VpnStatus &v, const std::wstring &hint)
{
    std::wstring name = L"VPN, " + (v.source == L"mullvad" ? std::wstring(L"Mullvad") : v.app) + L", " + vpnCaption(v);
    if (!v.location.empty()) name += L", " + v.location;
    if (!hint.empty()) name += L", " + hint;
    return name;
}
// The bar's one-line value: "Connected · Frankfurt".
inline std::wstring vpnCompact(const VpnStatus &v)
{
    const auto caption = vpnCaption(v);
    if (v.location.empty() || v.state == VpnState::disconnected) return caption;
    return caption + L" · " + trimmed(v.location.substr(0, v.location.find(L',')), L" \t");
}
inline std::wstring findMullvadCli()
{
    wchar_t buffer[MAX_PATH];
    for (auto var : {L"ProgramW6432", L"ProgramFiles"})
    {
        DWORD n = GetEnvironmentVariableW(var, buffer, MAX_PATH);
        if (!n || n >= MAX_PATH) continue;
        std::wstring cli = std::wstring(buffer) + L"\\Mullvad VPN\\resources\\mullvad.exe";
        if (GetFileAttributesW(cli.c_str()) != INVALID_FILE_ATTRIBUTES) return cli;
    }
    return {};
}
// ...\Mullvad VPN\resources\mullvad.exe -> ...\Mullvad VPN\Mullvad VPN.exe
inline std::wstring mullvadAppFor(const std::wstring &cli)
{
    auto slash = cli.find_last_of(L"\\/");
    if (slash == std::wstring::npos) return {};
    auto dir = cli.substr(0, slash);
    auto up = dir.find_last_of(L"\\/");
    if (up != std::wstring::npos && !_wcsicmp(dir.c_str() + up + 1, L"resources")) dir.resize(up);
    return dir + L"\\Mullvad VPN.exe";
}
// Starts the CLI hidden, in a job that ends it with this process. stdoutWrite, when given, is its only
// inherited handle. Returns the process handle (suspended: false) or nullptr.
inline HANDLE startMullvad(const std::wstring &cli, const wchar_t *args, HANDLE stdoutWrite, HANDLE job)
{
    std::wstring command = L"\"" + cli + L"\" " + args;
    STARTUPINFOEXW si{};
    si.StartupInfo.cb = sizeof(si);
    std::vector<unsigned char> attributes;
    if (stdoutWrite)
    {
        SIZE_T bytes = 0;
        InitializeProcThreadAttributeList(nullptr, 1, 0, &bytes);
        attributes.resize(bytes);
        si.lpAttributeList = reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(attributes.data());
        if (!InitializeProcThreadAttributeList(si.lpAttributeList, 1, 0, &bytes)) return nullptr;
        UpdateProcThreadAttribute(si.lpAttributeList, 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST, &stdoutWrite, sizeof(HANDLE),
                                  nullptr, nullptr);
        si.StartupInfo.dwFlags = STARTF_USESTDHANDLES;
        si.StartupInfo.hStdOutput = si.StartupInfo.hStdError = stdoutWrite;
    }
    PROCESS_INFORMATION pi{};
    const BOOL started = CreateProcessW(cli.c_str(), command.data(), nullptr, nullptr, stdoutWrite ? TRUE : FALSE,
                                        CREATE_NO_WINDOW | CREATE_SUSPENDED | (stdoutWrite ? EXTENDED_STARTUPINFO_PRESENT : 0),
                                        nullptr, nullptr, &si.StartupInfo, &pi);
    if (si.lpAttributeList) DeleteProcThreadAttributeList(si.lpAttributeList);
    if (!started) return nullptr;
    if (job) AssignProcessToJobObject(job, pi.hProcess);
    ResumeThread(pi.hThread);
    CloseHandle(pi.hThread);
    return pi.hProcess;
}
inline HANDLE mullvadJob()
{
    HANDLE job = CreateJobObjectW(nullptr, nullptr);
    if (!job) return nullptr;
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits{};
    limits.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
    SetInformationJobObject(job, JobObjectExtendedLimitInformation, &limits, sizeof(limits));
    return job;
}
// Runs `mullvad connect` / `mullvad disconnect` with a timeout; true when it exited with 0.
inline bool runMullvad(const std::wstring &cli, const wchar_t *args, DWORD timeoutMs)
{
    HANDLE job = mullvadJob();
    HANDLE process = startMullvad(cli, args, nullptr, job);
    bool ok = false;
    if (process)
    {
        DWORD code = 1;
        if (WaitForSingleObject(process, timeoutMs) == WAIT_OBJECT_0 && GetExitCodeProcess(process, &code)) ok = code == 0;
        else TerminateProcess(process, 1);
        CloseHandle(process);
    }
    if (job) CloseHandle(job);
    return ok;
}
// Follows `mullvad status --json listen` on a background thread and posts `message` (wParam 1) to the
// window on every change. When the stream ends (daemon restarting, app updated) it reports nothing,
// so the widget falls back to the tray and adapter readers, and retries with a growing delay.
class MullvadWatch
{
    HANDLE reader = nullptr; // The thread following the stream.
    HANDLE stopping = nullptr, job = nullptr;
    std::mutex lock;
    HANDLE child = nullptr;          // Guarded by lock.
    MullvadReading reading, pending; // Guarded by lock. pending: a click's transition until the stream answers.
    ULONGLONG missingAt = 0;
    void publish(const MullvadReading &next)
    {
        bool changed;
        {
            std::lock_guard<std::mutex> hold(lock);
            changed = next != reading;
            if (changed)
            {
                reading = next;
                pending = {};
            }
        }
        if (changed && window) PostMessageW(window, message, 1, 0);
    }
    // One run of the CLI; returns how many readings it produced.
    int follow(bool asJson)
    {
        SECURITY_ATTRIBUTES sa{sizeof(sa), nullptr, TRUE};
        HANDLE readEnd = nullptr, writeEnd = nullptr;
        if (!CreatePipe(&readEnd, &writeEnd, &sa, 0)) return 0;
        SetHandleInformation(readEnd, HANDLE_FLAG_INHERIT, 0);
        HANDLE process = startMullvad(cli, asJson ? L"status --json listen" : L"status listen", writeEnd, job);
        CloseHandle(writeEnd);
        if (!process)
        {
            CloseHandle(readEnd);
            return 0;
        }
        {
            std::lock_guard<std::mutex> hold(lock);
            child = process;
            if (WaitForSingleObject(stopping, 0) == WAIT_OBJECT_0) TerminateProcess(process, 0);
        }
        int readings = 0;
        MullvadTextStream text;
        std::string buffer;
        char chunk[4096];
        DWORD got = 0;
        while (ReadFile(readEnd, chunk, sizeof(chunk), &got, nullptr) && got)
        {
            buffer.append(chunk, got);
            if (buffer.size() > 1 << 20) buffer.clear(); // A runaway line without a newline.
            size_t end;
            while ((end = buffer.find('\n')) != std::string::npos)
            {
                std::string line = buffer.substr(0, end);
                buffer.erase(0, end + 1);
                if (!line.empty() && line.back() == '\r') line.pop_back();
                if (asJson)
                {
                    auto r = parseMullvadJson(line);
                    if (r.ok) ++readings, publish(r);
                }
                else if (text.feed(line))
                    ++readings, publish(text.reading);
            }
        }
        CloseHandle(readEnd);
        {
            std::lock_guard<std::mutex> hold(lock);
            child = nullptr;
        }
        TerminateProcess(process, 0);
        CloseHandle(process);
        return readings;
    }
    void run()
    {
        bool asJson = true;
        DWORD delay = 2000;
        while (WaitForSingleObject(stopping, 0) == WAIT_TIMEOUT)
        {
            const int readings = follow(asJson);
            publish({});
            // No readings at all: try the other output form next (old CLIs have no --json).
            if (readings) delay = 2000;
            else asJson = !asJson, delay = std::min<DWORD>(delay * 2, 60000);
            if (WaitForSingleObject(stopping, delay) != WAIT_TIMEOUT) break;
        }
    }

  public:
    std::wstring cli;
    HWND window = nullptr;
    UINT message = 0;
    bool active() const { return reader != nullptr; }
    // False without the CLI (looked for at most once a minute).
    bool start(HWND w, UINT m)
    {
        if (reader) return true;
        const auto now = GetTickCount64();
        if (missingAt && now - missingAt < 60000) return false;
        cli = findMullvadCli();
        if (cli.empty())
        {
            missingAt = now ? now : 1;
            return false;
        }
        missingAt = 0;
        window = w;
        message = m;
        stopping = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        job = mullvadJob();
        if (stopping)
            reader = CreateThread(nullptr, 0, [](void *self) -> DWORD {
                static_cast<MullvadWatch *>(self)->run();
                return 0;
            }, this, 0, nullptr);
        if (reader) return true;
        if (stopping) CloseHandle(stopping);
        if (job) CloseHandle(job);
        stopping = job = nullptr;
        return false;
    }
    void stop()
    {
        if (!reader) return;
        SetEvent(stopping);
        {
            std::lock_guard<std::mutex> hold(lock);
            if (child) TerminateProcess(child, 0);
        }
        WaitForSingleObject(reader, INFINITE);
        CloseHandle(reader);
        reader = nullptr;
        CloseHandle(stopping);
        stopping = nullptr;
        if (job) CloseHandle(job);
        job = nullptr;
        std::lock_guard<std::mutex> hold(lock);
        reading = pending = {};
    }
    // The reading to show: a click's pending transition first.
    MullvadReading current()
    {
        std::lock_guard<std::mutex> hold(lock);
        return pending.ok && reading.ok ? pending : reading;
    }
    // A click: shows "Connecting…" / "Disconnecting…" at once, then runs the CLI on a worker with a
    // timeout. The stream confirms the change; a failed command posts wParam 2 so the pending state clears.
    void toggle(bool connect)
    {
        {
            std::lock_guard<std::mutex> hold(lock);
            if (!reading.ok) return;
            pending = reading;
            pending.state = VpnState::connecting;
            pending.note = connect ? L"Connecting…" : L"Disconnecting…";
            if (connect) pending.city.clear(), pending.country.clear();
        }
        struct Command
        {
            std::wstring cli;
            bool connect;
            HWND window;
            UINT message;
        };
        auto *command = new Command{cli, connect, window, message};
        auto work = [](PTP_CALLBACK_INSTANCE, void *context) {
            std::unique_ptr<Command> c(static_cast<Command *>(context));
            const bool ok = runMullvad(c->cli, c->connect ? L"connect" : L"disconnect", 15000);
            if (c->window) PostMessageW(c->window, c->message, 2, ok);
        };
        if (!TrySubmitThreadpoolCallback(work, command, nullptr))
        {
            if (window) PostMessageW(window, message, 2, 0);
            delete command;
        }
    }
    void commandFinished(bool ok)
    {
        if (ok) return;
        std::lock_guard<std::mutex> hold(lock);
        pending = {};
    }
    bool openApp() const
    {
        const auto app = mullvadAppFor(cli);
        if (app.empty() || GetFileAttributesW(app.c_str()) == INVALID_FILE_ATTRIBUTES) return false;
        return reinterpret_cast<INT_PTR>(ShellExecuteW(nullptr, L"open", app.c_str(), nullptr, nullptr, SW_SHOWNORMAL)) > 32;
    }
    ~MullvadWatch() { stop(); }
};

// ---------------------------------------------------------------- Camera and microphone
struct PrivacyStatus
{
    std::vector<std::wstring> camera, microphone; // Apps using each right now.
    bool any() const { return !camera.empty() || !microphone.empty(); }
    bool operator==(const PrivacyStatus &o) const { return camera == o.camera && microphone == o.microphone; }
    bool operator!=(const PrivacyStatus &o) const { return !(*this == o); }
};
// The fallback name from the consent-store key alone:
// "Microsoft.WindowsCamera_8wekyb3d8bbwe" -> "WindowsCamera"; "C:#Program Files#Zoom#Zoom.exe" -> "Zoom".
inline std::wstring privacyKeyStem(const std::wstring &key, bool packaged)
{
    std::wstring name = key;
    if (packaged)
    {
        name = name.substr(0, name.find(L'_'));
        auto dot = name.find_last_of(L'.');
        if (dot != std::wstring::npos && dot + 1 < name.size()) name = name.substr(dot + 1);
    }
    else
    {
        auto hash = name.find_last_of(L"#\\/");
        if (hash != std::wstring::npos) name = name.substr(hash + 1);
        if (name.size() > 4 && !_wcsicmp(name.c_str() + name.size() - 4, L".exe")) name.resize(name.size() - 4);
    }
    return name.empty() ? key : name;
}
// The name Windows shows for an installed package family ("MSTeams_8wekyb3d8bbwe" -> "Microsoft Teams"):
// the package's AppxManifest <DisplayName>, with ms-resource references resolved. Empty when unknown.
inline std::wstring packageFamilyDisplayName(const std::wstring &family)
{
    using ByFamily = LONG(WINAPI *)(PCWSTR, UINT32 *, PWSTR *, UINT32 *, WCHAR *);
    using PathOf = LONG(WINAPI *)(PCWSTR, UINT32 *, PWSTR);
    static const auto kernel = GetModuleHandleW(L"kernel32.dll");
    static const auto byFamily = kernel ? reinterpret_cast<ByFamily>(GetProcAddress(kernel, "GetPackagesByPackageFamily")) : nullptr;
    static const auto pathOf = kernel ? reinterpret_cast<PathOf>(GetProcAddress(kernel, "GetPackagePathByFullName")) : nullptr;
    if (!byFamily || !pathOf || family.empty()) return {};
    UINT32 count = 0, length = 0;
    if (byFamily(family.c_str(), &count, nullptr, &length, nullptr) != ERROR_INSUFFICIENT_BUFFER || !count || !length) return {};
    std::vector<PWSTR> names(count);
    std::vector<WCHAR> buffer(length);
    if (byFamily(family.c_str(), &count, names.data(), &length, buffer.data()) != ERROR_SUCCESS || !count) return {};
    const std::wstring fullName = names[0];
    UINT32 pathLength = 0;
    if (pathOf(fullName.c_str(), &pathLength, nullptr) != ERROR_INSUFFICIENT_BUFFER || !pathLength) return {};
    std::wstring folder(pathLength, L'\0');
    if (pathOf(fullName.c_str(), &pathLength, folder.data()) != ERROR_SUCCESS) return {};
    folder.resize(wcslen(folder.c_str()));
    HANDLE file = CreateFileW((folder + L"\\AppxManifest.xml").c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
    if (file == INVALID_HANDLE_VALUE) return {};
    std::string bytes;
    DWORD size = GetFileSize(file, nullptr), read = 0;
    if (size != INVALID_FILE_SIZE && size < (4u << 20))
    {
        bytes.resize(size);
        if (!ReadFile(file, bytes.data(), size, &read, nullptr)) read = 0;
        bytes.resize(read);
    }
    CloseHandle(file);
    if (bytes.empty()) return {};
    std::wstring xml(size_t(MultiByteToWideChar(CP_UTF8, 0, bytes.data(), int(bytes.size()), nullptr, 0)), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, bytes.data(), int(bytes.size()), xml.data(), int(xml.size()));
    // The package's own <Properties><DisplayName>; application tiles carry theirs as attributes.
    const auto open = xml.find(L"<DisplayName>"), close = xml.find(L"</DisplayName>");
    if (open == std::wstring::npos || close == std::wstring::npos || close <= open) return {};
    std::wstring name = trimmed(xml.substr(open + 13, close - open - 13), L" \t\r\n");
    if (name.rfind(L"ms-resource:", 0) == 0)
    {
        const auto resource = name.substr(12);
        const auto packageName = fullName.substr(0, fullName.find(L'_'));
        wchar_t resolved[256]{};
        name.clear();
        for (auto reference : {L"@{" + fullName + L"?ms-resource://" + packageName + L"/Resources/" + resource + L"}",
                               L"@{" + fullName + L"?ms-resource://" + packageName + L"/" + resource + L"}",
                               L"@{" + fullName + L"?ms-resource:" + resource + L"}"})
            if (SUCCEEDED(SHLoadIndirectString(reference.c_str(), resolved, 256, nullptr)) && resolved[0])
            {
                name = resolved;
                break;
            }
    }
    return name;
}
// The product name an executable gives itself (version info FileDescription, then ProductName).
inline std::wstring executableDescription(const std::wstring &path)
{
    DWORD handle = 0, size = path.empty() ? 0 : GetFileVersionInfoSizeW(path.c_str(), &handle);
    if (!size) return {};
    std::vector<BYTE> data(size);
    if (!GetFileVersionInfoW(path.c_str(), 0, size, data.data())) return {};
    auto name = trayVersionString(data, L"FileDescription");
    return name.empty() ? trayVersionString(data, L"ProductName") : name;
}
// The name shown for an app in the consent store: the package's display name ("Microsoft Teams")
// or the executable's description ("Google Chrome"), else the key's stem. Cached per key.
inline std::wstring privacyAppName(const std::wstring &key, bool packaged)
{
    static std::map<std::wstring, std::wstring> cache;
    const auto id = (packaged ? L"p:" : L"x:") + key;
    auto known = cache.find(id);
    if (known != cache.end()) return known->second;
    std::wstring name;
    if (packaged) name = packageFamilyDisplayName(key);
    else
    {
        // NonPackaged keys are paths with '#' for each backslash.
        auto path = key;
        std::replace(path.begin(), path.end(), L'#', L'\\');
        name = executableDescription(path);
    }
    if (name.empty() || name.rfind(L"ms-resource:", 0) == 0) name = privacyKeyStem(key, packaged);
    if (cache.size() > 256) cache.clear();
    return cache[id] = name;
}
// Apps under one consent-store capability key (webcam or microphone) whose LastUsedTimeStop is 0.
inline void readConsentApps(HKEY capability, std::vector<std::wstring> &apps)
{
    auto scan = [&](HKEY parent, bool packaged) {
        wchar_t name[512];
        for (DWORD i = 0;; ++i)
        {
            DWORD length = DWORD(std::size(name));
            if (RegEnumKeyExW(parent, i, name, &length, nullptr, nullptr, nullptr, nullptr) != ERROR_SUCCESS) break;
            if (packaged && !_wcsicmp(name, L"NonPackaged")) continue;
            HKEY app = nullptr;
            if (RegOpenKeyExW(parent, name, 0, KEY_QUERY_VALUE, &app) != ERROR_SUCCESS) continue;
            ULONGLONG start = 0, stop = 1;
            DWORD bytes = sizeof(start);
            const bool hasStart = RegQueryValueExW(app, L"LastUsedTimeStart", nullptr, nullptr,
                                                   reinterpret_cast<BYTE *>(&start), &bytes) == ERROR_SUCCESS;
            bytes = sizeof(stop);
            const bool hasStop = RegQueryValueExW(app, L"LastUsedTimeStop", nullptr, nullptr,
                                                  reinterpret_cast<BYTE *>(&stop), &bytes) == ERROR_SUCCESS;
            RegCloseKey(app);
            if (hasStart && start && hasStop && stop == 0)
            {
                auto shown = privacyAppName(name, packaged);
                if (std::find(apps.begin(), apps.end(), shown) == apps.end()) apps.push_back(shown);
            }
        }
    };
    scan(capability, true);
    HKEY loose = nullptr;
    if (RegOpenKeyExW(capability, L"NonPackaged", 0, KEY_ENUMERATE_SUB_KEYS, &loose) == ERROR_SUCCESS)
    {
        scan(loose, false);
        RegCloseKey(loose);
    }
}
class PrivacyWatch
{
    HKEY keys[2]{};
    // While a capability key is missing (no app has asked for it yet), its event watches the
    // consent store itself for new subkeys, and the key is opened once it appears.
    HKEY parents[2]{};
    std::wstring root;
    bool open(int i)
    {
        static const wchar_t *names[2] = {L"webcam", L"microphone"};
        if (RegOpenKeyExW(HKEY_CURRENT_USER, (root + L"\\" + names[i]).c_str(), 0,
                          KEY_NOTIFY | KEY_ENUMERATE_SUB_KEYS | KEY_QUERY_VALUE, &keys[i]) != ERROR_SUCCESS)
            keys[i] = nullptr;
        return keys[i] != nullptr;
    }
    bool arm(int i)
    {
        if (!events[i]) return false;
        if (keys[i])
            return RegNotifyChangeKeyValue(keys[i], TRUE, REG_NOTIFY_CHANGE_NAME | REG_NOTIFY_CHANGE_LAST_SET, events[i], TRUE) ==
                   ERROR_SUCCESS;
        return parents[i] && RegNotifyChangeKeyValue(parents[i], FALSE, REG_NOTIFY_CHANGE_NAME, events[i], TRUE) == ERROR_SUCCESS;
    }

  public:
    static constexpr const wchar_t *Store = L"Software\\Microsoft\\Windows\\CurrentVersion\\CapabilityAccessManager\\ConsentStore";
    HANDLE events[2]{}; // webcam, microphone: signalled when that subtree (or, while missing, the store) changes.
    PrivacyStatus status;
    // `root` is the consent store key path under HKCU (the self-test points it at a scratch key).
    bool start(const std::wstring &store = Store)
    {
        if (active()) return true;
        root = store;
        for (int i = 0; i < 2; ++i)
        {
            if (!open(i) && RegOpenKeyExW(HKEY_CURRENT_USER, root.c_str(), 0, KEY_NOTIFY, &parents[i]) != ERROR_SUCCESS)
                parents[i] = nullptr;
            if (keys[i] || parents[i]) events[i] = CreateEventW(nullptr, FALSE, FALSE, nullptr);
            arm(i);
        }
        read();
        return active();
    }
    void stop()
    {
        for (int i = 0; i < 2; ++i)
        {
            if (keys[i]) RegCloseKey(keys[i]); // Closing the key signals and ends its pending notification.
            if (parents[i]) RegCloseKey(parents[i]);
            if (events[i]) CloseHandle(events[i]);
            keys[i] = nullptr;
            parents[i] = nullptr;
            events[i] = nullptr;
        }
    }
    bool active() const { return keys[0] || keys[1] || parents[0] || parents[1]; }
    bool watchingStore(int i) const { return !keys[i] && parents[i]; }
    // Re-arms the watch on the key whose event fired (opening a capability key that has just
    // appeared) and reads the store again.
    bool changed(HANDLE fired)
    {
        for (int i = 0; i < 2; ++i)
        {
            if (fired != events[i]) continue;
            if (!keys[i] && open(i))
            {
                RegCloseKey(parents[i]);
                parents[i] = nullptr;
                ResetEvent(events[i]); // Closing the store key may have signalled it.
            }
            arm(i);
        }
        return read();
    }
    bool read()
    {
        PrivacyStatus next;
        if (keys[0]) readConsentApps(keys[0], next.camera);
        if (keys[1]) readConsentApps(keys[1], next.microphone);
        if (next == status) return false;
        status = std::move(next);
        return true;
    }
    ~PrivacyWatch() { stop(); }
};
inline std::wstring joinNames(const std::vector<std::wstring> &names)
{
    std::wstring out;
    for (auto &n : names) out += (out.empty() ? L"" : L", ") + n;
    return out;
}
inline std::wstring privacyCaption(const PrivacyStatus &p)
{
    // The card's header already names both devices, and a longer line is cut off on a default card.
    if (!p.camera.empty() && !p.microphone.empty()) return L"Both in use";
    if (!p.camera.empty()) return L"Camera in use";
    if (!p.microphone.empty()) return L"Microphone in use";
    return L"Not in use";
}
inline std::wstring privacyApps(const PrivacyStatus &p)
{
    std::vector<std::wstring> all = p.camera;
    for (auto &m : p.microphone)
        if (std::find(all.begin(), all.end(), m) == all.end()) all.push_back(m);
    return joinNames(all);
}
inline std::wstring privacyDetail(const PrivacyStatus &p)
{
    const auto apps = privacyApps(p);
    return apps.empty() ? L"No app is using them" : L"Used by " + apps;
}
// A bar's one line: the device and the apps ("Mic · Teams", "Cam + mic · Zoom").
inline std::wstring privacyCompact(const PrivacyStatus &p)
{
    if (!p.any()) return L"Not in use";
    const wchar_t *device = !p.camera.empty() && !p.microphone.empty() ? L"Cam + mic" : !p.camera.empty() ? L"Camera" : L"Mic";
    return device + std::wstring(L" · ") + privacyApps(p);
}

// ---------------------------------------------------------------- Lock keys and input language
struct KeyboardStatus
{
    bool caps = false, num = false, scroll = false;
    HKL layout = nullptr;
    // code: the language as the card shows it, with the region or keyboard layout only when an
    // installed language needs them to be told apart ("ENG", "ENG UK", "ENG (German)").
    // tag: the language with its region for a bar's one line ("ENG UK").
    // name: "English (United Kingdom)"; layoutName: the keyboard layout ("German").
    std::wstring code, tag, name, layoutName;
    bool operator==(const KeyboardStatus &o) const
    {
        return caps == o.caps && num == o.num && scroll == o.scroll && layout == o.layout && code == o.code &&
               tag == o.tag && layoutName == o.layoutName;
    }
    bool operator!=(const KeyboardStatus &o) const { return !(*this == o); }
};
// The keyboard layout ID (KLID, "00000407") behind an input locale handle. The handle's high word
// is the layout itself, a variant ("F002": its "Layout Id" in the registry) or an IME ("E001").
inline std::wstring keyboardLayoutId(HKL layout)
{
    const auto value = reinterpret_cast<ULONG_PTR>(layout);
    const WORD language = LOWORD(value), device = HIWORD(value);
    wchar_t klid[16]{};
    if ((device & 0xF000) == 0xE000)
    {
        swprintf(klid, 16, L"%04X%04X", device, language);
        return klid;
    }
    if ((device & 0xF000) != 0xF000)
    {
        swprintf(klid, 16, L"%08X", unsigned(device ? device : language));
        return klid;
    }
    wchar_t want[8]{};
    swprintf(want, 8, L"%04X", unsigned(device & 0x0FFF));
    HKEY all = nullptr;
    std::wstring found;
    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, L"SYSTEM\\CurrentControlSet\\Control\\Keyboard Layouts", 0, KEY_READ, &all) != ERROR_SUCCESS)
        return found;
    wchar_t name[32];
    for (DWORD i = 0; found.empty(); ++i)
    {
        DWORD length = DWORD(std::size(name));
        if (RegEnumKeyExW(all, i, name, &length, nullptr, nullptr, nullptr, nullptr) != ERROR_SUCCESS) break;
        wchar_t id[16]{};
        DWORD bytes = sizeof(id);
        if (RegGetValueW(all, name, L"Layout Id", RRF_RT_REG_SZ, nullptr, id, &bytes) == ERROR_SUCCESS && !_wcsicmp(id, want) &&
            LOWORD(wcstoul(name, nullptr, 16)) == language)
            found = name;
    }
    // A variant listed for another language's KLID still names the same layout.
    for (DWORD i = 0; found.empty(); ++i)
    {
        DWORD length = DWORD(std::size(name));
        if (RegEnumKeyExW(all, i, name, &length, nullptr, nullptr, nullptr, nullptr) != ERROR_SUCCESS) break;
        wchar_t id[16]{};
        DWORD bytes = sizeof(id);
        if (RegGetValueW(all, name, L"Layout Id", RRF_RT_REG_SZ, nullptr, id, &bytes) == ERROR_SUCCESS && !_wcsicmp(id, want))
            found = name;
    }
    RegCloseKey(all);
    return found;
}
// The layout's name from the registry ("Layout Text": "German", "United Kingdom"). Cached per handle.
inline std::wstring keyboardLayoutName(HKL layout)
{
    static std::map<HKL, std::wstring> cache;
    auto known = cache.find(layout);
    if (known != cache.end()) return known->second;
    std::wstring name;
    const auto klid = keyboardLayoutId(layout);
    wchar_t text[256]{};
    DWORD bytes = sizeof(text);
    if (!klid.empty() &&
        RegGetValueW(HKEY_LOCAL_MACHINE, (L"SYSTEM\\CurrentControlSet\\Control\\Keyboard Layouts\\" + klid).c_str(), L"Layout Text",
                     RRF_RT_REG_SZ, nullptr, text, &bytes) == ERROR_SUCCESS)
        name = text;
    if (cache.size() > 64) cache.clear();
    return cache[layout] = name;
}
// "ENG" for English, and its region as Windows' own indicator writes it ("US", "UK").
inline std::wstring keyboardLanguageCode(LANGID language)
{
    wchar_t buffer[LOCALE_NAME_MAX_LENGTH]{};
    if (GetLocaleInfoW(MAKELCID(language, SORT_DEFAULT), LOCALE_SISO639LANGNAME2, buffer, int(std::size(buffer))) <= 1) return {};
    std::wstring code = buffer;
    for (auto &c : code) c = wchar_t(std::towupper(c));
    return code;
}
inline std::wstring keyboardRegionCode(LANGID language)
{
    wchar_t buffer[LOCALE_NAME_MAX_LENGTH]{};
    if (GetLocaleInfoW(MAKELCID(language, SORT_DEFAULT), LOCALE_SISO3166CTRYNAME, buffer, int(std::size(buffer))) <= 1) return {};
    std::wstring region = buffer;
    for (auto &c : region) c = wchar_t(std::towupper(c));
    return region == L"GB" ? L"UK" : region;
}
// Names `layout` among the installed input languages: the region when another installed language
// shares its code (en-US and en-GB are both "ENG"), the keyboard layout when another installed
// entry has the same language with a different layout.
inline void describeLayout(HKL layout, const std::vector<HKL> &installed, KeyboardStatus &k)
{
    k.code.clear();
    k.tag.clear();
    k.name.clear();
    const LANGID language = LOWORD(reinterpret_cast<ULONG_PTR>(layout));
    const auto code = keyboardLanguageCode(language), region = keyboardRegionCode(language);
    k.layoutName = keyboardLayoutName(layout);
    bool needRegion = false, needLayout = false;
    for (HKL other : installed)
    {
        if (other == layout) continue;
        const LANGID otherLanguage = LOWORD(reinterpret_cast<ULONG_PTR>(other));
        if (otherLanguage == language) needLayout = true;
        else if (!code.empty() && keyboardLanguageCode(otherLanguage) == code) needRegion = true;
    }
    const std::wstring withRegion = region.empty() ? code : code + L" " + region;
    k.code = needRegion ? withRegion : code;
    k.tag = withRegion;
    if (needLayout && !k.layoutName.empty())
    {
        k.code += L" (" + k.layoutName + L")";
        k.tag += L" (" + k.layoutName + L")";
    }
    wchar_t locale[LOCALE_NAME_MAX_LENGTH]{}, buffer[LOCALE_NAME_MAX_LENGTH * 2]{};
    if (LCIDToLocaleName(MAKELCID(language, SORT_DEFAULT), locale, LOCALE_NAME_MAX_LENGTH, 0) > 1 &&
        GetLocaleInfoEx(locale, LOCALE_SLOCALIZEDDISPLAYNAME, buffer, int(std::size(buffer))) > 1)
        k.name = buffer;
    if (code.empty()) k.code = k.tag = L"—";
}
inline std::vector<HKL> installedLayouts()
{
    std::vector<HKL> list(std::max(0, GetKeyboardLayoutList(0, nullptr)));
    if (!list.empty()) list.resize(std::max(0, GetKeyboardLayoutList(int(list.size()), list.data())));
    return list;
}
inline KeyboardStatus readKeyboard()
{
    KeyboardStatus k;
    k.caps = (GetKeyState(VK_CAPITAL) & 1) != 0;
    k.num = (GetKeyState(VK_NUMLOCK) & 1) != 0;
    k.scroll = (GetKeyState(VK_SCROLL) & 1) != 0;
    HWND front = GetForegroundWindow();
    k.layout = GetKeyboardLayout(front ? GetWindowThreadProcessId(front, nullptr) : 0);
    if (!k.layout) k.layout = GetKeyboardLayout(0);
    describeLayout(k.layout, installedLayouts(), k);
    return k;
}
// Keys after which the lock state or input language may have changed (Win+Space, Alt+Shift, ...).
inline bool keyboardStateKey(USHORT vk)
{
    switch (vk)
    {
    case VK_CAPITAL: case VK_NUMLOCK: case VK_SCROLL: case VK_SHIFT: case VK_CONTROL: case VK_MENU:
    case VK_LWIN: case VK_RWIN: case VK_SPACE: case VK_KANA: case VK_KANJI:
        return true;
    default:
        return false;
    }
}
inline std::wstring keyboardLine(const std::wstring &language, const KeyboardStatus &k, const std::string &show)
{
    std::wstring locks;
    if (k.caps) locks += L"Caps";
    if (k.num) locks += std::wstring(locks.empty() ? L"" : L" · ") + L"Num";
    if (k.scroll) locks += std::wstring(locks.empty() ? L"" : L" · ") + L"Scroll";
    if (show == "language") return language;
    if (show == "locks") return locks.empty() ? L"No locks" : locks;
    return locks.empty() ? language : language + L" · " + locks;
}
inline std::wstring keyboardCaption(const KeyboardStatus &k, const std::string &show) { return keyboardLine(k.code, k, show); }
// A bar has no room for the detail line, so its language always carries the region ("ENG UK · Caps").
inline std::wstring keyboardCompact(const KeyboardStatus &k, const std::string &show)
{
    return keyboardLine(k.tag.empty() ? k.code : k.tag, k, show);
}
inline std::wstring keyboardDetail(const KeyboardStatus &k)
{
    std::wstring s = k.name.empty() ? k.code : k.name;
    if (!k.layoutName.empty()) s += L", " + k.layoutName + L" keyboard";
    s += k.caps ? L", Caps Lock on" : L", Caps Lock off";
    s += k.num ? L", Num Lock on" : L", Num Lock off";
    s += k.scroll ? L", Scroll Lock on" : L", Scroll Lock off";
    return s;
}

// ---------------------------------------------------------------- Storage
struct DriveSpace
{
    std::wstring root, label;
    double free = 0, total = 0;
    bool system = false;
    bool operator==(const DriveSpace &o) const { return root == o.root && free == o.free && total == o.total && label == o.label; }
};
inline std::vector<DriveSpace> readFixedDrives()
{
    std::vector<DriveSpace> drives;
    wchar_t windows[MAX_PATH]{};
    GetWindowsDirectoryW(windows, MAX_PATH);
    wchar_t list[512]{};
    DWORD length = GetLogicalDriveStringsW(DWORD(std::size(list) - 1), list);
    if (!length || length >= std::size(list)) return drives;
    for (const wchar_t *root = list; *root; root += wcslen(root) + 1)
    {
        if (GetDriveTypeW(root) != DRIVE_FIXED) continue;
        ULARGE_INTEGER available{}, total{}, free{};
        if (!GetDiskFreeSpaceExW(root, &available, &total, &free) || !total.QuadPart) continue;
        DriveSpace d;
        d.root = root;
        if (!d.root.empty() && d.root.back() == L'\\') d.root.pop_back();
        d.free = double(available.QuadPart);
        d.total = double(total.QuadPart);
        d.system = towupper(windows[0]) == towupper(root[0]);
        wchar_t label[MAX_PATH + 1]{};
        if (GetVolumeInformationW(root, label, MAX_PATH + 1, nullptr, nullptr, nullptr, nullptr, 0)) d.label = label;
        drives.push_back(std::move(d));
    }
    // The Windows drive first.
    std::stable_partition(drives.begin(), drives.end(), [](const DriveSpace &d) { return d.system; });
    return drives;
}
inline std::wstring driveName(const DriveSpace &d) { return d.label.empty() ? d.root : d.root + L" " + d.label; }
