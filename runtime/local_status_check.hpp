#pragma once
// Checks for the local readouts (local_status.hpp): VPN, camera/microphone in use, lock keys and
// input language, and storage.

// Mullvad's CLI output (sample lines, with documentation-range addresses that must never surface):
// each tunnel state in the --json stream and in plain text, the widget text, hints and click option.
inline int mullvadSelfTest()
{
    auto place = [](const MullvadReading &r) { return mullvadStatus(r, {}).location; };
    const auto connected = parseMullvadJson(
        R"({"state":"connected","details":{"endpoint":{"address":"192.0.2.1:51820","protocol":"udp","tunnel_type":"wireguard"},)"
        R"("location":{"ipv4":"198.51.100.7","ipv6":null,"hostname":"de-fra-wg-001","city":"Frankfurt","country":"Germany",)"
        R"("latitude":50.1,"longitude":8.6,"mullvad_exit_ip":true},"feature_indicators":[]}})");
    const auto connecting = parseMullvadJson(
        R"({"state":"connecting","details":{"endpoint":{"address":"192.0.2.2:51820"},"location":{"city":"Stockholm","country":"Sweden"}}})");
    const auto disconnected = parseMullvadJson(
        R"({"state":"disconnected","details":{"location":{"ipv4":"203.0.113.9","city":"Lichtenfels","country":"Germany"},"locked_down":false}})");
    const auto lockdown = parseMullvadJson(R"({"state":"disconnected","details":{"location":null,"locked_down":true}})");
    const auto reconnecting = parseMullvadJson(R"({"state":"disconnecting","details":"reconnect"})");
    const auto disconnecting = parseMullvadJson(R"({"state":"disconnecting","details":"nothing"})");
    const auto blocked = parseMullvadJson(R"({"state":"error","details":{"cause":{"reason":"start_tunnel_error"},"block_failure":null}})");
    const auto leaking = parseMullvadJson(R"({"state":"error","details":{"cause":"is_offline","block_failure":{"reason":"generic"}}})");
    if (!connected.ok || connected.state != VpnState::connected || place(connected) != L"Frankfurt, Germany" ||
        !connecting.ok || connecting.state != VpnState::connecting || place(connecting) != L"Stockholm, Sweden" ||
        !disconnected.ok || disconnected.state != VpnState::disconnected || !disconnected.note.empty() || !place(disconnected).empty() ||
        !lockdown.ok || lockdown.state != VpnState::disconnected || lockdown.note != L"Blocked (lockdown mode)" ||
        reconnecting.state != VpnState::connecting || reconnecting.note != L"Reconnecting…" ||
        disconnecting.state != VpnState::connecting || disconnecting.note != L"Disconnecting…" ||
        !blocked.ok || blocked.state != VpnState::connecting || blocked.note != L"Blocked" ||
        !leaking.ok || leaking.state != VpnState::disconnected || leaking.note != L"Error, not blocking" ||
        parseMullvadJson("Error: Management interface error").ok || parseMullvadJson("{}").ok ||
        parseMullvadJson(R"({"state":"sleeping"})").ok)
        return 249;
    // Plain text (CLIs without --json); "Visible location:" puts the country first.
    const auto text = parseMullvadText("Connected\n    Relay:                  de-fra-wg-001\n"
                                       "    Visible location:       Germany, Frankfurt. IPv4: 198.51.100.7\n");
    const auto textOff = parseMullvadText("Disconnected\r\n    Visible location:       Germany, Lichtenfels. IPv4: 203.0.113.9\r\n");
    if (!text.ok || text.state != VpnState::connected || text.city != L"Frankfurt" || text.country != L"Germany" ||
        parseMullvadText("Connecting\n").state != VpnState::connecting ||
        parseMullvadText("Disconnecting...\n").note != L"Disconnecting…" ||
        parseMullvadText("Blocked: Failed to start the tunnel\n").note != L"Blocked" ||
        parseMullvadText("Blocked: Failed to start the tunnel\n").state != VpnState::connecting ||
        parseMullvadText("Error: Failed to apply firewall policy\n").ok ||
        !textOff.ok || textOff.state != VpnState::disconnected || !textOff.city.empty() ||
        parseMullvadText("Error: Management interface error\n").ok ||
        parseMullvadText("mullvad: unexpected argument\n").ok)
        return 249;
    // A stream: one state after another.
    MullvadTextStream stream;
    if (!stream.feed("Connecting") || stream.reading.state != VpnState::connecting || !stream.feed("Connected") ||
        !stream.feed("    Visible location:       Sweden, Stockholm. IPv4: 192.0.2.5") || stream.reading.city != L"Stockholm" ||
        stream.feed("    Visible location:       Sweden, Stockholm. IPv4: 192.0.2.5") || !stream.feed("Disconnected") ||
        !stream.reading.city.empty())
        return 249;
    // Widget text, spoken name, hint and bar value; no address ever reaches them.
    VpnStatus tray;
    tray.app = L"Mullvad VPN";
    tray.icon.liveWindow = 0x77;
    const auto on = mullvadStatus(connected, tray), off = mullvadStatus(disconnected, {}), busy = mullvadStatus(blocked, {});
    const auto spoken = vpnSpokenName(on, vpnClickHint(on, "toggle"));
    if (on.source != L"mullvad" || on.icon.liveWindow != 0x77 || vpnCaption(on) != L"Connected" ||
        spoken != L"VPN, Mullvad, Connected, Frankfurt, Germany, click to disconnect" ||
        vpnClickHint(off, "toggle") != L"click to connect" || vpnCaption(off) != L"Disconnected" ||
        vpnClickHint(busy, "toggle") != L"click to disconnect" || vpnCaption(busy) != L"Blocked" ||
        vpnClickHint(on, "app") != L"click to open Mullvad" || !vpnClickHint(on, "none").empty() ||
        !vpnClickHint(VpnStatus{}, "toggle").empty() || vpnCompact(on) != L"Connected · Frankfurt" ||
        vpnCompact(off) != L"Disconnected" || vpnCaption(mullvadStatus(reconnecting, {})) != L"Reconnecting…" ||
        spoken.find(L"192.0.2") != std::wstring::npos || spoken.find(L"198.51") != std::wstring::npos ||
        spoken.find(L"de-fra") != std::wstring::npos)
        return 249;
    if (mullvadAppFor(L"C:\\Program Files\\Mullvad VPN\\resources\\mullvad.exe") != L"C:\\Program Files\\Mullvad VPN\\Mullvad VPN.exe")
        return 249;
    // The click option: "toggle" by default, "app" and "none" accepted, anything else refused.
    auto vpnWidget = [](const char *extra) {
        return profileFrom(std::string(R"({"version":1,"widgets":[{"id":"v","type":"vpn","surface":"top","width":120,"group":"right")") +
                           extra + "}]}")
            .widgets.front();
    };
    bool refused = false;
    try
    {
        vpnWidget(R"(,"vpnClick":"explode")");
    }
    catch (const std::exception &)
    {
        refused = true;
    }
    if (vpnWidget("").vpnClick != "toggle" || vpnWidget(R"(,"vpnClick":"app")").vpnClick != "app" ||
        vpnWidget(R"(,"vpnClick":"none")").vpnClick != "none" || !refused)
        return 249;
    findMullvadCli(); // Must not fail without Mullvad installed.
    return 0;
}

// --self-test: parsing and data sources, no windows. Returns 0 or a failure code (240-249).
inline int localStatusSelfTest()
{
    // VPN tooltips from the tray feed, as Mullvad and other clients word them.
    std::wstring where;
    if (parseVpnTip(L"Connected. Frankfurt, Germany", where) != VpnState::connected || where != L"Frankfurt, Germany")
        return 240;
    if (parseVpnTip(L"Mullvad VPN\nDisconnected", where) != VpnState::disconnected || !where.empty() ||
        parseVpnTip(L"Connecting to Stockholm...", where) != VpnState::connecting || where != L"Stockholm" ||
        parseVpnTip(L"Proton VPN\nConnected to CH#12\n10.2.0.2", where) != VpnState::connected || where != L"CH#12" ||
        parseVpnTip(L"Tailscale", where) != VpnState::unknown ||
        // "inactive" and "deactivated" are negatives; "active" and "activated" positives; "to:" / "in:" go.
        parseVpnTip(L"VPN inactive", where) != VpnState::disconnected ||
        parseVpnTip(L"Protection deactivated", where) != VpnState::disconnected ||
        parseVpnTip(L"Protection active in: Zurich, Switzerland", where) != VpnState::connected || where != L"Zurich, Switzerland" ||
        parseVpnTip(L"VPN activated", where) != VpnState::connected ||
        parseVpnTip(L"Connected to: Oslo", where) != VpnState::connected || where != L"Oslo")
        return 241;
    TrayLive other, mullvad;
    other.path = L"C:\\Windows\\explorer.exe";
    other.tip = L"Connected";
    mullvad.path = L"C:\\Program Files\\Mullvad VPN\\Mullvad VPN.exe";
    mullvad.tip = L"Connected. Frankfurt, Germany";
    mullvad.hwnd = 0x1234;
    mullvad.uid = 7;
    mullvad.callback = WM_APP + 9;
    mullvad.version = 4;
    VpnAdapter none, tunnel{true, true, L"Mullvad", L"Mullvad Tunnel"};
    auto fromTray = resolveVpn({other, mullvad}, tunnel);
    auto fromAdapter = resolveVpn({other}, tunnel);
    auto nothing = resolveVpn({other}, none);
    if (fromTray.state != VpnState::connected || fromTray.location != L"Frankfurt, Germany" || fromTray.source != L"tray" ||
        fromTray.app != L"Mullvad VPN" || fromTray.icon.liveWindow != 0x1234 || fromTray.icon.liveId != 7 ||
        fromTray.icon.liveCallback != WM_APP + 9 || fromTray.icon.liveVersion != 4 ||
        fromAdapter.state != VpnState::connected || fromAdapter.source != L"adapter" || !fromAdapter.location.empty() || fromAdapter.app != L"Mullvad Tunnel" ||
        fromAdapter.icon.liveCallback || nothing.state != VpnState::unknown || vpnCaption(nothing) != L"No VPN found")
        return 242;
    if (!vpnAdapterLike(L"WireGuard Tunnel") || !vpnAdapterLike(L"TAP-Windows Adapter V9") ||
        !vpnAdapterLike(L"Mullvad Tunnel") || vpnAdapterLike(L"Intel(R) Wi-Fi 6E AX211 160MHz") ||
        vpnAppName(L"C:\\x\\NordVPN.exe") != L"NordVPN" || !vpnAppName(L"C:\\x\\notepad.exe").empty())
        return 243;
    // Windows' own VPN connections are PPP interfaces; IPv6 transition tunnels are not VPNs.
    if (!vpnAdapterLike(L"Work", IF_TYPE_PPP) || vpnAdapterLike(L"Teredo Tunneling Pseudo-Interface", IF_TYPE_TUNNEL) ||
        vpnAdapterLike(L"Tunnel adapter", IF_TYPE_TUNNEL, TUNNEL_TYPE_TEREDO) ||
        vpnAdapterLike(L"Microsoft ISATAP Adapter #2", IF_TYPE_TUNNEL) || vpnAdapterLike(L"Microsoft 6to4 Adapter", IF_TYPE_TUNNEL) ||
        vpnAdapterLike(L"Microsoft IP-HTTPS Platform Adapter", IF_TYPE_TUNNEL))
        return 243;
    {
        // A WireGuard adapter that vanished on disconnect: the last VPN seen reads as disconnected.
        std::wstring last, blank;
        auto seen = fromAdapter, gone = nothing, never = nothing;
        rememberVpn(seen, last);
        rememberVpn(gone, last);
        rememberVpn(never, blank);
        if (last != L"Mullvad Tunnel" || gone.state != VpnState::disconnected || gone.app != L"Mullvad Tunnel" ||
            vpnCaption(gone) != L"Disconnected" || never.state != VpnState::unknown || vpnCaption(never) != L"No VPN found")
            return 243;
    }
    if (int failed = mullvadSelfTest()) return failed;
    readVpnAdapter(); // Must not fail or hang on a machine without VPN adapters.

    // Camera and microphone: a scratch copy of the consent store, watched like the real one.
    const std::wstring root = L"Software\\DesktopStudioSelfTest-" + std::to_wstring(GetCurrentProcessId()) + L"\\ConsentStore";
    auto put = [&](const std::wstring &key, ULONGLONG start, ULONGLONG stop) {
        HKEY k = nullptr;
        if (RegCreateKeyExW(HKEY_CURRENT_USER, (root + L"\\" + key).c_str(), 0, nullptr, 0, KEY_SET_VALUE, nullptr, &k, nullptr))
            return false;
        bool ok = !RegSetValueExW(k, L"LastUsedTimeStart", 0, REG_QWORD, reinterpret_cast<const BYTE *>(&start), sizeof(start)) &&
                  !RegSetValueExW(k, L"LastUsedTimeStop", 0, REG_QWORD, reinterpret_cast<const BYTE *>(&stop), sizeof(stop));
        RegCloseKey(k);
        return ok;
    };
    int privacy = 0;
    // Keys of apps that are not installed fall back to the key's stem.
    const std::wstring camera = L"webcam\\Contoso.ScratchCamera_1234abcd", zoom = L"microphone\\NonPackaged\\C:#DesktopStudioSelfTest#bin#Zoom.exe";
    {
        PrivacyWatch watch;
        if (!put(camera, 5, 0) || !put(L"webcam\\Contoso.Old_1234", 5, 9) || !put(zoom, 5, 0) || !watch.start(root))
            privacy = 244;
        else if (watch.status.camera != std::vector<std::wstring>{L"ScratchCamera"} ||
                 watch.status.microphone != std::vector<std::wstring>{L"Zoom"} ||
                 privacyCaption(watch.status) != L"Both in use" ||
                 privacyDetail(watch.status) != L"Used by ScratchCamera, Zoom" ||
                 privacyCompact(watch.status) != L"Cam + mic \u00b7 ScratchCamera, Zoom")
            privacy = 245;
        // Zoom stops: the registry watch fires (no polling) and the reading clears.
        else if (!put(zoom, 5, 11) ||
                 WaitForSingleObject(watch.events[1], 3000) != WAIT_OBJECT_0 || !watch.changed(watch.events[1]) ||
                 !watch.status.microphone.empty() || watch.status.camera.size() != 1 ||
                 privacyCaption(watch.status) != L"Camera in use" || privacyCompact(watch.status) != L"Camera \u00b7 ScratchCamera")
            privacy = 246;
        watch.stop();
    }
    // A store without a microphone key yet: the watch waits on the store and opens the key
    // when the first app asks for the microphone.
    if (!privacy)
    {
        const std::wstring later = root + L"Later";
        auto putLater = [&](const std::wstring &key) {
            HKEY k = nullptr;
            if (RegCreateKeyExW(HKEY_CURRENT_USER, (later + L"\\" + key).c_str(), 0, nullptr, 0, KEY_SET_VALUE, nullptr, &k, nullptr))
                return false;
            ULONGLONG start = 5, stop = 0;
            bool ok = !RegSetValueExW(k, L"LastUsedTimeStart", 0, REG_QWORD, reinterpret_cast<const BYTE *>(&start), sizeof(start)) &&
                      !RegSetValueExW(k, L"LastUsedTimeStop", 0, REG_QWORD, reinterpret_cast<const BYTE *>(&stop), sizeof(stop));
            RegCloseKey(k);
            return ok;
        };
        PrivacyWatch watch;
        if (!putLater(camera) || !watch.start(later) || !watch.watchingStore(1) || watch.watchingStore(0) || !watch.events[1] ||
            !watch.status.microphone.empty())
            privacy = 246;
        else if (!putLater(zoom) || WaitForSingleObject(watch.events[1], 3000) != WAIT_OBJECT_0 || !watch.changed(watch.events[1]) ||
                 watch.watchingStore(1) || watch.status.microphone != std::vector<std::wstring>{L"Zoom"} ||
                 privacyCompact(watch.status) != L"Cam + mic \u00b7 ScratchCamera, Zoom")
            privacy = 246;
        watch.stop();
    }
    // Installed apps go by the names Windows shows: an executable's description, a package's
    // display name (never a resource reference), each read once.
    if (!privacy)
    {
        wchar_t windows[MAX_PATH]{};
        GetWindowsDirectoryW(windows, MAX_PATH);
        std::wstring explorer = std::wstring(windows) + L"\\explorer.exe";
        std::replace(explorer.begin(), explorer.end(), L'\\', L'#');
        const auto shell = privacyAppName(explorer, false), camera = privacyAppName(L"Microsoft.WindowsCamera_8wekyb3d8bbwe", true);
        if (shell.empty() || !_wcsicmp(shell.c_str(), L"explorer") || privacyAppName(explorer, false) != shell || camera.empty() ||
            camera.find(L"ms-resource") != std::wstring::npos || camera.find(L"@{") != std::wstring::npos ||
            privacyKeyStem(L"MSTeams_8wekyb3d8bbwe", true) != L"MSTeams" || privacyAppName(L"Contoso.Missing_1234abcd", true) != L"Missing")
            privacy = 245;
    }
    RegDeleteTreeW(HKEY_CURRENT_USER, (L"Software\\DesktopStudioSelfTest-" + std::to_wstring(GetCurrentProcessId())).c_str());
    RegDeleteKeyW(HKEY_CURRENT_USER, (L"Software\\DesktopStudioSelfTest-" + std::to_wstring(GetCurrentProcessId())).c_str());
    if (privacy) return privacy;

    // Lock keys and the input language.
    auto keys = readKeyboard();
    KeyboardStatus k;
    k.caps = true;
    k.code = L"DEU";
    k.name = L"German (Germany)";
    k.scroll = true;
    if (!keys.layout || keys.code.empty() || keys.tag.empty() || keyboardCaption(k, "both") != L"DEU \u00b7 Caps \u00b7 Scroll" ||
        keyboardCaption(k, "language") != L"DEU" || keyboardCaption(k, "locks") != L"Caps \u00b7 Scroll" ||
        keyboardDetail(k) != L"German (Germany), Caps Lock on, Num Lock off, Scroll Lock on" ||
        !keyboardStateKey(VK_CAPITAL) || !keyboardStateKey(VK_SPACE) || keyboardStateKey('A'))
        return 247;
    // en-US and en-GB, both on the German layout (0407), read "ENG US" and "ENG UK"; one English
    // alone reads "ENG" on the card and "ENG US" in a bar; English on two layouts names the layout.
    {
        const HKL usGerman = HKL(ULONG_PTR(0x04070409)), ukGerman = HKL(ULONG_PTR(0x04070809)), usUs = HKL(ULONG_PTR(0x04090409));
        KeyboardStatus us, uk, alone, mixed;
        describeLayout(usGerman, {usGerman, ukGerman}, us);
        describeLayout(ukGerman, {usGerman, ukGerman}, uk);
        describeLayout(usGerman, {usGerman}, alone);
        describeLayout(usGerman, {usUs, usGerman}, mixed);
        uk.caps = true;
        if (keyboardLayoutId(usGerman) != L"00000407" || keyboardLayoutId(usUs) != L"00000409" ||
            keyboardLayoutId(HKL(ULONG_PTR(0xE0010411))) != L"E0010411" || us.layoutName != L"German" ||
            us.code != L"ENG US" || uk.code != L"ENG UK" || us.code == uk.code || alone.code != L"ENG" || alone.tag != L"ENG US" ||
            mixed.code != L"ENG (German)" || mixed.tag != L"ENG US (German)" ||
            keyboardCompact(uk, "both") != L"ENG UK \u00b7 Caps" || keyboardCompact(alone, "language") != L"ENG US" ||
            keyboardCompact(uk, "locks") != L"Caps" ||
            uk.name.empty() || keyboardDetail(uk) != uk.name + L", German keyboard, Caps Lock on, Num Lock off, Scroll Lock off")
            return 247;
        // A layout variant ("F0xx" handles, such as US-International) maps back to an English KLID.
        const auto variant = keyboardLayoutId(HKL(ULONG_PTR(0xF0010409)));
        if (!variant.empty() && (variant.size() != 8 || _wcsicmp(variant.c_str() + 4, L"0409") || !variant.compare(0, 4, L"0000")))
            return 247;
    }

    // Storage: every fixed drive, the Windows drive first.
    auto drives = readFixedDrives();
    if (drives.empty() || !drives.front().system ||
        std::any_of(drives.begin(), drives.end(), [](const DriveSpace &d) { return !(d.total > 0) || d.free > d.total || d.root.size() != 2; }))
        return 248;
    return 0;
}

// --acceptance: each widget renders in a bar and on the desktop at 96/120/144/192 DPI and names itself.
template <class Report> void checkLocalReadouts(const std::wstring &dir, Report add)
{
    const bool wasGallery = galleryMode;
    galleryMode = true; // Fixed sample readings.
    IWICImagingFactory *factory = nullptr;
    bool imaging = SUCCEEDED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&factory)));
    auto widget = [](const char *type, const char *surface, const char *key = nullptr, const char *value = nullptr) {
        auto doc = json::parse(R"({"version":1,"widgets":[{"id":"local","type":"clock","surface":"desktop","group":"right","width":208,"height":92}]})");
        auto &w = doc["widgets"].array.front();
        w["type"] = type;
        w["surface"] = surface;
        if (key) w[key] = value;
        return profileFrom(json::dump(doc)).widgets.front();
    };
    // Ink: pixels that differ from the empty card of the same size.
    auto inked = [&](const Widget &w, unsigned dpi, int dipW, int dipH, const wchar_t *sample = nullptr) {
        const int width = dipW * int(dpi) / 96, height = dipH * int(dpi) / 96;
        Tile drawn, empty;
        drawn.screen = empty.screen = 0;
        drawn.w = w;
        empty.w = w;
        empty.w.type = "spacer";
        drawn.rect = empty.rect = {0, 0, width, height};
        std::vector<DWORD> a, b;
        if (!imaging || !EdgeChecks::raster(factory, drawn, dpi, width, height, a) ||
            !EdgeChecks::raster(factory, empty, dpi, width, height, b) || a.size() != b.size())
            return 0;
        // Kept beside runtime-acceptance.json for a look at the result.
        if (sample) EdgeChecks::writeSample(join(dir, sample), a, width, height);
        int differ = 0;
        for (size_t i = 0; i < a.size(); ++i) differ += a[i] != b[i];
        return differ;
    };
    const char *types[] = {"vpn", "privacy", "lockKeys", "storage"};
    bool rendered = true, named = true;
    for (auto type : types)
    {
        for (unsigned dpi : {96u, 120u, 144u, 192u})
        {
            const std::wstring name = L"local-" + wide(type) + L"-" + std::to_wstring(dpi);
            rendered &= inked(widget(type, "top"), dpi, 186, 36, (name + L"-bar.bmp").c_str()) > 40;
            rendered &= inked(widget(type, "desktop"), dpi, 208, 92, (name + L"-card.bmp").c_str()) > 80;
        }
        Tile live;
        live.w = widget(type, "desktop");
        live.w.id = std::string("local-") + type;
        live.rect = {0, 0, 208, 92};
        tileWindow(live, false);
        live.visible = true;
        paintHiddenTile(live);
        const auto c = content(live.w);
        named &= !c.label.empty() && !c.main.empty() && live.accessibleName.find(c.label) == 0 &&
                 live.accessibleName.find(c.main) != std::wstring::npos;
    }
    add("localReadoutsRenderAtEveryScale", rendered);
    add("localReadoutsHaveAccessibleNames", named);
    // Sample readings reach the text and the options change what is shown.
    const auto vpn = content(widget("vpn", "top")), privacy = content(widget("privacy", "top"));
    const auto keys = content(widget("lockKeys", "top")), locksOnly = content(widget("lockKeys", "top", "keyboardShow", "locks"));
    const auto storage = content(widget("storage", "desktop")), all = content(widget("storage", "desktop", "storageDrive", "all"));
    const auto second = content(widget("storage", "desktop", "storageDrive", "D")), missing = content(widget("storage", "desktop", "storageDrive", "Q"));
    add("localReadoutValues", vpn.main == L"Connected" && vpn.sub == L"Frankfurt, Germany" &&
        privacy.main == L"Microphone in use" && privacy.sub == L"Used by Teams" &&
        keys.main == L"ENG \u00b7 Num" && locksOnly.main == L"Num" &&
        // Bars keep the detail on their one line: the app using the device, the language's region.
        compactValue(widget("privacy", "top"), privacy) == L"Mic \u00b7 Teams" &&
        compactValue(widget("lockKeys", "top"), keys) == L"ENG UK \u00b7 Num" &&
        compactValue(widget("lockKeys", "top", "keyboardShow", "locks"), locksOnly) == L"Num" &&
        keys.sub.find(L"Scroll Lock off") != std::wstring::npos &&
        storage.main.find(L"C: 128 GiB free") == 0 && storage.sub == L"of 476 GiB" && std::abs(storage.fraction - (1 - 128. / 476)) < 1e-9 &&
        all.main == L"928 GiB free" && all.sub.find(L"2 drives") != std::wstring::npos &&
        second.main == L"D: 800 GiB free" && second.sub.find(L"Data") != std::wstring::npos && missing.main == L"Q: not connected" && responsiveReadout("storage") && responsiveReadout("vpn"));
    // The multi-drive card draws one row per drive: it differs from the single-drive card.
    add("localStorageDriveRows", imaging && inked(widget("storage", "desktop", "storageDrive", "all"), 96, 260, 130, L"local-storage-all.bmp") !=
                                                inked(widget("storage", "desktop"), 96, 260, 130));
    release(factory);
    galleryMode = wasGallery;
}

// --self-test: "Show icon" (showIcon) on bar readouts. Turning it off removes the icon from the drawn
// row and its room from the Fit content width, at 96-192 DPI and in floating and Melt bars; a button
// showing only its icon keeps it. Returns 0 or 250. Writes readout-icon-<type>-<on|off>-<dpi>.bmp
// under %TEMP%\DesktopStudio-readout-icons for a look at the result.
inline int readoutIconSelfTest()
{
    // Pure rules first: the option, the chrome it reserves and the Melt row's icon.
    auto widget = [](const char *type, bool icon, const char *style = "floating", bool label = true) {
        auto doc = json::parse(R"({"version":1,"topBarEdgeStyle":"floating","widgets":[{"id":"r","type":"clock","surface":"top","group":"right",
            "width":120,"height":36,"barWidthMode":"content","barHeightMode":"fixed"}]})");
        doc["topBarEdgeStyle"] = style;
        auto &w = doc["widgets"].array.front();
        w["type"] = type;
        if (!icon) w["showIcon"] = false;
        if (!label) w["showLabel"] = false;
        return profileFrom(json::dump(doc));
    };
    const char *types[] = {"brightness", "volume", "microphone", "battery", "wifi", "bluetooth", "vpn", "privacy", "lockKeys", "storage"};
    for (auto type : types)
    {
        const auto on = widget(type, true).widgets.front(), off = widget(type, false).widgets.front();
        if (!on.showIcon || off.showIcon || !barReadoutIcon(on) || barReadoutIcon(off) ||
            barContentChrome(on) != 45 || barContentChrome(off) != 24 || barContentChrome(on, 48) != 24 + 19 + 10 ||
            MeltRow(on, 160, 36).icon <= 0 || MeltRow(off, 160, 36).icon != 0)
            return 250;
    }
    {
        // Icon only ("Show label" off) wins over "Show icon" off; cards and non-readouts are unaffected.
        auto iconOnly = widget("brightness", false, "floating", false).widgets.front();
        auto card = widget("volume", false).widgets.front();
        card.surface = "desktop";
        auto clock = widget("clock", false).widgets.front();
        if (!iconOnlyItem(iconOnly) || !barReadoutIcon(iconOnly) || !MeltRow(iconOnly, 160, 36).iconOnly ||
            !barReadoutIcon(card) || barContentChrome(card) != 45 || !barReadoutIcon(clock))
            return 250;
    }

    // Drawn rows and fitted widths need Direct2D, DirectWrite and WIC.
    const HRESULT com = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    const bool ownD2d = !d2d, ownDw = !dw;
    if (ownD2d) D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, &d2d);
    if (ownDw) DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory), reinterpret_cast<IUnknown **>(&dw));
    IWICImagingFactory *factory = nullptr;
    if (d2d && dw) CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&factory));
    wchar_t temp[MAX_PATH]{};
    GetTempPathW(MAX_PATH, temp);
    const std::wstring dir = join(temp, L"DesktopStudio-readout-icons");
    CreateDirectoryW(dir.c_str(), nullptr);
    const auto savedProfile = current;
    const auto savedMonitors = monitors;
    const int savedBrightness = brightness.value;
    const bool wasGallery = galleryMode;
    galleryMode = true;    // Fixed sample readings for the local readouts.
    brightness.value = 60; // The reading in the reported bar: "60%".
    int failed = factory ? 0 : 250;
    for (unsigned dpi : {96u, 120u, 144u, 192u})
        for (const char *style : {"floating", "melt"})
            for (auto type : types)
            {
                if (failed) break;
                const Display display{nullptr, {0, 0, 1920, 1080}, {0, 0, 1920, 1040}, dpi, L"A", true};
                monitors = {display};
                int width[2]{}, ink[2]{};
                std::vector<DWORD> pixels[2];
                for (int shown = 0; shown < 2; ++shown)
                {
                    auto p = widget(type, shown != 0, style);
                    measureBarPreferences(p, {display});
                    current = p;
                    const auto &w = p.widgets.front();
                    width[shown] = w.preferredWidth;
                    const int pw = std::max(1, w.preferredWidth * int(dpi) / 96), ph = 36 * int(dpi) / 96;
                    Tile drawn, empty;
                    drawn.screen = empty.screen = 0;
                    drawn.w = empty.w = w;
                    empty.w.type = "spacer";
                    drawn.rect = empty.rect = {0, 0, pw, ph};
                    std::vector<DWORD> blank;
                    if (!EdgeChecks::raster(factory, drawn, dpi, pw, ph, pixels[shown]) ||
                        !EdgeChecks::raster(factory, empty, dpi, pw, ph, blank) || blank.size() != pixels[shown].size())
                    {
                        failed = 250;
                        break;
                    }
                    for (size_t i = 0; i < blank.size(); ++i) ink[shown] += blank[i] != pixels[shown][i];
                    if (std::string(style) == "floating")
                        EdgeChecks::writeSample(join(dir, L"readout-icon-" + wide(type) + (shown ? L"-on-" : L"-off-") +
                                                              std::to_wstring(dpi) + L".bmp"),
                                                pixels[shown], pw, ph);
                }
                // The icon adds ink and, above the 64 DIP minimum, exactly its 14 + 7 DIP to a floating
                // row's width; the row without it still shows its text. Brightness ("60%") grows.
                const bool floating = std::string(style) == "floating";
                if (!failed && !(width[1] >= width[0] && ink[1] > ink[0] && ink[0] > 0 &&
                                 (!floating || width[0] <= 64 || width[1] - width[0] == 21) &&
                                 (std::string(type) != "brightness" || width[1] > width[0])))
                    failed = 250;
            }
    {
        // The speaker icon follows the level and mute: none, one, two or three waves, or a cross.
        // Drawn as an icon-only bar button; readout-icon-volume-<level|muted>.bmp at 144 DPI.
        const unsigned dpi = 144;
        monitors = {Display{nullptr, {0, 0, 1920, 1080}, {0, 0, 1920, 1040}, dpi, L"A", true}};
        auto p = widget("volume", true, "floating", false);
        current = p;
        const int pw = 44 * int(dpi) / 96, ph = 36 * int(dpi) / 96;
        std::vector<std::vector<DWORD>> faces;
        for (int level : {0, 20, 50, 90, 100, -2})
        {
            sampleVolume = {level < -1 ? 50 : level, level < -1};
            Tile drawn;
            drawn.screen = 0;
            drawn.w = p.widgets.front();
            drawn.rect = {0, 0, pw, ph};
            std::vector<DWORD> pixels;
            if (failed || !EdgeChecks::raster(factory, drawn, dpi, pw, ph, pixels))
            {
                failed = 250;
                break;
            }
            EdgeChecks::writeSample(join(dir, L"readout-icon-volume-" + (level < -1 ? std::wstring(L"muted") : std::to_wstring(level)) + L".bmp"),
                                    pixels, pw, ph);
            faces.push_back(std::move(pixels));
        }
        sampleVolume = {};
        // 90 and 100 share three waves; every other pair differs.
        if (!failed && (faces.size() != 6 || faces[3] != faces[4] || faces[0] == faces[1] || faces[1] == faces[2] ||
                        faces[2] == faces[3] || faces[5] == faces[2] || faces[5] == faces[0]))
            failed = 250;
    }
    brightness.value = savedBrightness;
    galleryMode = wasGallery;
    current = savedProfile;
    monitors = savedMonitors;
    release(factory);
    freeFonts();
    if (ownDw) release(dw);
    if (ownD2d) release(d2d);
    if (SUCCEEDED(com)) CoUninitialize();
    return failed;
}
